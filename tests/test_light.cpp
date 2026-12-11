#include <cassert>
#include <cstdio>
#include <string>
#include "light_api.h"

using namespace light;
static State update(const char *body, const State &current, SavePolicy expected = SavePolicy::Auto) {
  DynamicJsonDocument document(16384);
  assert(!parseBody(body, std::strlen(body), document));
  State result;
  SavePolicy policy;
  const char *error = parseUpdate(document.as<JsonVariantConst>(), current, result, policy);
  if (error) std::fprintf(stderr, "%s: %s\n", body, error);
  assert(!error && policy == expected);
  return result;
}
static void reject(const char *body, const State &current) {
  DynamicJsonDocument document(16384);
  State result = current;
  SavePolicy policy = SavePolicy::None;
  const char *error = parseBody(body, std::strlen(body), document);
  if (!error) error = parseUpdate(document.as<JsonVariantConst>(), current, result, policy);
  if (!error) std::fprintf(stderr, "Unexpectedly accepted: %s\n", body);
  assert(error);
  assert(equal(result, current) && policy == SavePolicy::None);
}
static SoundCalibration updateCalibration(const char *body, const SoundCalibration &current) {
  DynamicJsonDocument document(512);
  assert(!parseBody(body, std::strlen(body), document));
  SoundCalibration result;
  const char *error = parseCalibration(document.as<JsonVariantConst>(), current, result);
  if (error) std::fprintf(stderr, "%s: %s\n", body, error);
  assert(!error);
  return result;
}
static void rejectCalibration(const char *body, const SoundCalibration &current) {
  DynamicJsonDocument document(512);
  SoundCalibration result = current;
  const char *error = parseBody(body, std::strlen(body), document);
  if (!error) error = parseCalibration(document.as<JsonVariantConst>(), current, result);
  if (!error) std::fprintf(stderr, "Unexpectedly accepted calibration: %s\n", body);
  assert(error);
  assert(result.dynamics == current.dynamics && result.releaseMs == current.releaseMs &&
         result.calibrated == current.calibrated);
}
int main() {
  State defaults;
  assert(valid(defaults) && uniform(defaults) && defaults.brightness == 40 && defaults.on);
  assert(defaults.gammaQ == kDefaultGammaQ && tailGamma(defaults) == 1.8);
  State all = update(R"({"color":"#55aAff","brightness":25,"on":true,"save":"now"})", defaults, SavePolicy::Now);
  for (Color c : all.colors) assert(sameColor(c, Color{85,170,255}));
  State perPixel = update(R"({"pixels":[{"index":0,"color":"#FF0000"},{"index":7,"color":"#0000FF"}],"save":"none"})", all, SavePolicy::None);
  assert(!uniform(perPixel) && sameColor(perPixel.colors[1], all.colors[1]));
  assert(sameColor(perPixel.colors[0], Color{255,0,0}) && sameColor(perPixel.colors[7], Color{0,0,255}));
  State breathe = update(R"({"effect":{"type":"breathe","periodMs":4000,"minPercent":0,"maxPercent":100}})", perPixel);
  assert(breathe.effect == Effect::Breathe && sameColor(breathe.colors[7], perPixel.colors[7]));
  assert(envelope(breathe, 0) == 0 && envelope(breathe, 1000) == 500 &&
         envelope(breathe, 2000) == 1000 && envelope(breathe, 3000) == 500 && envelope(breathe, 4000) == 0);
  State flow = update(R"({"effect":{"type":"flow","periodMs":4000,"tail":3,"curve":"linear"}})", perPixel);
  assert(flow.effect == Effect::Flow && flow.tail == 3 && flow.curve == Curve::Linear);
  assert(flow.gammaQ == kDefaultGammaQ && tailGamma(flow) == 1.8);
  State linearTail = update(R"({"effect":{"type":"flow","gamma":1.0}})", flow);
  assert(linearTail.gammaQ == 50 && tailGamma(linearTail) == 1.0 && !sameEffect(flow, linearTail));
  State darkTail = update(R"({"effect":{"type":"flow","gamma":2.5}})", flow);
  assert(darkTail.gammaQ == 125 && tailGamma(darkTail) == 2.5);
  assert(update(R"({"effect":{"type":"flow"}})", darkTail).gammaQ == 125); // absent keeps current
  assert(!sameEffect(flow, darkTail));
  flow.colors.fill(Color{255,255,255}); flow.brightness = 100;
  assert(sameColor(outputColor(flow, 0, 255, 0), Color{255,255,255}));
  assert(sameColor(outputColor(flow, 7, 255, 0), Color{123,123,123}));
  assert(sameColor(outputColor(flow, 6, 255, 0), Color{35,35,35}));
  assert(sameColor(outputColor(flow, 5, 255, 0), Color{0,0,0}));
  assert(sameColor(outputColor(flow, 2, 255, 2000), Color{35,35,35}));
  linearTail.colors.fill(Color{255,255,255}); linearTail.brightness = 100;
  darkTail.colors.fill(Color{255,255,255}); darkTail.brightness = 100;
  assert(outputColor(linearTail, 7, 255, 0).r == 170); // gamma 1.0 -> linear tail
  assert(outputColor(darkTail, 7, 255, 0).r < 123);    // gamma 2.5 -> darker tail
  assert(ease(Curve::EaseIn, 0.5) < ease(Curve::Linear, 0.5));
  assert(ease(Curve::EaseOut, 0.5) > ease(Curve::Linear, 0.5));
  assert(ease(Curve::EaseInOut, 0.25) < ease(Curve::Cosine, 0.25));
  assert(ease(Curve::EaseInOut, 0.75) > ease(Curve::Cosine, 0.75));
  State paused = update(R"({"on":false})", breathe);
  assert(paused.effect == Effect::Breathe && sameColor(outputColor(paused, 0, 128, 2000), Color{0,0,0}));
  State resumed = update(R"({"on":true})", paused);
  assert(equal(resumed, breathe));
  State stopped = update(R"({"effect":{"type":"static"}})", breathe);
  assert(stopped.effect == Effect::Static && sameColor(stopped.colors[7], breathe.colors[7]));
  assert(equal(update(R"({"save":"now"})", breathe, SavePolicy::Now), breathe));
  std::puts("PASS: whole-ring, partial pixels, effects, on/off and save semantics");

  // Transient sound effect: a precomputed brightness envelope streamed by the app.
  State sound = update(
      R"({"effect":{"type":"sound","frameMs":40,"levels":[0,100,50],"minPercent":0,"maxPercent":100,"startDelayMs":0},"save":"now"})",
      breathe, SavePolicy::None); // save is forced to none
  assert(sound.effect == Effect::Sound && sound.soundCount == 3);
  assert(sound.soundFrameMs == 40 && sound.soundStartDelayMs == 0);
  assert(sound.soundLevels[0] == 0 && sound.soundLevels[1] == 100 && sound.soundLevels[2] == 50);
  assert(sound.persistEffect == Effect::Breathe);
  // Frame boundaries at frameMs=40; after the last level, hold it.
  assert(effectFactor(sound, 0, 0) == 0);
  assert(effectFactor(sound, 0, 39) == 0);
  assert(effectFactor(sound, 0, 40) == 1000);
  assert(effectFactor(sound, 0, 79) == 1000);
  assert(effectFactor(sound, 0, 80) == 500);
  assert(effectFactor(sound, 0, 100000) == 500);
  // Percent mapping: min + (max-min)*level/100.
  State ranged = sound; ranged.minPercent = 10; ranged.maxPercent = 90;
  assert(mappedPercent(ranged, 0) == 100 && mappedPercent(ranged, 50) == 500 &&
         mappedPercent(ranged, 100) == 900);
  // All 8 LEDs follow the same current level.
  State solid = sound; solid.colors.fill(Color{255,255,255}); solid.brightness = 100;
  for (size_t i = 0; i < kCount; ++i)
    assert(sameColor(outputColor(solid, i, 255, 40), outputColor(solid, 0, 255, 40)));
  assert(sameColor(outputColor(solid, 0, 255, 40), Color{255,255,255}));
  assert(sameColor(outputColor(solid, 0, 255, 80), Color{128,128,128}));
  // startDelay holds the first level until the envelope begins.
  State delayed = update(
      R"({"effect":{"type":"sound","frameMs":20,"levels":[10,100],"startDelayMs":100}})",
      sound, SavePolicy::None);
  assert(effectFactor(delayed, 0, 0) == 100);
  assert(effectFactor(delayed, 0, 99) == 100);
  assert(effectFactor(delayed, 0, 100) == 100);
  assert(effectFactor(delayed, 0, 119) == 100);
  assert(effectFactor(delayed, 0, 120) == 1000);
  // Sound is never persisted; the previous effect is encoded instead.
  State reloaded;
  assert(decode(encode(sound), reloaded) && reloaded.effect == Effect::Breathe &&
         sameColor(reloaded.colors[7], sound.colors[7]));
  State afterSound = update(R"({"effect":{"type":"static"}})", sound);
  assert(afterSound.effect == Effect::Static && afterSound.persistEffect == Effect::Static);
  std::puts("PASS: sound envelope parse, frame boundaries, mapping, 8-LED sync, startDelay, not persisted");

  // Persistent sound-sync calibration: envelope parameters shared with the app.
  SoundCalibration calibration;
  assert(valid(calibration) && calibration.dynamics == kDefaultDynamics &&
         calibration.releaseMs == kDefaultReleaseMs && !calibration.calibrated);
  SoundCalibration calibrated = updateCalibration(R"({"dynamics":24,"releaseMs":34})", calibration);
  assert(calibrated.dynamics == 24 && calibrated.releaseMs == 34 && calibrated.calibrated);
  calibrated = updateCalibration(R"({"dynamics":0,"releaseMs":10})", calibrated);
  assert(calibrated.dynamics == 0 && calibrated.releaseMs == 10 && calibrated.calibrated);
  calibrated = updateCalibration(R"({"dynamics":100,"releaseMs":200})", calibrated);
  assert(calibrated.dynamics == 100 && calibrated.releaseMs == 200 && calibrated.calibrated);
  SoundCalibration partial = updateCalibration(R"({"dynamics":42})", calibrated);
  assert(partial.dynamics == 42 && partial.releaseMs == 200 && partial.calibrated);
  SoundCalibration reset = updateCalibration(R"({"reset":true})", partial);
  assert(reset.dynamics == kDefaultDynamics && reset.releaseMs == kDefaultReleaseMs && !reset.calibrated);
  const char *invalidCalibration[] = {
    "", "{", "null", "[]", "{}", R"({"dynamics":-1})", R"({"dynamics":101})",
    R"({"dynamics":1.5})", R"({"dynamics":"24"})", R"({"dynamics":true})", R"({"dynamics":null})",
    R"({"releaseMs":9})", R"({"releaseMs":201})", R"({"releaseMs":34.5})",
    R"({"releaseMs":"34"})", R"({"releaseMs":true})", R"({"releaseMs":null})",
    R"({"unknown":1})", R"({"reset":false})", R"({"reset":1})", R"({"reset":null})",
    R"({"reset":true,"dynamics":24})", R"({"dynamics":24,"extra":true})",
    R"({"dynamics":24}garbage)"
  };
  for (const char *json : invalidCalibration) rejectCalibration(json, calibrated);
  SoundCalibration reloadedCalibration;
  assert(decodeCalibration(encodeCalibration(calibrated), reloadedCalibration) &&
         reloadedCalibration.dynamics == calibrated.dynamics &&
         reloadedCalibration.releaseMs == calibrated.releaseMs &&
         reloadedCalibration.calibrated);
  assert(decodeCalibration(encodeCalibration(reset), reloadedCalibration) &&
         reloadedCalibration.dynamics == kDefaultDynamics &&
         reloadedCalibration.releaseMs == kDefaultReleaseMs && !reloadedCalibration.calibrated);
  const CalibrationRecord goodCalibration = encodeCalibration(calibrated);
  for (size_t i = 0; i < goodCalibration.size(); ++i) {
    for (int bit = 0; bit < 8; ++bit) {
      CalibrationRecord corrupt = goodCalibration; corrupt[i] ^= uint8_t(1 << bit);
      SoundCalibration untouched;
      assert(!decodeCalibration(corrupt, untouched));
    }
  }
  CalibrationRecord rangeCalibration = goodCalibration;
  rangeCalibration[4] = 101; // dynamics out of range with a valid CRC
  write32(&rangeCalibration[7], crc32(rangeCalibration.data(), 7));
  assert(!decodeCalibration(rangeCalibration, reloadedCalibration));
  std::printf("PASS: calibration defaults, set/reset, %zu invalid rejected, NVS round trip, %zu corruptions\n",
              sizeof(invalidCalibration) / sizeof(*invalidCalibration),
              goodCalibration.size() * 8 + 1);

  const char *invalid[] = {
    "", "{", "null", "[]", "{}", "{\"on\":true}garbage", "{\"on\":true} {}",
    R"({"on":"true"})", R"({"on":1})", R"({"on":null})", R"({"brightness":true})",
    R"({"brightness":-1})", R"({"brightness":101})", R"({"brightness":1.5})", R"({"brightness":"40"})",
    R"({"colour":"#FFFFFF"})", R"({"color":"FFFFFF"})", R"({"color":"#FFFFFG"})",
    R"({"color":"#FFFFFF\u0000extra"})", R"({"color":null})", R"({"color":"#FFFFFF","pixels":[]})",
    R"({"pixels":[]})", R"({"pixels":{}})", R"({"pixels":[null]})",
    R"({"pixels":[{"index":8,"color":"#FFFFFF"}]})", R"({"pixels":[{"index":-1,"color":"#FFFFFF"}]})",
    R"({"pixels":[{"index":1.2,"color":"#FFFFFF"}]})", R"({"pixels":[{"index":true,"color":"#FFFFFF"}]})",
    R"({"pixels":[{"index":1}]})", R"({"pixels":[{"index":1,"color":"#FFFFFF","other":0}]})",
    R"({"pixels":[{"index":1,"color":"#FF0000"},{"index":1,"color":"#00FF00"}]})",
    R"({"brightness":10,"pixels":[{"index":1,"color":"#FF0000"},{"index":2,"color":"bad"}]})",
    R"({"effect":null})", R"({"effect":{}})", R"({"effect":{"type":"rainbow"}})",
    R"({"effect":{"type":"breathe","periodMs":499}})", R"({"effect":{"type":"breathe","periodMs":60001}})",
    R"({"effect":{"type":"breathe","periodMs":"4000"}})", R"({"effect":{"type":"breathe","minPercent":80,"maxPercent":20}})",
    R"({"effect":{"type":"breathe","maxPercent":101}})", R"({"effect":{"type":"static","unknown":true}})",
    R"({"effect":{"type":"flow","tail":0}})", R"({"effect":{"type":"flow","tail":9}})",
    R"({"effect":{"type":"flow","tail":3.5}})", R"({"effect":{"type":"flow","curve":"bounce"}})",
    R"({"effect":{"type":"flow","curve":1}})",
    R"({"effect":{"type":"flow","gamma":0.4}})", R"({"effect":{"type":"flow","gamma":3.1}})",
    R"({"effect":{"type":"flow","gamma":0}})", R"({"effect":{"type":"flow","gamma":"2"}})",
    R"({"effect":{"type":"flow","gamma":true}})", R"({"effect":{"type":"flow","gamma":null}})",
    R"({"effect":{"type":"flow","curveStrength":50}})",
    R"({"effect":{"type":"sound"}})", R"({"effect":{"type":"sound","levels":[]}})",
    R"({"effect":{"type":"sound","levels":[0,101]}})", R"({"effect":{"type":"sound","levels":[-1]}})",
    R"({"effect":{"type":"sound","levels":[1.5]}})", R"({"effect":{"type":"sound","levels":"0"}})",
    R"({"effect":{"type":"sound","levels":{}}})",
    R"({"effect":{"type":"sound","levels":[0],"frameMs":19}})",
    R"({"effect":{"type":"sound","levels":[0],"frameMs":101}})",
    R"({"effect":{"type":"sound","levels":[0],"frameMs":"40"}})",
    R"({"effect":{"type":"sound","levels":[0],"startDelayMs":-1}})",
    R"({"effect":{"type":"sound","levels":[0],"startDelayMs":2001}})",
    R"({"effect":{"type":"sound","levels":[0],"startDelayMs":1.5}})",
    R"({"effect":{"type":"sound","levels":[0],"unknown":true}})",
    R"({"save":true})", R"({"save":"sometimes"})", R"({"save":"now\u0000extra"})",
    R"({"on\u0000extra":true})", R"({"effect":{"type":"static","periodMs\u0000extra":2}})",
    R"({"on":{"a":{"b":{"c":true}}}})"
  };
  for (const char *json : invalid) reject(json, breathe);
  assert(update(" {\"brightness\":0} \n", breathe).brightness == 0);
  assert(update(R"({"effect":{"type":"breathe","periodMs":500}})", breathe).periodMs == 500);
  assert(update(R"({"effect":{"type":"breathe","periodMs":60000}})", breathe).periodMs == 60000);
  assert(update(R"({"effect":{"type":"flow","gamma":0.5}})", flow).gammaQ == 25);
  assert(update(R"({"effect":{"type":"flow","gamma":3.0}})", flow).gammaQ == 150);
  assert(update(R"({"effect":{"type":"flow","gamma":2}})", flow).gammaQ == 100);
  assert(update(R"({"effect":{"type":"sound","levels":[0],"frameMs":20,"startDelayMs":0}})",
                breathe, SavePolicy::None).soundFrameMs == 20);
  assert(update(R"({"effect":{"type":"sound","levels":[100],"frameMs":100,"startDelayMs":2000}})",
                breathe, SavePolicy::None).soundStartDelayMs == 2000);
  {
    std::string levels = R"({"effect":{"type":"sound","levels":[)";
    for (int i = 0; i < 500; ++i) { if (i) levels += ','; levels += char('0' + i % 10); }
    levels += "]}}";
    State maxSound = update(levels.c_str(), breathe, SavePolicy::None);
    assert(maxSound.soundCount == 500 && maxSound.soundFrameMs == kDefaultSoundFrameMs);
    levels.insert(levels.size() - 3, ",0"); // 501 levels -> reject
    reject(levels.c_str(), breathe);
  }
  std::printf("PASS: %zu invalid requests rejected atomically; accepted limits\n", sizeof(invalid)/sizeof(*invalid));
  State white = update(R"({"color":"#FFFFFF","brightness":100})", defaults);
  assert(sameColor(outputColor(white, 0, 128, 0), Color{128,128,128}));
  assert(sameColor(outputColor(white, 0, 255, 0), Color{255,255,255}));
  white.effect = Effect::Breathe; white.minPercent = 20; white.maxPercent = 80;
  assert(envelope(white, 0) == 200 && envelope(white, 2000) == 800);
  const uint32_t beforeWrap = 0xfffffff0U, afterWrap = 0x10U;
  assert(advancePhase(3990, uint32_t(afterWrap - beforeWrap), 4000) == 22);
  for (uint32_t period : {500U, 4000U, 60000U}) {
    white.periodMs = period;
    for (uint32_t t = 0; t <= period; t += 7) {
      const auto value = envelope(white, t);
      assert(value >= 200 && value <= 800);
    }
  }
  std::puts("PASS: output cap, smooth envelope, period limits, millis wrap arithmetic");

  State decoded;
  assert(decode(encode(breathe), decoded) && equal(decoded, breathe));
  const Record good = encode(breathe);
  for (size_t i = 0; i < good.size(); ++i) {
    for (int bit = 0; bit < 8; ++bit) {
      Record corrupt = good; corrupt[i] ^= uint8_t(1 << bit);
      decoded = defaults;
      assert(!decode(corrupt, decoded) && equal(decoded, defaults));
    }
  }
  uint32_t random = 123;
  for (int trial = 0; trial < 1000; ++trial) {
    auto rand = [&]() { random = random * 1664525U + 1013904223U; return random; };
    State varied;
    for (auto &color : varied.colors) color = Color{uint8_t(rand()),uint8_t(rand()),uint8_t(rand())};
    varied.brightness = rand()%101; varied.on = rand()%2;
    varied.effect = Effect(rand()%3); varied.periodMs = 500+rand()%59501;
    varied.minPercent = rand()%101; varied.maxPercent = varied.minPercent + rand()%(101-varied.minPercent);
    varied.tail = 1+rand()%8; varied.curve = Curve(rand()%5);
    varied.gammaQ = kMinGammaQ + rand()%(kMaxGammaQ-kMinGammaQ+1);
    assert(decode(encode(varied), decoded) && equal(varied, decoded));
  }
  RecordV2 v2{};
  v2[0] = 'X'; v2[1] = 'L'; v2[2] = 'B'; v2[3] = 2; v2[4] = kCount;
  v2[5] = breathe.brightness; v2[6] = breathe.on ? 1 : 0; v2[7] = uint8_t(breathe.effect);
  write32(&v2[8], breathe.periodMs); v2[12] = breathe.minPercent; v2[13] = breathe.maxPercent;
  for (size_t i = 0; i < kCount; ++i) {
    v2[14 + 3 * i] = breathe.colors[i].r;
    v2[15 + 3 * i] = breathe.colors[i].g;
    v2[16 + 3 * i] = breathe.colors[i].b;
  }
  write32(&v2[kRecordSizeV2 - 4], crc32(v2.data(), kRecordSizeV2 - 4));
  State migrated;
  assert(decode(v2, migrated) && migrated.effect == breathe.effect &&
         migrated.periodMs == breathe.periodMs && migrated.curve == Curve::Cosine &&
         migrated.tail == 8 && migrated.gammaQ == kDefaultGammaQ &&
         sameColor(migrated.colors[7], breathe.colors[7]));
  RecordV3 v3{};
  v3[0] = 'X'; v3[1] = 'L'; v3[2] = 'B'; v3[3] = 3; v3[4] = kCount;
  v3[5] = breathe.brightness; v3[6] = breathe.on ? 1 : 0; v3[7] = uint8_t(breathe.effect);
  write32(&v3[8], breathe.periodMs); v3[12] = breathe.minPercent; v3[13] = breathe.maxPercent;
  v3[14] = breathe.tail; v3[15] = uint8_t(breathe.curve);
  for (size_t i = 0; i < kCount; ++i) {
    v3[16 + 3 * i] = breathe.colors[i].r;
    v3[17 + 3 * i] = breathe.colors[i].g;
    v3[18 + 3 * i] = breathe.colors[i].b;
  }
  write32(&v3[kRecordSizeV3 - 4], crc32(v3.data(), kRecordSizeV3 - 4));
  assert(decode(v3, migrated) && migrated.effect == breathe.effect &&
         migrated.tail == breathe.tail && migrated.curve == breathe.curve &&
         migrated.gammaQ == kDefaultGammaQ && sameColor(migrated.colors[7], breathe.colors[7]));
  State gammaState = breathe; gammaState.gammaQ = 125;
  assert(decode(encode(gammaState), decoded) && equal(decoded, gammaState));
  Record oldV4 = good; oldV4[16] = 100; // 2.2.3 curveStrength 100 -> gamma 2.0
  write32(&oldV4[kRecordSize - 4], crc32(oldV4.data(), kRecordSize - 4));
  assert(decode(oldV4, migrated) && migrated.gammaQ == 100 && tailGamma(migrated) == 2.0 &&
         migrated.curve == breathe.curve && sameColor(migrated.colors[7], breathe.colors[7]));
  for (uint8_t gammaQ : {uint8_t(0), uint8_t(24), uint8_t(151)}) {
    Record badGamma = good; badGamma[16] = gammaQ;
    write32(&badGamma[kRecordSize - 4], crc32(badGamma.data(), kRecordSize - 4));
    assert(!decode(badGamma, migrated));
  }
  Record loopCurve = good; loopCurve[15] = 5; // 2.2.3 Loop is invalid under the 5-curve model
  write32(&loopCurve[kRecordSize - 4], crc32(loopCurve.data(), kRecordSize - 4));
  assert(!decode(loopCurve, migrated));
  const uint64_t old = (uint64_t(0x5841) << 48) | (uint64_t(1) << 32) | (uint64_t(25) << 24) | 0x55aaff;
  assert(decodeLegacy(old, decoded) && equal(decoded, all));
  assert(!decodeLegacy(0, decoded));
  assert(!decodeLegacy(old | (uint64_t(1) << 40), decoded));
  assert(!decodeLegacy((old & ~(uint64_t(0xff)<<24)) | (uint64_t(101)<<24), decoded));
  std::printf("PASS: v4 persistence round trips, %zu corruption cases, v2/v3/v4 migration\n", good.size() * 8);
}
