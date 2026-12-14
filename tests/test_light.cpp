#include <cassert>
#include <cstdio>
#include <string>
#include "light_api.h"

using namespace light;
static State update(const char *body, const State &current, SavePolicy expected = SavePolicy::Auto) {
  DynamicJsonDocument document(8192); // matches firmware capacity for 72 pixels
  const char *bodyError = parseBody(body, std::strlen(body), document);
  if (bodyError) std::fprintf(stderr, "%s: %s\n", body, bodyError);
  assert(!bodyError);
  State result;
  SavePolicy policy;
  const char *error = parseUpdate(document.as<JsonVariantConst>(), current, result, policy);
  if (error) std::fprintf(stderr, "%s: %s\n", body, error);
  assert(!error && policy == expected);
  return result;
}
static void reject(const char *body, const State &current) {
  DynamicJsonDocument document(8192); // matches firmware capacity for 72 pixels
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
  assert(valid(defaults) && uniform(defaults) && defaults.brightness == 45 && defaults.on);
  assert(defaults.gammaQ == kDefaultGammaQ && tailGamma(defaults) == 1.8);
  State all = update(R"({"color":"#55aAff","brightness":25,"on":true,"save":"now"})", defaults, SavePolicy::Now);
  for (Color c : all.colors) assert(sameColor(c, Color{85,170,255}));
  State perPixel = update(R"({"pixels":[{"index":0,"color":"#FF0000"},{"index":71,"color":"#0000FF"}],"save":"none"})", all, SavePolicy::None);
  assert(!uniform(perPixel) && sameColor(perPixel.colors[1], all.colors[1]));
  assert(sameColor(perPixel.colors[0], Color{255,0,0}) && sameColor(perPixel.colors[71], Color{0,0,255}));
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
  // tail = 3: head at index 0 fades over the last two LEDs of the ring.
  assert(sameColor(outputColor(flow, 0, 255, 0), Color{255,255,255}));
  assert(sameColor(outputColor(flow, kCount - 1, 255, 0), Color{123,123,123}));
  assert(sameColor(outputColor(flow, kCount - 2, 255, 0), Color{35,35,35}));
  assert(sameColor(outputColor(flow, kCount - 3, 255, 0), Color{0,0,0}));
  // Half a period moves the head to kCount/2, so two LEDs behind it is mid-tail.
  assert(sameColor(outputColor(flow, kCount / 2 - 2, 255, 2000), Color{35,35,35}));
  linearTail.colors.fill(Color{255,255,255}); linearTail.brightness = 100;
  darkTail.colors.fill(Color{255,255,255}); darkTail.brightness = 100;
  assert(outputColor(linearTail, kCount - 1, 255, 0).r == 170); // gamma 1.0 -> linear tail
  assert(outputColor(darkTail, kCount - 1, 255, 0).r < 123);    // gamma 2.5 -> darker tail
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
    R"({"pixels":[{"index":72,"color":"#FFFFFF"}]})", R"({"pixels":[{"index":73,"color":"#FFFFFF"}]})",
    R"({"pixels":[{"index":-1,"color":"#FFFFFF"}]})",
    R"({"pixels":[{"index":1.2,"color":"#FFFFFF"}]})", R"({"pixels":[{"index":true,"color":"#FFFFFF"}]})",
    R"({"pixels":[{"index":1}]})", R"({"pixels":[{"index":1,"color":"#FFFFFF","other":0}]})",
    R"({"pixels":[{"index":1,"color":"#FF0000"},{"index":1,"color":"#00FF00"}]})",
    R"({"brightness":10,"pixels":[{"index":1,"color":"#FF0000"},{"index":2,"color":"bad"}]})",
    R"({"effect":null})", R"({"effect":{}})", R"({"effect":{"type":"rainbow"}})",
    R"({"effect":{"type":"breathe","periodMs":499}})", R"({"effect":{"type":"breathe","periodMs":60001}})",
    R"({"effect":{"type":"breathe","periodMs":"4000"}})", R"({"effect":{"type":"breathe","minPercent":80,"maxPercent":20}})",
    R"({"effect":{"type":"breathe","maxPercent":101}})", R"({"effect":{"type":"static","unknown":true}})",
    R"({"effect":{"type":"flow","tail":0}})", R"({"effect":{"type":"flow","tail":73}})",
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
  // 72-entry payload is the accepted maximum; 73 entries must be rejected.
  std::string pixels;
  for (size_t i = 0; i < kCount; ++i) {
    if (i) pixels += ',';
    char pixel[48];
    std::snprintf(pixel, sizeof(pixel), "{\"index\":%zu,\"color\":\"#%02X00%02X\"}", i, unsigned(i), unsigned(i));
    pixels += pixel;
  }
  const std::string full = "{\"pixels\":[" + pixels + "],\"save\":\"none\"}";
  const State every = update(full.c_str(), breathe, SavePolicy::None);
  for (size_t i = 0; i < kCount; ++i)
    assert(sameColor(every.colors[i], Color{uint8_t(i), 0, uint8_t(i)}));
  const std::string tooMany = "{\"pixels\":[" + pixels + ",{\"index\":0,\"color\":\"#FFFFFF\"}],\"save\":\"none\"}";
  reject(tooMany.c_str(), breathe); // kCount + 1 entries
  {
    // Validation text must name the compiled count, not a hard-coded 8.
    struct Case { const char *json; const char *message; };
    const Case cases[] = {
      {R"({"pixels":[{"index":72,"color":"#FFFFFF"}]})", "pixel index must be an integer in 0..71"},
      {R"({"effect":{"type":"flow","tail":73}})", "tail must be an integer in 1..72"},
      {tooMany.c_str(), "pixels must contain 1..72 entries"},
    };
    for (const Case &item : cases) {
      DynamicJsonDocument document(8192); // matches firmware capacity for 72 pixels
      State result = breathe;
      SavePolicy policy = SavePolicy::None;
      assert(!parseBody(item.json, std::strlen(item.json), document));
      const char *error = parseUpdate(document.as<JsonVariantConst>(), breathe, result, policy);
      if (!error || std::strcmp(error, item.message))
        std::fprintf(stderr, "expected \"%s\", got \"%s\"\n", item.message, error ? error : "(accepted)");
      assert(error && !std::strcmp(error, item.message));
      assert(equal(result, breathe) && policy == SavePolicy::None);
    }
  }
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
    varied.tail = 1+rand()%kCount; varied.curve = Curve(rand()%5);
    varied.gammaQ = kMinGammaQ + rand()%(kMaxGammaQ-kMinGammaQ+1);
    assert(decode(encode(varied), decoded) && equal(varied, decoded));
  }
  // v6 layout: version 6, byte 4 = 72, gammaQ at byte 16, colors at byte 17.
  assert(kRecordSize == 237 && kRecordSizeV5 == 111 && kRecordSizeV4 == 45 &&
         kRecordSizeV3 == 44 && kRecordSizeV2 == 42);
  assert(kLegacyCount == 8 && kLegacyV5Count == 30 && kCount == 72);
  assert(good[3] == 6 && good[4] == kCount && good[16] == breathe.gammaQ);
  assert(good[kRecordSize - 4] == uint8_t(crc32(good.data(), kRecordSize - 4)));
  State legacy = breathe;
  for (size_t i = 0; i < kLegacyCount; ++i)
    legacy.colors[i] = Color{uint8_t(10 + i), uint8_t(20 + i), uint8_t(30 + i)};
  State legacyV5 = breathe;
  for (size_t i = 0; i < kLegacyV5Count; ++i)
    legacyV5.colors[i] = Color{uint8_t(40 + i), uint8_t(50 + i), uint8_t(60 + i)};
  auto checkMigration = [](const State &migrated, const State &source, size_t stored,
                           bool hasGamma, uint8_t tail, Curve curve) {
    assert(migrated.brightness == source.brightness && migrated.on == source.on &&
           migrated.effect == source.effect && migrated.periodMs == source.periodMs &&
           migrated.minPercent == source.minPercent && migrated.maxPercent == source.maxPercent);
    assert(migrated.gammaQ == (hasGamma ? source.gammaQ : kDefaultGammaQ));
    assert(migrated.tail == tail && migrated.curve == curve);
    for (size_t i = 0; i < stored; ++i) assert(sameColor(migrated.colors[i], source.colors[i]));
    for (size_t i = stored; i < kCount; ++i)
      assert(sameColor(migrated.colors[i], Color{255, 170, 70})); // warm-yellow #FFAA46 default
  };
  // v5 record written by the 30-LED firmware: 111 bytes, count byte 30.
  RecordV5 v5{};
  v5[0] = 'X'; v5[1] = 'L'; v5[2] = 'B'; v5[3] = 5; v5[4] = kLegacyV5Count;
  v5[5] = legacyV5.brightness; v5[6] = legacyV5.on ? 1 : 0; v5[7] = uint8_t(legacyV5.effect);
  write32(&v5[8], legacyV5.periodMs); v5[12] = legacyV5.minPercent; v5[13] = legacyV5.maxPercent;
  v5[14] = legacyV5.tail; v5[15] = uint8_t(legacyV5.curve); v5[16] = legacyV5.gammaQ;
  for (size_t i = 0; i < kLegacyV5Count; ++i) {
    v5[17 + 3 * i] = legacyV5.colors[i].r;
    v5[18 + 3 * i] = legacyV5.colors[i].g;
    v5[19 + 3 * i] = legacyV5.colors[i].b;
  }
  write32(&v5[kRecordSizeV5 - 4], crc32(v5.data(), kRecordSizeV5 - 4));
  State migrated;
  assert(decode(v5, migrated));
  checkMigration(migrated, legacyV5, kLegacyV5Count, true, legacyV5.tail, legacyV5.curve);
  for (size_t i = kLegacyV5Count; i < kCount; ++i) // 30..71 filled with warm yellow
    assert(sameColor(migrated.colors[i], Color{255, 170, 70}));
  // A migrated state re-encodes as v6 with the full 72-LED palette.
  assert(decode(encode(migrated), decoded) && equal(decoded, migrated));
  assert(encode(migrated)[3] == 6 && encode(migrated)[4] == kCount);
  RecordV2 v2{};
  v2[0] = 'X'; v2[1] = 'L'; v2[2] = 'B'; v2[3] = 2; v2[4] = kLegacyCount;
  v2[5] = legacy.brightness; v2[6] = legacy.on ? 1 : 0; v2[7] = uint8_t(legacy.effect);
  write32(&v2[8], legacy.periodMs); v2[12] = legacy.minPercent; v2[13] = legacy.maxPercent;
  for (size_t i = 0; i < kLegacyCount; ++i) {
    v2[14 + 3 * i] = legacy.colors[i].r;
    v2[15 + 3 * i] = legacy.colors[i].g;
    v2[16 + 3 * i] = legacy.colors[i].b;
  }
  write32(&v2[kRecordSizeV2 - 4], crc32(v2.data(), kRecordSizeV2 - 4));
  assert(decode(v2, migrated));
  checkMigration(migrated, legacy, kLegacyCount, false, 8, Curve::Cosine); // v2 had no tail/curve/gamma
  RecordV3 v3{};
  v3[0] = 'X'; v3[1] = 'L'; v3[2] = 'B'; v3[3] = 3; v3[4] = kLegacyCount;
  v3[5] = legacy.brightness; v3[6] = legacy.on ? 1 : 0; v3[7] = uint8_t(legacy.effect);
  write32(&v3[8], legacy.periodMs); v3[12] = legacy.minPercent; v3[13] = legacy.maxPercent;
  v3[14] = legacy.tail; v3[15] = uint8_t(legacy.curve);
  for (size_t i = 0; i < kLegacyCount; ++i) {
    v3[16 + 3 * i] = legacy.colors[i].r;
    v3[17 + 3 * i] = legacy.colors[i].g;
    v3[18 + 3 * i] = legacy.colors[i].b;
  }
  write32(&v3[kRecordSizeV3 - 4], crc32(v3.data(), kRecordSizeV3 - 4));
  assert(decode(v3, migrated));
  checkMigration(migrated, legacy, kLegacyCount, false, legacy.tail, legacy.curve); // v3 keeps tail/curve only
  State gammaState = breathe; gammaState.gammaQ = 125;
  assert(decode(encode(gammaState), decoded) && equal(decoded, gammaState));
  RecordV4 oldV4{};
  legacy.gammaQ = 100; // v4 stores gammaQ; 2.2.3 curveStrength 100 -> gamma 2.0
  oldV4[0] = 'X'; oldV4[1] = 'L'; oldV4[2] = 'B'; oldV4[3] = 4; oldV4[4] = kLegacyCount;
  oldV4[5] = legacy.brightness; oldV4[6] = legacy.on ? 1 : 0; oldV4[7] = uint8_t(legacy.effect);
  write32(&oldV4[8], legacy.periodMs); oldV4[12] = legacy.minPercent; oldV4[13] = legacy.maxPercent;
  oldV4[14] = legacy.tail; oldV4[15] = uint8_t(legacy.curve); oldV4[16] = 100; // gamma 2.0
  for (size_t i = 0; i < kLegacyCount; ++i) {
    oldV4[17 + 3 * i] = legacy.colors[i].r;
    oldV4[18 + 3 * i] = legacy.colors[i].g;
    oldV4[19 + 3 * i] = legacy.colors[i].b;
  }
  write32(&oldV4[kRecordSizeV4 - 4], crc32(oldV4.data(), kRecordSizeV4 - 4));
  assert(decode(oldV4, migrated));
  checkMigration(migrated, legacy, kLegacyCount, true, legacy.tail, legacy.curve);
  assert(migrated.gammaQ == 100 && tailGamma(migrated) == 2.0); // v4 stored gammaQ
  for (uint8_t gammaQ : {uint8_t(0), uint8_t(24), uint8_t(151)}) {
    Record badGamma = good; badGamma[16] = gammaQ;
    write32(&badGamma[kRecordSize - 4], crc32(badGamma.data(), kRecordSize - 4));
    assert(!decode(badGamma, migrated));
  }
  Record loopCurve = good; loopCurve[15] = 5; // 2.2.3 Loop is invalid under the 5-curve model
  write32(&loopCurve[kRecordSize - 4], crc32(loopCurve.data(), kRecordSize - 4));
  assert(!decode(loopCurve, migrated));
  { // v6 requires the 237-byte size and 72 count; v5 requires 111/30; v4 requires 45/8.
    Record wrongVersion = good; wrongVersion[3] = 5; // v5 tag on a 237-byte record
    write32(&wrongVersion[kRecordSize - 4], crc32(wrongVersion.data(), kRecordSize - 4));
    assert(!decode(wrongVersion, migrated));
    Record wrongCount = good; wrongCount[4] = kLegacyCount; // v6 tag with the 8-LED count
    write32(&wrongCount[kRecordSize - 4], crc32(wrongCount.data(), kRecordSize - 4));
    assert(!decode(wrongCount, migrated));
    Record shortCount = good; shortCount[4] = kLegacyV5Count; // v6 tag with the 30-LED count
    write32(&shortCount[kRecordSize - 4], crc32(shortCount.data(), kRecordSize - 4));
    assert(!decode(shortCount, migrated));
    Record future = good; future[3] = 7; // unknown version
    write32(&future[kRecordSize - 4], crc32(future.data(), kRecordSize - 4));
    assert(!decode(future, migrated));
    RecordV4 legacyV5Tag = oldV4; legacyV5Tag[3] = 5; // v5 tag on a 45-byte record
    write32(&legacyV5Tag[kRecordSizeV4 - 4], crc32(legacyV5Tag.data(), kRecordSizeV4 - 4));
    assert(!decode(legacyV5Tag, migrated));
    RecordV4 legacyCount = oldV4; legacyCount[4] = kCount; // 45-byte record claiming 72 LEDs
    write32(&legacyCount[kRecordSizeV4 - 4], crc32(legacyCount.data(), kRecordSizeV4 - 4));
    assert(!decode(legacyCount, migrated));
    RecordV5 v5Count = v5; v5Count[4] = kCount; // 111-byte record claiming 72 LEDs
    write32(&v5Count[kRecordSizeV5 - 4], crc32(v5Count.data(), kRecordSizeV5 - 4));
    assert(!decode(v5Count, migrated));
    RecordV5 v5Version = v5; v5Version[3] = 6; // v6 tag on a 111-byte record
    write32(&v5Version[kRecordSizeV5 - 4], crc32(v5Version.data(), kRecordSizeV5 - 4));
    assert(!decode(v5Version, migrated));
    RecordV5 v5ShortCount = v5; v5ShortCount[4] = kLegacyCount; // v5 tag with the 8-LED count
    write32(&v5ShortCount[kRecordSizeV5 - 4], crc32(v5ShortCount.data(), kRecordSizeV5 - 4));
    assert(!decode(v5ShortCount, migrated));
    assert(!decode(&good[0], kRecordSize - 1, migrated));  // truncated payload
    assert(!decode(&good[0], kRecordSizeV5, migrated));    // aliased v5 size
    assert(!decode(&good[0], kRecordSizeV3, migrated));    // aliased legacy size
    assert(!decode(&v5[0], kRecordSizeV5 - 1, migrated));  // truncated v5 record
    assert(!decode(&good[0], kRecordSizeV4, migrated));    // aliased v4 size
  }
  const uint64_t old = (uint64_t(0x5841) << 48) | (uint64_t(1) << 32) | (uint64_t(25) << 24) | 0x55aaff;
  assert(decodeLegacy(old, decoded) && equal(decoded, all));
  assert(!decodeLegacy(0, decoded));
  assert(!decodeLegacy(old | (uint64_t(1) << 40), decoded));
  assert(!decodeLegacy((old & ~(uint64_t(0xff)<<24)) | (uint64_t(101)<<24), decoded));
  std::printf("PASS: v6 (72-LED) persistence round trips, %zu corruption cases, "
              "v2/v3/v4 (8-LED) and v5 (30-LED) migration\n", good.size() * 8);
}
