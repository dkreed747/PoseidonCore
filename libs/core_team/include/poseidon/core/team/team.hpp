#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "poseidon/core/team/neighbour.hpp"
#include "poseidon/core/team/roster.hpp"
#include "poseidon/registry.hpp"

namespace poseidon {

class Team {
 public:
  using Log = std::function<void(const std::string&)>;
  using Clock = std::function<double()>;

  Team(const Registry& registry, const Settings& links, const team::Self& self, const Log& log,
       Clock clock = steady_seconds);
  Team(const Team&) = delete;
  Team& operator=(const Team&) = delete;
  Team(Team&&) = delete;
  Team& operator=(Team&&) = delete;
  ~Team();

  [[nodiscard]] std::map<std::uint8_t, team::Neighbour> heard(std::string_view link) const;

  void look_for_lost();
  void tell_role(const std::string& role);
  void tell_reads(const std::set<std::string>& keys);
  void tell_mission(team::MissionState state);
  void tell_holder(std::uint8_t number);
  void tell_silence(std::optional<double> until);
  void tell(std::string_view key, const Value& value);
  [[nodiscard]] std::vector<team::Peer> peers() const;
  [[nodiscard]] std::vector<team::Heard> last_of(const team::Wanted& wanted) const;

 private:
  static double steady_seconds();

  struct Shared;
  class Edge;
  std::unique_ptr<Shared> shared_;
  std::map<std::string, std::unique_ptr<Edge>, std::less<>> edges_;
};

}  // namespace poseidon
