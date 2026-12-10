#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace light {
constexpr size_t kCount = 8;
constexpr uint32_t kMinPeriod = 500, kMaxPeriod = 60000;
struct Color { uint8_t r, g, b; };
enum class Effect : uint8_t { Static = 0, Breathe = 1 };
struct State {
  std::array<Color, kCount> colors;
  uint8_t brightness = 40;
  bool on = true;
  Effect effect = Effect::Static;
  uint32_t periodMs = 4000;
  uint8_t minPercent = 10, maxPercent = 100;
  State() { colors.fill(Color{255, 170, 70}); }
};
inline bool sameColor(Color a, Color b) { return a.r == b.r && a.g == b.g && a.b == b.b; }
inline bool uniform(const State &s) {
  for (size_t i = 1; i < kCount; ++i) if (!sameColor(s.colors[0], s.colors[i])) return false;
  return true;
}
inline bool sameEffect(const State &a, const State &b) {
  return a.effect == b.effect && a.periodMs == b.periodMs &&
         a.minPercent == b.minPercent && a.maxPercent == b.maxPercent;
}
inline bool equal(const State &a, const State &b) {
  if (a.on != b.on || a.brightness != b.brightness || !sameEffect(a, b)) return false;
  for (size_t i = 0; i < kCount; ++i) if (!sameColor(a.colors[i], b.colors[i])) return false;
  return true;
}
inline bool valid(const State &s) {
  return s.brightness <= 100 && (s.effect == Effect::Static || s.effect == Effect::Breathe) &&
         s.periodMs >= kMinPeriod && s.periodMs <= kMaxPeriod &&
         s.minPercent <= s.maxPercent && s.maxPercent <= 100;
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
// Minimum -> maximum -> minimum, smoothly; phase is independent of saved state.
inline uint16_t envelope(const State &s, uint32_t phaseMs) {
  if (s.effect == Effect::Static) return 1000;
  const double phase = double(phaseMs % s.periodMs) / s.periodMs;
  const double wave = (1.0 - std::cos(6.283185307179586 * phase)) * 0.5;
  return uint16_t(s.minPercent * 10 + (s.maxPercent - s.minPercent) * 10 * wave + 0.5);
}
inline Color outputColor(const State &s, size_t index, uint8_t maxOutput, uint32_t phaseMs) {
  if (!s.on || index >= kCount) return Color{0, 0, 0};
  const uint64_t factor = uint64_t(s.brightness) * maxOutput * envelope(s, phaseMs);
  auto scale = [factor](uint8_t channel) -> uint8_t {
    return uint8_t((channel * factor + 12750000ULL) / 25500000ULL);
  };
  const Color c = s.colors[index];
  return Color{scale(c.r), scale(c.g), scale(c.b)};
}
inline uint32_t advancePhase(uint32_t phase, uint32_t elapsed, uint32_t period) {
  return uint32_t((uint64_t(phase) + elapsed) % period);
}

// Stable byte representation, no compiler padding: header(14), RGB(24), CRC32(4).
constexpr size_t kRecordSize = 18 + kCount * 3;
using Record = std::array<uint8_t, kRecordSize>;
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
  bytes[0] = 'X'; bytes[1] = 'L'; bytes[2] = 'B'; bytes[3] = 2;
  bytes[4] = kCount; bytes[5] = s.brightness; bytes[6] = s.on ? 1 : 0;
  bytes[7] = uint8_t(s.effect); write32(&bytes[8], s.periodMs);
  bytes[12] = s.minPercent; bytes[13] = s.maxPercent;
  for (size_t i = 0; i < kCount; ++i) {
    bytes[14 + 3 * i] = s.colors[i].r;
    bytes[15 + 3 * i] = s.colors[i].g;
    bytes[16 + 3 * i] = s.colors[i].b;
  }
  write32(&bytes[kRecordSize - 4], crc32(bytes.data(), kRecordSize - 4));
  return bytes;
}
inline bool decode(const Record &bytes, State &out) {
  if (bytes[0] != 'X' || bytes[1] != 'L' || bytes[2] != 'B' || bytes[3] != 2 ||
      bytes[4] != kCount || bytes[6] > 1 || bytes[7] > 1 ||
      read32(&bytes[kRecordSize - 4]) != crc32(bytes.data(), kRecordSize - 4)) return false;
  State next;
  next.brightness = bytes[5]; next.on = bytes[6] == 1; next.effect = Effect(bytes[7]);
  next.periodMs = read32(&bytes[8]); next.minPercent = bytes[12]; next.maxPercent = bytes[13];
  for (size_t i = 0; i < kCount; ++i)
    next.colors[i] = Color{bytes[14 + 3 * i], bytes[15 + 3 * i], bytes[16 + 3 * i]};
  if (!valid(next)) return false;
  out = next;
  return true;
}
inline bool decodeLegacy(uint64_t value, State &out) {
  if ((value >> 48) != 0x5841 || ((value >> 33) & 0x7fff) != 0 ||
      ((value >> 24) & 0xff) > 100) return false;
  State next;
  next.colors.fill(Color{uint8_t(value >> 16), uint8_t(value >> 8), uint8_t(value)});
  next.brightness = uint8_t(value >> 24); next.on = ((value >> 32) & 1) != 0;
  out = next;
  return true;
}
} // namespace light
