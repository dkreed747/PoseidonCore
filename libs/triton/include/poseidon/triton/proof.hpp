#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace poseidon::triton {

constexpr std::size_t kKeyBytes = 32;
constexpr std::string_view kKeyRule = "64 hex digits, as `poseidon key` prints them";

constexpr std::string_view kSecretMark = "secret-";

std::string random_bytes(std::size_t count);
std::optional<std::string> key_from(std::string_view hex);
std::optional<std::string> secret_from(std::string_view text);
std::string key_text(std::string_view key);
std::string public_key(std::string_view secret);

std::string proven(std::string_view key, std::string request, std::string_view secret);
bool is_proven(std::string_view key, std::string_view request, std::string_view public_key);
std::string_view proof_in(std::string_view request);

}  // namespace poseidon::triton
