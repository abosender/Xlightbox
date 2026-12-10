#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace lightble {
constexpr char kService[] = "67d4c100-8c7a-4b75-9f55-23d61482a001";
constexpr char kCommand[] = "67d4c101-8c7a-4b75-9f55-23d61482a001";
constexpr char kResponse[] = "67d4c102-8c7a-4b75-9f55-23d61482a001";
constexpr size_t kMaxMessage = 2048, kMaxFrame = 244, kHeader = 6;
constexpr uint32_t kTimeoutMs = 10000;
// All multibyte integers are little endian. Header: version, flags, id16, sequence16.
inline uint16_t u16(const uint8_t* p) { return uint16_t(p[0]) | uint16_t(p[1]) << 8; }
inline void put16(uint8_t* p, uint16_t n) { p[0] = n; p[1] = n >> 8; }
enum class Result { More, Complete, Invalid };
struct Assembly {
  std::array<char, kMaxMessage + 1> data{};
  size_t size = 0;
  uint16_t id = 0, sequence = 0;
  uint32_t touched = 0;
  bool active = false;
  void reset() { size = 0; id = sequence = 0; active = false; }
  bool expired(uint32_t now) const { return active && uint32_t(now - touched) >= kTimeoutMs; }
  Result accept(const uint8_t* p, size_t n, uint32_t now) {
    if (n <= kHeader || n > kMaxFrame || p[0] != 1 || (p[1] & ~3) || !u16(p + 2))
      return Result::Invalid;
    const bool start = p[1] & 1, end = p[1] & 2;
    if (expired(now)) return Result::Invalid;
    if (start) {
      if (active || u16(p + 4) != 0) return Result::Invalid;
      size = 0; id = u16(p + 2); sequence = 0; active = true;
    }
    if (!active || u16(p + 2) != id || u16(p + 4) != sequence || size + n - kHeader > kMaxMessage)
      return Result::Invalid;
    std::memcpy(data.data() + size, p + kHeader, n - kHeader);
    size += n - kHeader; data[size] = 0; ++sequence; touched = now;
    if (end) { active = false; return Result::Complete; }
    return Result::More;
  }
};
inline size_t frame(const char* data, size_t size, size_t offset, uint16_t id,
                    uint16_t sequence, size_t limit, uint8_t* out) {
  if (!id || offset >= size || size > kMaxMessage || limit <= kHeader) return 0;
  const size_t count = std::min(size - offset, std::min(limit, kMaxFrame) - kHeader);
  out[0] = 1; out[1] = (offset == 0 ? 1 : 0) | (offset + count == size ? 2 : 0);
  put16(out + 2, id); put16(out + 4, sequence);
  std::memcpy(out + kHeader, data + offset, count);
  return count + kHeader;
}
} // namespace lightble
