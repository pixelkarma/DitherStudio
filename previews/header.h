#pragma once
#include <cstdint>
#include <cstring>
namespace Preview {
constexpr unsigned limit = 512;
constexpr unsigned maxBytes = 2 * 1024 * 1024;
inline unsigned number(const unsigned char *p) {
  return (unsigned(p[0]) << 24) | (unsigned(p[1]) << 16) |
         (unsigned(p[2]) << 8) | p[3];
}
inline unsigned length(const void *header) {
  auto p = static_cast<const unsigned char *>(header);
  if (std::memcmp(p, "DST2", 4))
    return 0;
  unsigned n = number(p + 4);
  return n >= 33 && n <= maxBytes ? n : 0;
}
inline bool valid(const void *png) {
  auto p = static_cast<const unsigned char *>(png);
  return !std::memcmp(p, "\211PNG\r\n\032\n\0\0\0\rIHDR", 16) &&
         number(p + 16) && number(p + 16) <= limit && number(p + 20) &&
         number(p + 20) <= limit;
}
} // namespace Preview
