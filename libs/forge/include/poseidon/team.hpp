#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "poseidon/value.hpp"

namespace poseidon::team {

// The Core's own command key: while a tree gives it, this robot sends nothing to its team, over no
// link, and goes on hearing. Its value is when that ends at the latest, on the clock of
// TickContext::now(). Before, the robot says one last word on each link. So give the same value
// in every tick: each new one is a new last word, and a robot whose value moves with the clock
// never stops speaking. The node StaySilent gives it.
inline constexpr std::string_view kSilentUntil = "team.silent_until";

// What flies on a robot.
enum class MissionState : std::uint8_t {
  Idle,
  Running,     // a mission
  Recovering,  // the fallback tree, for a mission that failed or that a restart interrupted
};
POSEIDON_ENUM(MissionState, "team.MissionState", Idle, Running, Recovering)

// The best way to a robot, over one link or through other robots.
struct Path {
  double latency_s = 0;  // how long a value takes one way, about. Lost frames are counted in
  bool operator==(const Path&) const = default;
};
POSEIDON_STRUCT(Path, "team.Path", latency_s)

// Who holds control of a robot: the one operator who may start and edit its missions.
struct Holder {
  std::int64_t number = 0;  // in the authority file of that robot
  // Who has that number in this robot's own authority file. Empty: nobody has, or the two files are
  // known to differ. They are compared when the peer says who it is. So the name may be wrong
  // while its `id` is empty, and after it has started again until it says so anew.
  std::string name;
  bool operator==(const Holder&) const = default;
};
POSEIDON_STRUCT(Holder, "team.Holder", number, name)

// Another robot of the team. The Core's own key `team.peers` is a list of them, one for each robot
// that this one has known of since its Core started, by number. One that is no longer heard stays
// in the list, as it last was. The list is empty without links, and never without a value. It is
// written anew in every tick. A port reads it as any other key:
//   In<std::vector<team::Peer>> peers_{this, "peers", "", Ref{"team.peers"}};
struct Peer {
  std::int64_t number = 0;  // `number` in its platform file
  // The ID, the name and the role are as this robot last heard them directly, over a link whose
  // frames have room for them. Empty until then. They may be old when `direct` is false.
  std::optional<Id> id;
  std::string name;
  std::string role;     // of what it flew then. Empty: none, or not known
  double silent_s = 0;  // the age of the last word from it, directly or through others
  // This robot hears it itself, on one link at least. That is not in reach: while no word from
  // here gets to it, `path` is empty.
  bool direct = false;
  std::optional<Path> path;             // empty: out of reach
  std::optional<MissionState> mission;  // empty: it has not said
  // As it last said. One who has gone silent still holds control until another takes it. Empty:
  // nobody does, or it has not said, and then `mission` is empty too.
  std::optional<Holder> holder;
  // It is silent on purpose, as its last word said, and speaks again in this many seconds at most.
  // It goes on hearing. Until then what it says of itself, `direct` and `path` stay as they were at
  // that word, and no way leads through it. Empty: it has not said so, or its time is over.
  std::optional<double> speaks_in_s;
  bool operator==(const Peer&) const = default;
};
POSEIDON_STRUCT(Peer, "team.Peer", number, id, name, role, silent_s, direct, path, mission, holder,
                speaks_in_s)

}  // namespace poseidon::team
