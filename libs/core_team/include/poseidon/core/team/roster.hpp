#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "poseidon/core/team/frame.hpp"
#include "poseidon/core/team/graph.hpp"
#include "poseidon/core/team/parts.hpp"
#include "poseidon/registry.hpp"
#include "poseidon/team.hpp"

namespace poseidon::team {

struct Wanted {
  std::string role;
  std::string key;
};

struct Heard {
  Id source;
  std::uint64_t arrival = 0;
  std::shared_ptr<const Stored> value;
  double written = 0;
};

class Roster {
 public:
  using Log = std::function<void(const std::string&)>;

  Roster(const Registry& registry, const Self& self, Log log);

  void set_role(const std::string& role);
  void set_reads(const std::set<std::string>& keys);
  void set_mission(MissionState state, double now);
  void set_holder(std::uint8_t number, double now);
  void set_silence(std::optional<double> until, double now);
  void tell(std::string_view key, const Value& value, double now);
  std::optional<std::vector<Item>> next_items(double now, OwnLink link, std::size_t room);

  void set_heard(OwnLink link, const Ears& robots, double now);
  void hear(const Frame& frame, double sent);
  [[nodiscard]] double silent_until(std::uint8_t robot) const { return graph_.silent_until(robot); }
  [[nodiscard]] std::vector<Heard> last_of(const Wanted& wanted);
  [[nodiscard]] const Ways& ways() const { return graph_.ways(); }
  [[nodiscard]] std::vector<Peer> peers(double now) const;

 private:
  struct Own {
    Key key;
    Topic topic;
    std::uint16_t sequence = 0;
    double written = 0;
    std::optional<Bytes> content;
  };
  struct Stamp {
    std::uint8_t run = 0;
    std::uint16_t sequence = 0;
    std::uint8_t hops = kHops;
    double written = 0;
  };
  struct Last {
    std::uint64_t arrival = 0;
    double written = 0;
    std::shared_ptr<const Stored> value;
  };
  struct Robot {
    std::optional<std::uint32_t> id;
    Stamp id_since;
    double heard = -std::numeric_limits<double>::infinity();
    std::vector<std::uint32_t> ids_before;
    std::optional<Who> who;
    bool number_is_shared = false;
    std::optional<std::uint8_t> topics_run;
    std::map<std::uint8_t, Stamp> stamps;
    std::map<std::uint8_t, std::size_t> topics;
    std::set<std::size_t> reads;
    std::map<std::size_t, Last> values;
    PartsHeard parts;
  };

  struct Start {
    std::optional<std::uint32_t> id;
    std::uint8_t run = 0;
    bool operator==(const Start&) const = default;
  };
  using Audience = std::map<std::uint8_t, Start>;
  struct TimesSent {
    std::uint16_t sequence = 0;
    int times = 0;
  };
  struct Turn {
    std::size_t frame = 0;
    std::uint8_t next_news = 0;
    std::uint8_t next_beacon = 0;
    std::uint8_t next_spare = 0;
    std::uint8_t next_value = 0;
    std::uint8_t next_unread = 0;
    bool said_last_word = false;
    PartsToSend parts;
    Audience audience;
    std::map<std::uint8_t, TimesSent> said;
  };
  struct Candidate {
    Item item;
    std::string what;
    std::uint8_t place = 0;
    double max_age_s = std::numeric_limits<double>::infinity();
    bool has_its_turn = false;
  };
  struct ValuesToSend {
    std::vector<Candidate> wanted;
    std::vector<Candidate> unread;
  };
  struct Space {
    PartsToSend* parts = nullptr;
    double now = 0;
    std::size_t room = 0;
    std::size_t used = 0;
    bool is_closed = false;
    std::vector<Item> items;
  };

  static std::vector<Candidate> beacons(std::vector<Item> items);
  [[nodiscard]] ValuesToSend values(double now, const Turn& turn) const;
  [[nodiscard]] Audience audience() const;
  static void meet(Turn& turn, Audience audience);
  [[nodiscard]] bool is_read_by_a_neighbour(std::size_t own) const;
  std::uint8_t fill(Space& space, std::vector<Candidate> all, std::uint8_t first);
  bool note_sent(OwnLink link, const std::vector<Item>& items);
  void take_beacon(std::uint8_t from, Robot& robot, const Item& item, double sent);
  void take_silence(std::uint8_t number, const Beacon& beacon, const Stamp& now, double sent);
  void say_new_ways();
  void take(Robot& robot, const ValueId& whose, const Item& item, double sent);
  static bool is_newer(Robot& robot, std::uint8_t topic, const Stamp& now, double sent);
  bool is_from(std::uint8_t number, Robot& robot, std::uint32_t check, const Stamp& now,
               double sent);
  void match(const ValueId& whose, Robot& robot, const std::vector<Topic>& topics);
  [[nodiscard]] bool has_other_operators(const Who& who) const;
  [[nodiscard]] std::optional<Holder> holder_of(const Robot& robot, const Beacon& beacon) const;
  void say_who_is_there_instead_of(const std::string& role);
  void say_once(const std::string& what);

  std::uint8_t number_;
  std::uint8_t run_;
  Who who_;
  Operators operators_;
  std::uint16_t roles_ = 0;
  std::uint16_t lists_of_topics_ = 0;
  Log log_;
  std::vector<Own> own_;
  std::map<OwnLink, Turn> turns_;
  Graph graph_;
  Ways said_ways_;
  std::map<std::uint8_t, Robot> robots_;
  std::uint64_t arrivals_ = 0;
  std::set<std::string> said_;
};

}  // namespace poseidon::team
