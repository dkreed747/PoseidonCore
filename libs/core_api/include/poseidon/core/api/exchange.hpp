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

struct Order {
  Command command;
  std::string principal;
  std::uint64_t stops = 0;
  std::move_only_function<void(const Taken&)> finish;
  Taken taken;
  std::size_t bytes = 0;
};

struct World {
  std::uint64_t tick = 0;
  std::vector<Latest> in_order_of_declared_keys;
  std::shared_ptr<const Failure> last_failure = nullptr;
};

class Exchange {
 public:
  using Work = std::move_only_function<void()>;
  enum class Turn : std::uint8_t { First, Any, Command };
  struct Request {
    std::size_t operation = 0;
    std::size_t bytes = 0;
    Turn turn = Turn::Any;
    std::string principal;
    std::move_only_function<void(std::uint64_t stops)> answer;
    std::uint64_t stops = 0;
  };
  static constexpr std::size_t kMaxWaiting = 16;
  static constexpr std::size_t kMaxReplies = 64;
  static constexpr std::size_t kMaxBytes = 8UL * 1024 * 1024;

  [[nodiscard]] bool receive(Request request);
  void stop(Order order);

  [[nodiscard]] std::optional<Work> next(const std::stop_token& ended,
                                         std::chrono::milliseconds patience);
  void send(Order order);
  [[nodiscard]] std::chrono::steady_clock::time_point heard(const std::string& holder);
  [[nodiscard]] std::chrono::steady_clock::time_point alone_from() const;
  [[nodiscard]] std::shared_ptr<const msg::GetMissionStateReply> snapshot() const;
  [[nodiscard]] std::shared_ptr<const World> world() const;

  [[nodiscard]] std::optional<Order> take();
  void publish(std::vector<Order> taken, std::shared_ptr<const msg::GetMissionStateReply> snapshot,
               std::shared_ptr<const World> world);

  void close();

 private:
  void hear(const std::string& principal);
  void stood_still();

  mutable std::mutex mutex_;
  std::condition_variable_any ready_;
  std::deque<Request> waiting_;
  std::deque<Order> orders_;
  std::deque<Order> urgent_;
  std::deque<Order> done_;
  std::shared_ptr<const msg::GetMissionStateReply> snapshot_;
  std::shared_ptr<const World> world_;
  std::uint64_t stops_ = 0;
  std::chrono::steady_clock::time_point alone_from_;
  std::string holder_;
  std::chrono::steady_clock::time_point heard_;
  std::chrono::steady_clock::time_point ticked_;
  bool pending_ = false;
  bool finished_ = false;
  bool closed_ = false;
};

}  // namespace poseidon::api
