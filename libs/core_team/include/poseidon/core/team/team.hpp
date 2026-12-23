#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "poseidon/core/team/roster.hpp"
#include "poseidon/registry.hpp"

namespace poseidon {

// The links of a Core, who is heard over each, and the values that cross them. It has no way to
// raise a fault or to touch the tick: a robot that is out of reach is a normal case.
class Team {
 public:
  using Log = std::function<void(const std::string&)>;  // called from any thread
  struct Neighbour {
    std::uint8_t count = 0;  // of its last frame
    double loss = 0;         // the share of its frames that do not arrive, 0 to 1
  };

  // Makes the links of the platform file's `links` map: a name for each, and under it `type` with
  // the link's own settings. Throws
  // std::invalid_argument that names the link for an entry that cannot be made.
  Team(const Registry& registry, const Settings& links, const team::Self& self, const Log& log);
  Team(const Team&) = delete;
  Team& operator=(const Team&) = delete;
  Team(Team&&) = delete;
  Team& operator=(Team&&) = delete;
  ~Team();  // ends every link

  // Every robot that a link has heard, by number. Throws std::out_of_range for no such link.
  [[nodiscard]] std::map<std::uint8_t, Neighbour> heard(std::string_view link) const;

  void tell_role(const std::string& role);
  void tell(std::string_view key, const Value& value);
  [[nodiscard]] std::vector<team::Heard> last_of(const team::Wanted& wanted) const;

 private:
  struct Shared;
  class Edge;
  std::unique_ptr<Shared> shared_;
  std::map<std::string, std::unique_ptr<Edge>, std::less<>> edges_;  // by name
};

}  // namespace poseidon
