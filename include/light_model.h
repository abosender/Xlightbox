#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace light {
constexpr size_t kCount = 72; // Customer variant: 72 LEDs; v2..v4 records hold 8, v5 holds 30.
// Flow tail gamma (effect.gamma): pow(linear, gamma). Stored as gamma*50 so the
// NVS record stays byte-exact; gammaQ 90 = 1.8, the 2.2.1 default.
constexpr double kMinTailGamma = 0.5, kMaxTailGamma = 3.0;
constexpr uint8_t kMinGammaQ = 25, kMaxGammaQ = 150, kDefaultGammaQ = 90;
constexpr uint32_t kMinPeriod = 500, kMaxPeriod = 60000;
struct Color { uint8_t r, g, b; };
enum class Effect : uint8_t { Static = 0, Breathe = 1, Flow = 2 };
enum class Curve : uint8_t { Linear = 0, EaseIn = 1, EaseOut = 2, EaseInOut = 3, Cosine = 4 };
struct State {
  std::array<Color, kCount> colors;
  uint8_t brightness = 45;
  bool on = true;
  Effect effect = Effect::Static;
  uint32_t periodMs = 4000;
  uint8_t minPercent = 10, maxPercent = 100;
  uint8_t tail = 8;              // Flow: number of lit LEDs, 1..kCount
  Curve curve = Curve::Cosine;   // Breathe and Flow easing
  uint8_t gammaQ = kDefaultGammaQ; // Flow tail gamma*50 (25..150)
  State() { colors.fill(Color{255, 170, 70}); }
};
inline bool sameColor(Color a, Color b) { return a.r == b.r && a.g == b.g && a.b == b.b; }
inline bool uniform(const State &s) {
  for (size_t i = 1; i < kCount; ++i) if (!sameColor(s.colors[0], s.colors[i])) return false;
  return true;
}
inline bool sameEffect(const State &a, const State &b) {
  return a.effect == b.effect && a.periodMs == b.periodMs &&
         a.minPercent == b.minPercent && a.maxPercent == b.maxPercent &&
         a.tail == b.tail && a.curve == b.curve && a.gammaQ == b.gammaQ;
}
inline double tailGamma(const State &s) { return s.gammaQ / 50.0; }
inline bool equal(const State &a, const State &b) {
  if (a.on != b.on || a.brightness != b.brightness || !sameEffect(a, b)) return false;
  for (size_t i = 0; i < kCount; ++i) if (!sameColor(a.colors[i], b.colors[i])) return false;
  return true;
}
inline bool valid(const State &s) {
  return s.brightness <= 100 &&
         (s.effect == Effect::Static || s.effect == Effect::Breathe || s.effect == Effect::Flow) &&
         s.periodMs >= kMinPeriod && s.periodMs <= kMaxPeriod &&
         s.minPercent <= s.maxPercent && s.maxPercent <= 100 &&
         s.tail >= 1 && s.tail <= kCount &&
         s.gammaQ >= kMinGammaQ && s.gammaQ <= kMaxGammaQ &&
         uint8_t(s.curve) <= uint8_t(Curve::Cosine);
}
inline int hexDigit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
inline bool parseColor(const char *text, Color &out) {
  if (!text || std::strlen(text) != 7 || text[0] != '#') return false;
  uint32_t rgb = 0;
  for (size_t i = 1; i < 7; ++i) {
    int digit = hexDigit(text[i]);
    if (digit < 0) return false;
    rgb = (rgb << 4) | digit;
  }
  out = Color{uint8_t(rgb >> 16), uint8_t(rgb >> 8), uint8_t(rgb)};
  return true;
}
// Normalized easing for 0..1. Cosine on a triangle reproduces the old breathe curve.
inline double ease(Curve curve, double t) {
  if (t < 0) t = 0;
  else if (t > 1) t = 1;
  switch (curve) {
    case Curve::EaseIn: return t * t * t;
    case Curve::EaseOut: {
      const double u = 1.0 - t;
      return 1.0 - u * u * u;
    }
    case Curve::EaseInOut: {
      if (t < 0.5) return 4.0 * t * t * t;
      const double u = 1.0 - t;
      return 1.0 - 4.0 * u * u * u;
    }
    case Curve::Cosine: return (1.0 - std::cos(3.141592653589793 * t)) * 0.5;
    case Curve::Linear:
    default: return t;
  }
}
// Breathe envelope in 0..1000. Static and Flow do not use this.
inline uint16_t envelope(const State &s, uint32_t phaseMs) {
  if (s.effect != Effect::Breathe) return 1000;
  const double phase = double(phaseMs % s.periodMs) / s.periodMs;
  const double triangle = phase < 0.5 ? phase * 2.0 : (1.0 - phase) * 2.0;
  const double wave = ease(s.curve, triangle);
  return uint16_t(s.minPercent * 10 + (s.maxPercent - s.minPercent) * 10 * wave + 0.5);
}
// Per-pixel output factor in 0..1000 for the active effect.
inline uint16_t effectFactor(const State &s, size_t index, uint32_t phaseMs) {
  if (s.effect == Effect::Static) return 1000;
  if (s.effect == Effect::Breathe) return envelope(s, phaseMs);
  const double phase = double(phaseMs % s.periodMs) / s.periodMs;
  const double head = ease(s.curve, phase) * kCount;
  double distance = std::fmod(head - double(index), double(kCount));
  if (distance < 0) distance += kCount;
  const double tail = s.tail < 1 ? 1 : (s.tail > kCount ? kCount : s.tail);
  const double linear = 1.0 - distance / tail;
  if (linear <= 0) return 0;
  // Keep the head at full brightness and fade the tail: gamma 1.8 (default)
  // gives an even, visibly darker tail; 1.0 is linear, >1 darkens faster.
  const double factor = std::pow(linear, tailGamma(s));
  return uint16_t(factor * 1000 + 0.5);
}
inline Color outputColor(const State &s, size_t index, uint8_t maxOutput, uint32_t phaseMs) {
  if (!s.on || index >= kCount) return Color{0, 0, 0};
  const uint64_t factor = uint64_t(s.brightness) * maxOutput * effectFactor(s, index, phaseMs);
  auto scale = [factor](uint8_t channel) -> uint8_t {
    return uint8_t((channel * factor + 12750000ULL) / 25500000ULL);
  };
  const Color c = s.colors[index];
  return Color{scale(c.r), scale(c.g), scale(c.b)};
}
inline uint32_t advancePhase(uint32_t phase, uint32_t elapsed, uint32_t period) {
  return uint32_t((uint64_t(phase) + elapsed) % period);
}

// Stable byte representation, no compiler padding.
// v2 (42 bytes), v3 (44 bytes) and v4 (45 bytes) were written by the 8-LED
// firmware and remain readable for migration; they keep byte 4 = 8 and their
// own sizes. v5 is the 30-LED record: same header as v4 (gammaQ at byte 16,
// colors from byte 17), size 21 + 30*3 = 111 bytes. v6 is the current 72-LED
// record: same header, version 6, byte 4 = 72, size 21 + 72*3 = 237 bytes.
constexpr size_t kLegacyCount = 8;   // LED count baked into every v2..v4 record.
constexpr size_t kLegacyV5Count = 30; // LED count baked into every v5 record.
constexpr size_t kRecordSizeV2 = 18 + kLegacyCount * 3;      // 42, colors at byte 14
constexpr size_t kRecordSizeV3 = 20 + kLegacyCount * 3;      // 44, colors at byte 16
constexpr size_t kRecordSizeV4 = 21 + kLegacyCount * 3;      // 45, colors at byte 17
constexpr size_t kRecordSizeV5 = 21 + kLegacyV5Count * 3;    // 111, colors at byte 17
constexpr size_t kRecordSize = 21 + kCount * 3;              // 237, colors at byte 17
using Record = std::array<uint8_t, kRecordSize>;
using RecordV5 = std::array<uint8_t, kRecordSizeV5>;
using RecordV4 = std::array<uint8_t, kRecordSizeV4>;
using RecordV3 = std::array<uint8_t, kRecordSizeV3>;
using RecordV2 = std::array<uint8_t, kRecordSizeV2>;
inline uint32_t crc32(const uint8_t *data, size_t size) {
  uint32_t crc = 0xffffffffU;
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320U : 0);
  }
  return ~crc;
}
inline void write32(uint8_t *out, uint32_t value) {
  for (int i = 0; i < 4; ++i) out[i] = uint8_t(value >> (8 * i));
}
inline uint32_t read32(const uint8_t *in) {
  return uint32_t(in[0]) | (uint32_t(in[1]) << 8) | (uint32_t(in[2]) << 16) | (uint32_t(in[3]) << 24);
}
inline Record encode(const State &s) {
  Record bytes{};
  bytes[0] = 'X'; bytes[1] = 'L'; bytes[2] = 'B'; bytes[3] = 6;
  bytes[4] = kCount; bytes[5] = s.brightness; bytes[6] = s.on ? 1 : 0;
  bytes[7] = uint8_t(s.effect); write32(&bytes[8], s.periodMs);
  bytes[12] = s.minPercent; bytes[13] = s.maxPercent;
  bytes[14] = s.tail; bytes[15] = uint8_t(s.curve); bytes[16] = s.gammaQ;
  for (size_t i = 0; i < kCount; ++i) {
    bytes[17 + 3 * i] = s.colors[i].r;
    bytes[18 + 3 * i] = s.colors[i].g;
    bytes[19 + 3 * i] = s.colors[i].b;
  }
  write32(&bytes[kRecordSize - 4], crc32(bytes.data(), kRecordSize - 4));
  return bytes;
}
inline bool decode(const uint8_t *data, size_t size, State &out) {
  if (size != kRecordSizeV2 && size != kRecordSizeV3 && size != kRecordSizeV4 &&
      size != kRecordSizeV5 && size != kRecordSize) return false;
  if (data[0] != 'X' || data[1] != 'L' || data[2] != 'B' || data[6] > 1) return false;
  const uint8_t version = data[3];
  if (version == 2 && size != kRecordSizeV2) return false;
  if (version == 3 && size != kRecordSizeV3) return false;
  if (version == 4 && size != kRecordSizeV4) return false;
  if (version == 5 && size != kRecordSizeV5) return false;
  if (version == 6 && size != kRecordSize) return false;
  if (version < 2 || version > 6) return false;
  // Byte 4 stores the LED count of the writer, so v2..v4 must still say 8 and
  // v5 must say 30 here.
  const size_t storedCount = version >= 6 ? kCount : (version == 5 ? kLegacyV5Count : kLegacyCount);
  if (data[4] != storedCount) return false;
  if (read32(&data[size - 4]) != crc32(data, size - 4)) return false;
  State next; // LEDs past the stored count keep the warm-yellow default.
  next.brightness = data[5]; next.on = data[6] == 1; next.effect = Effect(data[7]);
  next.periodMs = read32(&data[8]); next.minPercent = data[12]; next.maxPercent = data[13];
  const size_t colorOffset = version == 2 ? 14 : (version == 3 ? 16 : 17);
  if (version >= 3) { next.tail = data[14]; next.curve = Curve(data[15]); }
  if (version >= 4) next.gammaQ = data[16]; // v2/v3 keep the 1.8 default
  for (size_t i = 0; i < storedCount; ++i)
    next.colors[i] = Color{data[colorOffset + 3 * i], data[colorOffset + 3 * i + 1],
                           data[colorOffset + 3 * i + 2]};
  if (!valid(next)) return false;
  out = next;
  return true;
}
inline bool decode(const Record &bytes, State &out) { return decode(bytes.data(), bytes.size(), out); }
inline bool decode(const RecordV5 &bytes, State &out) { return decode(bytes.data(), bytes.size(), out); }
inline bool decode(const RecordV4 &bytes, State &out) { return decode(bytes.data(), bytes.size(), out); }
inline bool decode(const RecordV3 &bytes, State &out) { return decode(bytes.data(), bytes.size(), out); }
inline bool decode(const RecordV2 &bytes, State &out) { return decode(bytes.data(), bytes.size(), out); }
inline bool decodeLegacy(uint64_t value, State &out) {
  if ((value >> 48) != 0x5841 || ((value >> 33) & 0x7fff) != 0 ||
      ((value >> 24) & 0xff) > 100) return false;
  State next;
  next.colors.fill(Color{uint8_t(value >> 16), uint8_t(value >> 8), uint8_t(value)});
  next.brightness = uint8_t(value >> 24); next.on = ((value >> 32) & 1) != 0;
  if (!valid(next)) return false;
  out = next;
  return true;
}
} // namespace light
