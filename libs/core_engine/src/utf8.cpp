#include "poseidon/core/engine/utf8.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace poseidon {

bool is_utf8(std::string_view bytes) {
  while (!bytes.empty()) {
    const auto lead = static_cast<unsigned char>(bytes.front());
    const auto ones = static_cast<std::size_t>(std::countl_one(lead));
    const std::size_t length = std::max<std::size_t>(ones, 1);
    if (ones == 1 || length > 4 || length > bytes.size()) {
      return false;
    }
    std::uint32_t code = lead & (0xFFU >> ones);
    for (const char next : bytes.substr(1, length - 1)) {
      const auto byte = static_cast<unsigned char>(next);
      if (std::countl_one(byte) != 1) {
        return false;
      }
      code = (code << 6U) | (byte & 0x3FU);
    }
    constexpr std::array<std::uint32_t, 5> kLeast{0, 0, 0x80, 0x800, 0x10000};
    if (code < kLeast.at(length) || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) {
      return false;
    }
    bytes.remove_prefix(length);
  }
  return true;
}

}  // namespace poseidon
