#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

#include "poseidon/core/team/frame.hpp"

namespace poseidon::team {

class PartsToSend {
 public:
  struct Whole {
    Item item;
    double max_age_s = std::numeric_limits<double>::infinity();
  };
  std::optional<Item> next(const Whole& whole, double now, std::size_t room);
  std::optional<Item> sent(const Item& item);
  [[nodiscard]] bool are_too_slow_for(const Item& item) const;
  void try_all_again() { late_.clear(); }

 private:
  struct Cut {
    Item whole;
    std::vector<Item> parts;
    double at = 0;
    std::size_t next = 0;
  };
  using Whose = std::pair<std::uint8_t, std::uint8_t>;
  static Whose whose(const Item& item);
  std::map<Whose, Cut> cuts_;
  std::map<Whose, int> late_;
};

class PartsHeard {
 public:
  static constexpr std::size_t kMostBytes = 262'144;
  static constexpr std::size_t kBytesBesideContent = 64;
  static constexpr double kKeptFor = 3600;

  std::optional<Item> join(std::uint8_t link, const Item& part, double now);
  [[nodiscard]] std::size_t bytes() const { return bytes_; }

 private:
  struct Open {
    ValueId id;
    std::uint8_t hops = kHops;
    double written = 0;
    std::uint16_t of = 0;
    double last = 0;
    std::size_t bytes = 0;
    std::map<std::uint16_t, Bytes> parts;
  };
  using Place = std::tuple<std::uint8_t, std::uint8_t, std::uint8_t>;
  using Opened = std::map<Place, Open>;
  Opened::iterator drop(Opened::iterator open);
  void drop_old(double now);
  Opened open_;
  std::size_t bytes_ = 0;
};

}  // namespace poseidon::team
