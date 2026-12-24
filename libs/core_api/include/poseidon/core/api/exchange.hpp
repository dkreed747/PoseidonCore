#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

#include "poseidon/core/api/failure.hpp"
#include "poseidon/core/api/flight.hpp"
#include "poseidon/core/engine/blackboard.hpp"
#include "poseidon/triton/v1/triton.pb.h"

namespace poseidon::api {

// A command on its way to the tick and back.
struct Order {
  Command command;
  std::string principal;    // who gave it
  std::uint64_t stops = 0;  // that had arrived when the request did
  // Answers the client. Called on the API thread, once the tick that took the order has ended.
  // Empty: nobody waits for it.
  std::move_only_function<void(const Taken&)> finish;
  Taken taken;
  std::size_t bytes = 0;  // of a stop, held until it is answered
};

struct World {
  std::uint64_t tick = 0;
  std::vector<Latest> in_order_of_declared_keys;
  std::shared_ptr<const Failure> last_failure = nullptr;
};

// Where the three kinds of threads meet: Zenoh's bring requests, the API thread answers them, and
// the tick takes orders and leaves what it did. One mutex, held for a push or a pop and never
// while anything is parsed, compiled, sent or ticked.
class Exchange {
 public:
  using Work = std::move_only_function<void()>;
  // Which requests go first, and which wait.
  enum class Turn : std::uint8_t {
    First,   // ahead of all others
    Any,     // as they arrive. A read: it never waits for the tick, but for the first
    Command  // as they arrive, and not while an order waits for the tick
  };
  struct Request {
    std::size_t operation = 0;
    std::size_t bytes = 0;
    Turn turn = Turn::Any;
    std::string principal;  // who sent it
    // Called on the API thread, with the number of stops that had arrived when the request did.
    std::move_only_function<void(std::uint64_t stops)> answer;
    std::uint64_t stops = 0;  // `receive` fills it in
  };
  static constexpr std::size_t kMaxWaiting = 16;               // requests, per operation
  static constexpr std::size_t kMaxReplies = 64;               // to stops, waiting to be sent
  static constexpr std::size_t kMaxBytes = 8UL * 1024 * 1024;  // waiting, for one more command, or
                                                               // for the reply to one more stop

  // Zenoh's threads. False, and the request is dropped, if it finds no room.
  [[nodiscard]] bool receive(Request request);
  // A stop goes straight to the tick, ahead of every order, also while the API thread is busy.
  // A stop is never refused. While too many or too large ones wait for their reply, one more still
  // stops, untold.
  void stop(Order order);

  // The API thread. The next thing to do: finish an order, or answer a request. Nothing if none
  // comes for that long, or once `ended`. A request waits for the first snapshot: until the first
  // tick has ended nobody can say whether a restart interrupted a mission.
  [[nodiscard]] std::optional<Work> next(const std::stop_token& ended,
                                         std::chrono::milliseconds patience);
  void send(Order order);
  // When the holder of control last sent anything, also what still waits or found no room: a lease
  // must not lapse for the Core's own delay. Counted from the first call with this holder.
  [[nodiscard]] std::chrono::steady_clock::time_point heard(const std::string& holder);
  // The mission as the last tick left it, or null before the first `publish`.
  [[nodiscard]] std::shared_ptr<const msg::GetMissionStateReply> snapshot() const;
  [[nodiscard]] std::shared_ptr<const World> world() const;

  // The tick thread. The next order to apply, a stop before any other. A start that a stop has
  // overtaken never gets here: whoever stops the vehicle does not see it start again.
  [[nodiscard]] std::optional<Order> take();
  // The tick has ended: `taken` go back to be finished, after the snapshot is the new one. Null:
  // nothing has changed since the last one. The first tick has one.
  void publish(std::vector<Order> taken, std::shared_ptr<const msg::GetMissionStateReply> snapshot,
               std::shared_ptr<const World> world);

  // Drops all that waits, and takes no more of anything.
  void close();

 private:
  void hear(const std::string& principal);  // with mutex_ held
  // With mutex_ held. No tick for over a second: the Core itself stood still, as a paused container
  // does. What the holder sent meanwhile may not be read yet, so it counts as heard now. Asks the
  // tick, as any client can hold up the API thread: one that does not read its replies.
  void stood_still();

  mutable std::mutex mutex_;
  std::condition_variable_any ready_;  // for the API thread. All below is guarded by mutex_
  std::deque<Request> waiting_;
  std::deque<Order> orders_;
  std::deque<Order> urgent_;  // stops
  std::deque<Order> done_;
  std::shared_ptr<const msg::GetMissionStateReply> snapshot_;
  std::shared_ptr<const World> world_;
  std::uint64_t stops_ = 0;
  std::string holder_;
  std::chrono::steady_clock::time_point heard_;   // the last from holder_
  std::chrono::steady_clock::time_point ticked_;  // the end of the last tick
  bool pending_ = false;   // a command is with the tick, or its outcome waits in `done_`
  bool finished_ = false;  // the last work was to finish an order, so a request is next
  bool closed_ = false;
};

}  // namespace poseidon::api
