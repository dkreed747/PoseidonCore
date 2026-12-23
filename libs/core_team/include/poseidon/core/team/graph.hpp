#pragma once

#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "poseidon/core/team/frame.hpp"
#include "poseidon/core/team/operators.hpp"
#include "poseidon/team.hpp"

namespace poseidon::team {

struct Self {
  std::uint8_t number = 0;
  Id id;
  std::string name;
  std::uint8_t run = 0;
  Operators operators;
};

using Steps = std::map<std::uint8_t, std::uint8_t>;

struct Way {
  std::uint8_t next = 0;
  double latency_s = 0;
  bool operator==(const Way&) const = default;
};
using Ways = std::map<std::uint8_t, Way>;

class Graph {
 public:
  explicit Graph(const Self& self);

  void set_mission(MissionState state, double now);
  void set_holder(std::uint8_t number, double now);
  bool set_heard(const std::string& link, const Steps& robots, double now);
  bool take(std::uint8_t from, const Item& item, Beacon beacon, double written);
  bool forget(std::uint8_t robot);

  [[nodiscard]] std::vector<Item> to_send(const std::string& link, double now);
  void sent(const std::string& link, const Item& item);

  [[nodiscard]] Ways ways() const;
  [[nodiscard]] const Beacon* told_by(std::uint8_t robot) const;

 private:
  struct Told {
    Beacon beacon;
    std::uint8_t run = 0;
    std::uint16_t sequence = 0;
    double written = -std::numeric_limits<double>::infinity();
    std::uint8_t hops = kHops;
    std::uint8_t from = 0;
  };
  struct Link {
    Steps hears;
    std::map<std::uint8_t, ValueId> passed_on;
  };

  static ValueId id_of(std::uint8_t source, const Told& told);
  void renew(double now);
  [[nodiscard]] std::optional<std::uint8_t> step_between(std::uint8_t one,
                                                         std::uint8_t other) const;
  [[nodiscard]] bool is_needed(const Link& link, std::uint8_t source, const Told& told) const;

  std::uint8_t number_;
  std::map<std::uint8_t, Told> told_;
  std::map<std::string, Link> links_;
};

}  // namespace poseidon::team
