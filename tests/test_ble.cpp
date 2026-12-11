#include <cassert>
#include <cstdio>
#include <string>
#include "ble_protocol.h"
#include "ble_api.h"

using namespace lightble;
int main() {
  uint8_t packet[kMaxFrame];
  for (size_t length : {size_t(1), size_t(14), size_t(238), size_t(2048)}) {
    std::string text(length, 'x');
    for (size_t limit : {size_t(20), size_t(182), size_t(244), size_t(514)}) {
      Assembly assembly;
      size_t offset = 0; uint16_t sequence = 0;
      while (offset < length) {
        size_t n = frame(text.data(), text.size(), offset, 65535, sequence++, limit, packet);
        assert(n <= kMaxFrame && n <= limit && n > kHeader);
        offset += n - kHeader;
        assert(assembly.accept(packet, n, 100) == (offset == length ? Result::Complete : Result::More));
      }
      assert(assembly.id == 65535 && assembly.size == length);
      assert(std::string(assembly.data.data(), assembly.size) == text);
    }
  }
  const std::string text(2049, 'x');
  assert(frame(text.data(), text.size(), 0, 1, 0, 20, packet) == 0);
  auto first = [&]() { return frame(text.data(), 2048, 0, 1, 0, 20, packet); };
  for (int mutation = 0; mutation < 7; ++mutation) {
    Assembly a; size_t n = first();
    if (mutation == 0) packet[0] = 2;
    if (mutation == 1) packet[1] = 4;
    if (mutation == 2) packet[2] = 0;
    if (mutation == 3) packet[4] = 1;
    if (mutation == 4) packet[1] = 0;
    if (mutation == 5) n = 6;
    if (mutation == 6) n = 245;
    assert(a.accept(packet, n, 0) == Result::Invalid);
  }
  for (int mutation = 0; mutation < 5; ++mutation) {
    Assembly a; size_t n = first(); assert(a.accept(packet, n, 0) == Result::More);
    n = frame(text.data(), 2048, 14, 1, 1, 20, packet);
    if (mutation == 0) packet[2] = 2; // different request
    if (mutation == 1) packet[4] = 0; // duplicate
    if (mutation == 2) packet[4] = 2; // missing fragment
    if (mutation == 3) packet[1] = 1; // interleaved start
    assert(a.accept(packet, n, mutation == 4 ? kTimeoutMs : 1) == Result::Invalid);
  }
  Assembly wrap;
  size_t n = first(); assert(wrap.accept(packet, n, 0xfffffff0U) == Result::More);
  assert(!wrap.expired(5) && wrap.expired(kTimeoutMs));
  Assembly overflow;
  size_t offset = 0; uint16_t sequence = 0;
  while (offset < 2048) {
    n = frame(text.data(), 2048, offset, 1, sequence++, 20, packet);
    packet[1] &= ~2; offset += n - kHeader;
    assert(overflow.accept(packet, n, 0) == Result::More);
  }
  packet[1] = 2; put16(packet + 4, sequence);
  assert(overflow.accept(packet, 7, 1) == Result::Invalid);
  overflow.reset();
  n = frame("{}", 2, 0, 7, 0, 20, packet);
  assert(overflow.accept(packet, n, 2) == Result::Complete);
  assert(overflow.accept(packet, n, 3) == Result::Complete); // New transaction; no hidden replay cache.

  const char* valid[] = {R"({"op":"info"})", R"({"op":"get"})", R"({"op":"save"})",
      R"({"op":"set","state":{"pixels":[{"index":0,"color":"#FF0000"},{"index":7,"color":"#0000FF"}],"effect":{"type":"breathe","periodMs":500},"save":"none"}})"};
  for (const char* json : valid) {
    DynamicJsonDocument doc(4096); Operation op;
    assert(!light::parseBody(json, std::strlen(json), doc));
    assert(!operation(doc.as<JsonVariantConst>(), op));
    if (op == Operation::Set) {
      light::State before, after; light::SavePolicy policy;
      assert(!light::parseUpdate(doc["state"], before, after, policy));
      assert(after.effect == light::Effect::Breathe && after.periodMs == 500);
      assert(after.colors[0].r == 255 && after.colors[7].b == 255 && policy == light::SavePolicy::None);
    }
  }
  {
    const char* json = R"({"op":"set","state":{"effect":{"type":"flow","periodMs":1500,"tail":3,"curve":"easeInOut","gamma":2.0},"save":"now"}})";
    DynamicJsonDocument doc(4096); Operation op;
    assert(!light::parseBody(json, std::strlen(json), doc));
    assert(!operation(doc.as<JsonVariantConst>(), op) && op == Operation::Set);
    light::State before, after; light::SavePolicy policy;
    assert(!light::parseUpdate(doc["state"], before, after, policy));
    assert(after.effect == light::Effect::Flow && after.periodMs == 1500 &&
           after.tail == 3 && after.curve == light::Curve::EaseInOut &&
           after.gammaQ == 100 && policy == light::SavePolicy::Now);
  }
  {
    const char* json = R"({"op":"set","state":{"effect":{"type":"flow","gamma":3.5}}})";
    DynamicJsonDocument doc(4096); Operation op;
    assert(!light::parseBody(json, std::strlen(json), doc));
    assert(!operation(doc.as<JsonVariantConst>(), op));
    light::State before, after; light::SavePolicy policy;
    assert(light::parseUpdate(doc["state"], before, after, policy) != nullptr);
  }
  {
    const char* json = R"({"op":"set","state":{"effect":{"type":"sound","frameMs":40,"levels":[0,100,50],"startDelayMs":0},"save":"now"}})";
    DynamicJsonDocument doc(4096); Operation op;
    assert(!light::parseBody(json, std::strlen(json), doc));
    assert(!operation(doc.as<JsonVariantConst>(), op) && op == Operation::Set);
    light::State before, after; light::SavePolicy policy;
    assert(!light::parseUpdate(doc["state"], before, after, policy));
    assert(after.effect == light::Effect::Sound && after.soundCount == 3 &&
           after.soundFrameMs == 40 && after.soundLevels[1] == 100 &&
           policy == light::SavePolicy::None); // save=now forced to none for sound
  }
  {
    const char* json = R"({"op":"set","state":{"effect":{"type":"sound","levels":[0,101]}}})";
    DynamicJsonDocument doc(4096); Operation op;
    assert(!light::parseBody(json, std::strlen(json), doc));
    assert(!operation(doc.as<JsonVariantConst>(), op));
    light::State before, after; light::SavePolicy policy;
    assert(light::parseUpdate(doc["state"], before, after, policy) != nullptr);
  }
  const char* invalid[] = {"[]", "{}", R"({"op":1})", R"({"op":"unknown"})",
      R"({"op":"get","state":{}})", R"({"op":"set"})", R"({"op":"set","state":[]})",
      R"({"op":"save","extra":true})", R"({"op":"set","state":{},"extra":true})"};
  for (const char* json : invalid) {
    DynamicJsonDocument doc(4096); Operation op;
    assert(!light::parseBody(json, std::strlen(json), doc));
    assert(operation(doc.as<JsonVariantConst>(), op));
  }
  std::puts("PASS: BLE frame MTU/size boundaries, corruption/order/timeout/overflow/reconnect and JSON operations");
}
