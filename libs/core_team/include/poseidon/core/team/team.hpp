#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>

#include "poseidon/registry.hpp"

namespace poseidon {

// The links of a Core, and who is heard over each. It has no way to raise a fault or to touch the
// tick: a robot that is out of reach is a normal case.
class Team {
 public:
  using Log = std::function<void(const std::string&)>;  // called from any thread
  struct Neighbour {
    std::uint8_t count = 0;  // of its last frame
    double loss = 0;         // the share of its frames that do not arrive, 0 to 1
  };

  // Makes the links of the platform file's `links` map: a name for each, and under it `type` with
  // the link's own settings. `number` is this robot's, from 1 to 254. Throws
  // std::invalid_argument that names the link for an entry that cannot be made.
  Team(const Registry& registry, const Settings& links, std::uint8_t number, const Log& log);
  Team(const Team&) = delete;
  Team& operator=(const Team&) = delete;
  Team(Team&&) = delete;
  Team& operator=(Team&&) = delete;
  ~Team();  // ends every link

  // Every robot that a link has heard, by number. Throws std::out_of_range for no such link.
  [[nodiscard]] std::map<std::uint8_t, Neighbour> heard(std::string_view link) const;

 private:
  class Edge;
  std::map<std::string, std::unique_ptr<Edge>, std::less<>> edges_;  // by name
};

}  // namespace poseidon
