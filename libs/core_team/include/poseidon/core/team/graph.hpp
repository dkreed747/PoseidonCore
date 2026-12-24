#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <set>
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

struct Way {
  std::uint8_t next = 0;
  double latency_s = 0;
  std::uint8_t link = 0;
  bool operator==(const Way&) const = default;
};
using Ways = std::map<std::uint8_t, Way>;

struct BeaconsToSend {
  std::vector<Item> news;
  std::vector<Item> repeats;
  std::vector<Item> spare;
};

struct OwnLink {
  std::size_t place = 0;
  auto operator<=>(const OwnLink&) const = default;
};
std::uint8_t link_in_frame(OwnLink link);

class Graph {
 public:
  explicit Graph(const Self& self);

  void set_mission(MissionState state, double now);
  void set_holder(std::uint8_t number, double now);
  void set_silence(std::optional<double> until, double now);
  [[nodiscard]] std::optional<double> silent_until() const { return silent_until_; }
  [[nodiscard]] double silent_until(std::uint8_t robot) const;
  bool set_heard(OwnLink link, const Ears& robots, double now);
  bool take(std::uint8_t from, const Item& item, Beacon beacon, double written);
  bool forget(std::uint8_t robot);

  [[nodiscard]] Item own(double now);
  [[nodiscard]] BeaconsToSend to_send(OwnLink link, double now);
  void sent(OwnLink link, const Item& item);

  [[nodiscard]] const Ways& ways() const { return ways_; }
  [[nodiscard]] const Ears& hearers() const { return heard_by_.at(number_); }
  [[nodiscard]] const Beacon* told_by(std::uint8_t robot) const;

 private:
  struct Loss {
    double at = 0;
    std::uint8_t cost = 0;
    std::optional<std::uint8_t> own;
  };
  struct Told {
    Beacon beacon;
    std::uint8_t run = 0;
    std::uint16_t sequence = 0;
    double written = -std::numeric_limits<double>::infinity();
    std::uint8_t hops = kHops;
    std::uint8_t from = 0;
    std::map<std::uint8_t, Loss> lost;
  };
  struct Link {
    Ears hears;
    std::map<std::uint8_t, Item> passed_on;
  };

  static ValueId id_of(std::uint8_t source, const Told& told);
  static Item item_of(std::uint8_t source, const Told& told, double now);
  void renew(double now);
  [[nodiscard]] bool passes_on(std::uint8_t robot) const;
  std::set<std::uint8_t> in_force_by_own_word();
  bool find_ways();
  bool doubt_own_link(OwnLink link, const Ears& before, double now);
  void doubt_where_worse(std::uint8_t robot, const Ears& before);
  bool end_doubts();
  [[nodiscard]] static bool is_over(const Loss& loss, std::uint8_t speaker, const Told& hearer);
  [[nodiscard]] Ear ear_of(std::uint8_t speaker, std::uint8_t hearer) const;
  [[nodiscard]] bool is_needed(OwnLink link, std::uint8_t source, const Told& told) const;

  std::uint8_t number_;
  std::map<std::uint8_t, Told> told_;
  std::map<OwnLink, Link> links_;
  std::optional<double> silent_until_;
  double now_ = 0;
  double first_silence_ends_ = std::numeric_limits<double>::infinity();
  std::map<std::uint8_t, std::uint8_t> heard_on_;
  std::map<std::uint8_t, Ears> heard_by_;
  Ways ways_;
};

}  // namespace poseidon::team
