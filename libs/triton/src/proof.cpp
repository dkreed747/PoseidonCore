#include "poseidon/triton/proof.hpp"

#include <openssl/evp.h>

#include <array>
#include <format>
#include <memory>
#include <random>
#include <stdexcept>

namespace poseidon::triton {
namespace {
constexpr std::string_view kHeaderWithProof = "\x0a\x42\x32\x40";
constexpr std::size_t kProof = 64;
constexpr std::size_t kTail = kHeaderWithProof.size() + kProof;

using KeyPair = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using Context = std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>;

const unsigned char* bytes_of(std::string_view text) {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
  return reinterpret_cast<const unsigned char*>(text.data());
}
void check(bool worked) {
  if (!worked) {
    throw std::runtime_error("OpenSSL has no Ed25519 here: check its configuration");
  }
}
KeyPair pair_of(std::string_view secret) {
  KeyPair pair{
      EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, bytes_of(secret), secret.size()),
      &EVP_PKEY_free};
  check(pair != nullptr);
  return pair;
}
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
std::string signed_text(std::string_view key, std::string_view request) {
  std::string text{key};
  text += '\0';
  text += request;
  return text;
}
}  // namespace

std::string random_bytes(std::size_t count) {
  std::random_device device;
  std::string bytes(count, '\0');
  for (char& byte : bytes) {
    byte = static_cast<char>(device());
  }
  return bytes;
}

std::optional<std::string> key_from(std::string_view hex) {
  constexpr std::string_view kDigits = "0123456789abcdef0123456789ABCDEF";
  if (hex.size() != 2 * kKeyBytes || hex.find_first_not_of('0') == std::string_view::npos ||
      hex.find_first_not_of(kDigits) != std::string_view::npos) {
    return std::nullopt;
  }
  std::string bytes;
  for (; !hex.empty(); hex.remove_prefix(2)) {
    bytes += static_cast<char>(((kDigits.find(hex[0]) % 16) << 4U) | (kDigits.find(hex[1]) % 16));
  }
  return bytes;
}

std::optional<std::string> secret_from(std::string_view text) {
  return text.starts_with(kSecretMark) ? key_from(text.substr(kSecretMark.size())) : std::nullopt;
}

std::string key_text(std::string_view key) {
  std::string text;
  for (const char byte : key) {
    text += std::format("{:02x}", static_cast<unsigned char>(byte));
  }
  return text;
}

std::string public_key(std::string_view secret) {
  std::array<unsigned char, kKeyBytes> key{};
  std::size_t size = key.size();
  check(EVP_PKEY_get_raw_public_key(pair_of(secret).get(), key.data(), &size) == 1);
  return {key.begin(), key.end()};
}

std::string proven(std::string_view key, std::string request, std::string_view secret) {
  const KeyPair pair = pair_of(secret);
  const Context context{EVP_MD_CTX_new(), &EVP_MD_CTX_free};
  const std::string text = signed_text(key, request);
  std::array<unsigned char, kProof> proof{};
  std::size_t size = proof.size();
  check(EVP_DigestSignInit(context.get(), nullptr, nullptr, nullptr, pair.get()) == 1 &&
        EVP_DigestSign(context.get(), proof.data(), &size, bytes_of(text), text.size()) == 1);
  request += kHeaderWithProof;
  request.append(proof.begin(), proof.end());
  return request;
}

std::string_view proof_in(std::string_view request) {
  return request.size() >= kTail &&
                 request.substr(request.size() - kTail).starts_with(kHeaderWithProof)
             ? request.substr(request.size() - kProof)
             : std::string_view{};
}

bool is_proven(std::string_view key, std::string_view request, std::string_view public_key) {
  const std::string_view proof = proof_in(request);
  if (proof.empty()) {
    return false;
  }
  const KeyPair pair{EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, bytes_of(public_key),
                                                 public_key.size()),
                     &EVP_PKEY_free};
  const Context context{EVP_MD_CTX_new(), &EVP_MD_CTX_free};
  const std::string text = signed_text(key, request.substr(0, request.size() - kTail));
  return pair != nullptr &&
         EVP_DigestVerifyInit(context.get(), nullptr, nullptr, nullptr, pair.get()) == 1 &&
         EVP_DigestVerify(context.get(), bytes_of(proof), proof.size(), bytes_of(text),
                          text.size()) == 1;
}

}  // namespace poseidon::triton
