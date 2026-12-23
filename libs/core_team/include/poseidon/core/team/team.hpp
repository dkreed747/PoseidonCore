#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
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

  Team(const Registry& registry, const Settings& links, const team::Self& self, const Log& log);
  Team(const Team&) = delete;
  Team& operator=(const Team&) = delete;
  Team(Team&&) = delete;
  Team& operator=(Team&&) = delete;
  ~Team();

  [[nodiscard]] std::map<std::uint8_t, team::Neighbour> heard(std::string_view link) const;

  void tell_role(const std::string& role);
  void tell(std::string_view key, const Value& value);
  [[nodiscard]] std::vector<team::Heard> last_of(const team::Wanted& wanted) const;

 private:
  struct Shared;
  class Edge;
  std::unique_ptr<Shared> shared_;
  std::map<std::string, std::unique_ptr<Edge>, std::less<>> edges_;
};

}  // namespace poseidon
