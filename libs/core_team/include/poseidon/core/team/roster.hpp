#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "poseidon/core/team/frame.hpp"
#include "poseidon/registry.hpp"

namespace poseidon::team {

struct Self {
  std::uint8_t number = 0;
  Id id;
  std::string name;
};

struct Turn {
  std::size_t next = 0;
};

struct Wanted {
  std::string role;
  std::string key;
};

struct Heard {
  Id source;
  std::uint64_t arrival = 0;
  std::shared_ptr<const Stored> value;
  double age = 0;
};

class Roster {
 public:
  using Log = std::function<void(const std::string&)>;

  Roster(const Registry& registry, Self self, Log log);

  void set_role(const std::string& role);
  void tell(std::string_view key, const Value& value, double now);
  std::vector<Item> next_items(double now, Turn& turn, std::size_t room);

  void hear(const Frame& frame, double sent);
  [[nodiscard]] std::vector<Heard> last_of(const Wanted& wanted, double now);

 private:
  struct Own {
    Key key;
    Topic topic;
    std::uint16_t sequence = 0;
    double written = 0;
    std::optional<Bytes> content;
  };
  struct Stamp {
    std::uint16_t sequence = 0;
    double written = 0;
  };
  struct Last {
    std::uint64_t arrival = 0;
    double written = 0;
    std::shared_ptr<const Stored> value;
  };
  struct Robot {
    std::optional<Who> who;
    std::vector<Id> ids_before;
    bool number_is_shared = false;
    bool has_told_topics = false;
    std::map<std::uint8_t, Stamp> stamps;
    std::map<std::uint8_t, std::size_t> topics;
    std::map<std::size_t, Last> values;
  };

  void take(const ValueId& whose, const Item& item, double sent);
  static bool is_newer(Robot& robot, const ValueId& whose, double written, double sent);
  bool is_another(std::uint8_t number, Robot& robot, const Who& who);
  void match(std::uint8_t number, Robot& robot, const std::vector<Topic>& topics);
  void say_who_is_there_instead_of(const std::string& role);
  void say_once(const std::string& what);

  std::uint8_t number_;
  Who who_;
  std::uint16_t roles_ = 0;
  Log log_;
  std::vector<Own> own_;
  std::map<std::uint8_t, Robot> robots_;
  std::uint64_t arrivals_ = 0;
  std::set<std::string> said_;
};

}  // namespace poseidon::team
