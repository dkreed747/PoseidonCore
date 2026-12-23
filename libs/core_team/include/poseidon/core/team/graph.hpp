#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "poseidon/core/team/frame.hpp"

namespace poseidon::team {

using Steps = std::map<std::uint8_t, std::uint8_t>;

struct Way {
  std::uint8_t next = 0;
  double latency_s = 0;
  bool operator==(const Way&) const = default;
};
using Ways = std::map<std::uint8_t, Way>;

class Graph {
 public:
  Graph(std::uint8_t number, std::uint32_t check);

  bool link_hears(const std::string& link, const Steps& robots, double now);
  bool take(std::uint8_t from, const Item& item, Beacon beacon, double written);
  bool forget(std::uint8_t robot);

  [[nodiscard]] std::vector<Item> to_send(const std::string& link, double now) const;
  void sent(const std::string& link, const Item& item);

  [[nodiscard]] Ways ways() const;

 private:
  struct Told {
    Beacon beacon;
    std::uint16_t sequence = 0;
    double written = 0;
    std::uint8_t hops = kHops;
    std::uint8_t from = 0;
  };
  struct Link {
    Steps hears;
    std::map<std::uint8_t, std::uint16_t> passed_on;
  };

  [[nodiscard]] std::optional<std::uint8_t> step_between(std::uint8_t one,
                                                         std::uint8_t other) const;
  [[nodiscard]] bool is_needed(const Link& link, std::uint8_t source, const Told& told) const;

  std::uint8_t number_;
  std::map<std::uint8_t, Told> told_;
  std::map<std::string, Link> links_;
};

}  // namespace poseidon::team
