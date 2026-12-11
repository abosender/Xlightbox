#pragma once
#include <ArduinoJson.h>
#include "light_model.h"

namespace light {
enum class SavePolicy { Auto, Now, None };
struct BodyReader {
  const char *data;
  size_t size, position;
  int read() { return position < size ? static_cast<unsigned char>(data[position++]) : -1; }
  size_t readBytes(char *buffer, size_t count) {
    size_t n = 0;
    while (n < count && position < size) buffer[n++] = data[position++];
    return n;
  }
};
inline const char *parseBody(const char *data, size_t size, JsonDocument &document) {
  // This API's keys/enum/color strings never need NUL. ArduinoJson 6 keys are
  // C strings, so reject NUL before parsing to avoid truncating a field name.
  for (size_t i = 0; i < size; ++i) {
    if (data[i] == '\0' || (i + 6 <= size && !std::memcmp(data + i, "\\u0000", 6)))
      return "NUL characters are not supported";
  }
  BodyReader reader{data, size, 0};
  const DeserializationError error = deserializeJson(document, reader, DeserializationOption::NestingLimit(4));
  if (error) return "Malformed JSON, excessive nesting or JSON capacity exceeded";
  while (reader.position < reader.size) {
    const int c = reader.read();
    if (c != ' ' && c != '\t' && c != '\r' && c != '\n') return "Trailing data after JSON";
  }
  return nullptr;
}
inline bool colorValue(JsonVariantConst value, Color &out) {
  return value.is<const char *>() && value.as<JsonString>().size() == 7 && parseColor(value, out);
}
inline bool stringIs(JsonVariantConst value, const char *expected) {
  if (!value.is<const char *>()) return false;
  const JsonString actual = value.as<JsonString>();
  return actual.size() == std::strlen(expected) && !std::memcmp(actual.c_str(), expected, actual.size());
}
inline bool parseCurve(JsonVariantConst value, Curve &out) {
  if (stringIs(value, "linear")) out = Curve::Linear;
  else if (stringIs(value, "easeIn")) out = Curve::EaseIn;
  else if (stringIs(value, "easeOut")) out = Curve::EaseOut;
  else if (stringIs(value, "easeInOut")) out = Curve::EaseInOut;
  else if (stringIs(value, "cosine")) out = Curve::Cosine;
  else return false;
  return true;
}
inline const char *curveName(Curve curve) {
  switch (curve) {
    case Curve::Linear: return "linear";
    case Curve::EaseIn: return "easeIn";
    case Curve::EaseOut: return "easeOut";
    case Curve::EaseInOut: return "easeInOut";
    case Curve::Cosine:
    default: return "cosine";
  }
}
// The parser validates a copy; callers commit only on success.
inline const char *parseUpdate(JsonVariantConst root, const State &current,
                               State &out, SavePolicy &save) {
  if (!root.is<JsonObjectConst>()) return "body must be a JSON object";
  const JsonObjectConst object = root.as<JsonObjectConst>();
  if (object.size() == 0) return "body must contain at least one field";
  for (JsonPairConst pair : object) {
    const char *key = pair.key().c_str();
    if (pair.key().size() != std::strlen(key)) return "invalid state field name";
    if (std::strcmp(key, "on") && std::strcmp(key, "brightness") && std::strcmp(key, "color") &&
        std::strcmp(key, "pixels") && std::strcmp(key, "effect") && std::strcmp(key, "save"))
      return "unknown state field";
  }
  State next = current;
  SavePolicy nextSave = SavePolicy::Auto;
  if (object.containsKey("on")) {
    if (!object["on"].is<bool>()) return "on must be boolean";
    next.on = object["on"].as<bool>();
  }
  if (object.containsKey("brightness")) {
    if (!object["brightness"].is<unsigned>() || object["brightness"].as<unsigned>() > 100)
      return "brightness must be an integer in 0..100";
    next.brightness = object["brightness"].as<unsigned>();
  }
  if (object.containsKey("color") && object.containsKey("pixels")) return "color and pixels are mutually exclusive";
  if (object.containsKey("color")) {
    Color color;
    if (!colorValue(object["color"], color))
      return "color must be #RRGGBB";
    next.colors.fill(color);
  }
  if (object.containsKey("pixels")) {
    if (!object["pixels"].is<JsonArrayConst>()) return "pixels must be an array";
    const JsonArrayConst array = object["pixels"].as<JsonArrayConst>();
    if (array.size() < 1 || array.size() > kCount) return "pixels must contain 1..8 entries";
    bool seen[kCount] = {};
    for (JsonVariantConst item : array) {
      if (!item.is<JsonObjectConst>()) return "pixel must be an object";
      const JsonObjectConst pixel = item.as<JsonObjectConst>();
      if (pixel.size() != 2 || !pixel.containsKey("index") || !pixel.containsKey("color"))
        return "pixel requires only index and color";
      if (!pixel["index"].is<unsigned>() || pixel["index"].as<unsigned>() >= kCount)
        return "pixel index must be an integer in 0..7";
      const unsigned index = pixel["index"].as<unsigned>();
      if (seen[index]) return "duplicate pixel index";
      Color color;
      if (!colorValue(pixel["color"], color))
        return "pixel color must be #RRGGBB";
      seen[index] = true;
      next.colors[index] = color;
    }
  }
  if (object.containsKey("effect")) {
    if (!object["effect"].is<JsonObjectConst>()) return "effect must be an object";
    const JsonObjectConst effect = object["effect"].as<JsonObjectConst>();
    for (JsonPairConst pair : effect) {
      const char *key = pair.key().c_str();
      if (pair.key().size() != std::strlen(key)) return "invalid effect field name";
      if (std::strcmp(key, "type") && std::strcmp(key, "periodMs") &&
          std::strcmp(key, "minPercent") && std::strcmp(key, "maxPercent") &&
          std::strcmp(key, "tail") && std::strcmp(key, "curve") &&
          std::strcmp(key, "gamma") && std::strcmp(key, "frameMs") &&
          std::strcmp(key, "levels") && std::strcmp(key, "startDelayMs"))
        return "unknown effect field";
    }
    if (!effect["type"].is<const char *>()) return "effect.type is required";
    if (stringIs(effect["type"], "static")) next.effect = Effect::Static;
    else if (stringIs(effect["type"], "breathe")) next.effect = Effect::Breathe;
    else if (stringIs(effect["type"], "flow")) next.effect = Effect::Flow;
    else if (stringIs(effect["type"], "sound")) next.effect = Effect::Sound;
    else return "effect.type must be static, breathe, flow or sound";
    if (effect.containsKey("periodMs")) {
      if (!effect["periodMs"].is<uint32_t>() || effect["periodMs"].as<uint32_t>() < kMinPeriod ||
          effect["periodMs"].as<uint32_t>() > kMaxPeriod) return "periodMs must be an integer in 500..60000";
      next.periodMs = effect["periodMs"].as<uint32_t>();
    }
    for (const char *key : {"minPercent", "maxPercent"}) {
      if (effect.containsKey(key)) {
        if (!effect[key].is<unsigned>() || effect[key].as<unsigned>() > 100)
          return "effect percentages must be integers in 0..100";
        if (!std::strcmp(key, "minPercent")) next.minPercent = effect[key].as<unsigned>();
        else next.maxPercent = effect[key].as<unsigned>();
      }
    }
    if (next.minPercent > next.maxPercent) return "minPercent must not exceed maxPercent";
    if (effect.containsKey("tail")) {
      if (!effect["tail"].is<unsigned>() || effect["tail"].as<unsigned>() < 1 ||
          effect["tail"].as<unsigned>() > kCount) return "tail must be an integer in 1..8";
      next.tail = effect["tail"].as<unsigned>();
    }
    if (effect.containsKey("curve")) {
      Curve curve;
      if (!parseCurve(effect["curve"], curve))
        return "curve must be linear, easeIn, easeOut, easeInOut or cosine";
      next.curve = curve;
    }
    if (effect.containsKey("gamma")) {
      const JsonVariantConst value = effect["gamma"];
      if (!value.is<int>() && !value.is<double>())
        return "gamma must be a number in 0.5..3.0";
      const double gamma = value.as<double>();
      const long gammaQ = std::lround(gamma * 50.0);
      if (gamma < kMinTailGamma || gamma > kMaxTailGamma ||
          gammaQ < kMinGammaQ || gammaQ > kMaxGammaQ)
        return "gamma must be a number in 0.5..3.0";
      next.gammaQ = uint8_t(gammaQ);
    }
    if (effect.containsKey("frameMs")) {
      if (!effect["frameMs"].is<unsigned>() ||
          effect["frameMs"].as<unsigned>() < kMinSoundFrameMs ||
          effect["frameMs"].as<unsigned>() > kMaxSoundFrameMs)
        return "frameMs must be an integer in 20..100";
      next.soundFrameMs = uint8_t(effect["frameMs"].as<unsigned>());
    }
    if (effect.containsKey("startDelayMs")) {
      if (!effect["startDelayMs"].is<unsigned>() ||
          effect["startDelayMs"].as<unsigned>() > kMaxSoundStartDelayMs)
        return "startDelayMs must be an integer in 0..2000";
      next.soundStartDelayMs = uint16_t(effect["startDelayMs"].as<unsigned>());
    }
    if (effect.containsKey("levels")) {
      if (!effect["levels"].is<JsonArrayConst>()) return "levels must be an array";
      const JsonArrayConst levels = effect["levels"].as<JsonArrayConst>();
      if (levels.size() < 1 || levels.size() > kMaxSoundLevels)
        return "levels must contain 1..500 entries";
      size_t count = 0;
      for (JsonVariantConst item : levels) {
        if (!item.is<unsigned>() || item.as<unsigned>() > 100)
          return "level must be an integer in 0..100";
        next.soundLevels[count++] = uint8_t(item.as<unsigned>());
      }
      next.soundCount = uint16_t(count);
    }
    if (next.effect == Effect::Sound && next.soundCount == 0)
      return "sound requires levels";
  }
  // Sound is transient: persist the effect that was active before it.
  if (next.effect == Effect::Sound)
    next.persistEffect = current.effect == Effect::Sound ? current.persistEffect : current.effect;
  else next.persistEffect = next.effect;
  if (!valid(next)) return "invalid state";
  if (object.containsKey("save")) {
    if (!object["save"].is<const char *>()) return "save must be auto, now or none";
    if (stringIs(object["save"], "auto")) nextSave = SavePolicy::Auto;
    else if (stringIs(object["save"], "now")) nextSave = SavePolicy::Now;
    else if (stringIs(object["save"], "none")) nextSave = SavePolicy::None;
    else return "save must be auto, now or none";
  }
  // Sound levels are transient; force `none` even if the client sent auto/now.
  if (next.effect == Effect::Sound) nextSave = SavePolicy::None;
  out = next; save = nextSave;
  return nullptr;
}
// Persistent sound-sync calibration. A successful set marks it calibrated; an
// explicit {"reset":true} restores the defaults with calibrated=false.
inline const char *parseCalibration(JsonVariantConst root, const SoundCalibration &current,
                                    SoundCalibration &out) {
  if (!root.is<JsonObjectConst>()) return "body must be a JSON object";
  const JsonObjectConst object = root.as<JsonObjectConst>();
  if (object.size() == 0) return "body must contain at least one field";
  for (JsonPairConst pair : object) {
    const char *key = pair.key().c_str();
    if (pair.key().size() != std::strlen(key)) return "invalid calibration field name";
    if (std::strcmp(key, "dynamics") && std::strcmp(key, "releaseMs") && std::strcmp(key, "reset"))
      return "unknown calibration field";
  }
  if (object.containsKey("reset")) {
    if (!object["reset"].is<bool>() || !object["reset"].as<bool>()) return "reset must be true";
    if (object.size() != 1) return "reset cannot be combined with other fields";
    out = SoundCalibration{};
    return nullptr;
  }
  SoundCalibration next = current;
  if (object.containsKey("dynamics")) {
    if (!object["dynamics"].is<unsigned>() || object["dynamics"].as<unsigned>() > kMaxDynamics)
      return "dynamics must be an integer in 0..100";
    next.dynamics = uint8_t(object["dynamics"].as<unsigned>());
  }
  if (object.containsKey("releaseMs")) {
    if (!object["releaseMs"].is<unsigned>() || object["releaseMs"].as<unsigned>() < kMinReleaseMs ||
        object["releaseMs"].as<unsigned>() > kMaxReleaseMs)
      return "releaseMs must be an integer in 10..200";
    next.releaseMs = uint8_t(object["releaseMs"].as<unsigned>());
  }
  next.calibrated = true;
  if (!valid(next)) return "invalid calibration";
  out = next;
  return nullptr;
}
} // namespace light
