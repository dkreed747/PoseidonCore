#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "poseidon/core/team/frame.hpp"

namespace poseidon::team {

class Writer {
 public:
  template <std::unsigned_integral... T>
  void put(T... numbers) {
    (one(numbers), ...);
  }
  void put(const Bytes& more) { bytes_.insert(bytes_.end(), more.begin(), more.end()); }
  void put(std::string_view text) {
    std::ranges::transform(text, std::back_inserter(bytes_),
                           [](char letter) { return static_cast<std::byte>(letter); });
  }
  void put(const Id& whose) {
    for (const std::uint8_t byte : whose.bytes) {
      put(byte);
    }
  }
  [[nodiscard]] Bytes take() { return std::move(bytes_); }

 private:
  template <std::unsigned_integral T>
  void one(T number) {
    for (std::size_t left = sizeof(T); left-- > 0;) {
      bytes_.push_back(static_cast<std::byte>(number >> (8 * left)));
    }
  }
  Bytes bytes_;
};

class Reader {
 public:
  explicit Reader(std::span<const std::byte> bytes) : bytes_{bytes} {}
  template <std::unsigned_integral... T>
  void get(T&... numbers) {
    (one(numbers), ...);
  }
  void get(Id& whose) {
    for (std::uint8_t& byte : whose.bytes) {
      get(byte);
    }
  }
  std::span<const std::byte> take(std::size_t count) {
    good_ = good_ && count <= bytes_.size();
    const auto front = bytes_.first(good_ ? count : 0);
    bytes_ = bytes_.subspan(front.size());
    return front;
  }
  std::string text(std::size_t count) {
    std::string read;
    std::ranges::transform(take(count), std::back_inserter(read),
                           [](std::byte byte) { return static_cast<char>(byte); });
    return read;
  }
  void fail() { good_ = false; }
  [[nodiscard]] std::size_t left() const { return bytes_.size(); }
  [[nodiscard]] bool good() const { return good_; }

 private:
  template <std::unsigned_integral T>
  void one(T& number) {
    std::uint64_t all = 0;
    for (const std::byte each : take(sizeof(T))) {
      all = (all << 8U) | std::to_integer<std::uint64_t>(each);
    }
    number = static_cast<T>(all);
  }
  std::span<const std::byte> bytes_;
  bool good_ = true;
};

}  // namespace poseidon::team
