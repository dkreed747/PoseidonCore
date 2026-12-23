#pragma once

#include <string_view>

namespace poseidon::triton {

// What the name of a principal may be, for whoever is told that theirs is not one. Whoever watches
// a Core sees the name of who commands it, so it is short, and nothing in it looks like more.
constexpr std::string_view kPrincipalRule = "1 to 64 letters, digits, _ and -, and not 'nobody'";

constexpr bool is_principal(std::string_view text) {
  constexpr std::string_view kLetters =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-";
  return !text.empty() && text.size() <= 64 && text != "nobody" &&
         text.find_first_not_of(kLetters) == std::string_view::npos;
}

}  // namespace poseidon::triton
