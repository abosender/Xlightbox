#include <cassert>
#include <cstdio>
#include <string>
#include "light_api.h"

using namespace light;
static State update(const char *body, const State &current, SavePolicy expected = SavePolicy::Auto) {
  DynamicJsonDocument document(3072);
  assert(!parseBody(body, std::strlen(body), document));
  State result;
  SavePolicy policy;
  const char *error = parseUpdate(document.as<JsonVariantConst>(), current, result, policy);
  if (error) std::fprintf(stderr, "%s: %s\n", body, error);
  assert(!error && policy == expected);
  return result;
}
static void reject(const char *body, const State &current) {
  DynamicJsonDocument document(3072);
  State result = current;
  SavePolicy policy = SavePolicy::None;
  const char *error = parseBody(body, std::strlen(body), document);
  if (!error) error = parseUpdate(document.as<JsonVariantConst>(), current, result, policy);
  if (!error) std::fprintf(stderr, "Unexpectedly accepted: %s\n", body);
  assert(error);
  assert(equal(result, current) && policy == SavePolicy::None);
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
