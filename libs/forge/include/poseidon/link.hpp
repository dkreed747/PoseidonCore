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
  // empty, and never more than the link's capacity says. Not for the link's constructor: the Core
  // does not know its capacity yet.
  virtual std::vector<std::byte> next_frame() = 0;
  // A frame came in, as another robot's Core gave it. Whole frames only: drop a damaged one.
  virtual void hear(std::span<const std::byte> frame) = 0;
};

// A way to other robots: a radio, a sound modem. It moves frames of bytes, and knows no topic, type
// or route. A robot may have several, also of one kind. It is made with its Mesh and works from
// threads of its own, which its destructor ends. It decides when to speak, so taking turns stays
// with the modem. Every frame is for all who can hear it: a radio that talks to one robot at a time
// sends each frame to each. Hearing nobody is normal, and no reason to throw.
class Link {
 public:
  virtual ~Link() = default;
  // May change while the link runs. Called from any thread.
  [[nodiscard]] virtual Capacity capacity() const = 0;
};

}  // namespace poseidon
