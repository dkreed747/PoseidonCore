#pragma once

#include <cstddef>
#include <span>
#include <vector>

namespace poseidon {

// What a link can carry now. The Core plans with it, so state what the link really does.
struct Capacity {
  std::size_t frame;  // the largest frame, bytes. From 32 to 65536
  double turn_s;  // the longest time between two of its frames. Without turns: how often it asks
  double air_s;   // from the start of sending to the last byte heard
};

// The Core's side of a link. Both calls are for any thread of the link, and never wait for a tick.
// They work from the moment the link is made until its destructor returns.
class Mesh {
 public:
  virtual ~Mesh() = default;
  // My turn: what do I send? The newest there is, so ask when you can speak, not before. Never
  // more than the link's capacity says. Until the link is made the Core does not know that, and
  // gives a frame that fits any link. No bytes means that the robot is silent: send nothing at all,
  // go on hearing, and ask again at your next turn.
  virtual std::vector<std::byte> next_frame() = 0;
  // A frame came in, as another robot's Core gave it, with nothing added. Whole frames only: drop a
  // damaged one. They may come late, or twice.
  virtual void hear(std::span<const std::byte> frame) = 0;
};

// A way to other robots: a radio, a sound modem. It moves frames of bytes, and knows no topic, type
// or route. A robot may have several, also of one kind. It is made with its Mesh and works from
// threads of its own, which its destructor ends. It decides when to speak, so taking turns stays
// with the modem. Every frame is for all who can hear it: a radio that talks to one robot at a time
// sends each frame to each.
//
// Hearing nobody is normal, and so is a modem that is absent or fails: open it from your own
// thread, and try again. The constructor throws for a setting only, and does not wait for the
// modem: until it returns the Core flies nothing. An exception that leaves a thread of the link
// ends the Core.
class Link {
 public:
  virtual ~Link() = default;
  // May change while the link runs. Called from any thread.
  [[nodiscard]] virtual Capacity capacity() const = 0;
};

}  // namespace poseidon
