#include "poseidon/core/api/exchange.hpp"

#include <algorithm>
#include <numeric>
#include <utility>
#include <variant>

namespace poseidon::api {

void Exchange::hear(const std::string& principal) {
  if (principal == holder_) {
    heard_ = std::chrono::steady_clock::now();
  }
}

void Exchange::stood_still() {
  constexpr std::chrono::seconds kStill{1};
  const auto now = std::chrono::steady_clock::now();
  if (snapshot_ && now - ticked_ > kStill) {
    heard_ = now;
  }
}

std::chrono::steady_clock::time_point Exchange::heard(const std::string& holder) {
  const std::scoped_lock lock{mutex_};
  if (holder != holder_) {
    holder_ = holder;
    heard_ = {};
  }
  stood_still();
  return heard_;
}

bool Exchange::receive(Request request) {
  {
    const std::scoped_lock lock{mutex_};
    hear(request.principal);
    const std::size_t bytes =
        std::transform_reduce(waiting_.begin(), waiting_.end(), request.bytes, std::plus{},
                              [](const Request& waits) { return waits.bytes; });
    const auto same = std::ranges::count(waiting_, request.operation, &Request::operation);
    if (closed_ || (request.turn == Turn::Command && bytes > kMaxBytes) ||
        std::cmp_greater_equal(same, kMaxWaiting)) {
      return false;
    }
    request.stops = stops_;
    waiting_.push_back(std::move(request));
  }
  ready_.notify_one();
  return true;
}

void Exchange::stop(Order order) {
  // Goes after the lock: to drop a query can take as long as a reply on a link that is stuck.
  std::move_only_function<void(const Taken&)> untold;
  const std::scoped_lock lock{mutex_};
  if (closed_) {
    return;
  }
  std::size_t bytes = order.bytes;
  for (const std::deque<Order>* waits : {&urgent_, &done_}) {
    bytes = std::transform_reduce(waits->begin(), waits->end(), bytes, std::plus{},
                                  [](const Order& other) { return other.bytes; });
  }
  if (urgent_.size() + done_.size() >= kMaxReplies || bytes > kMaxBytes) {
    untold.swap(order.finish);
  }
  ++stops_;
  urgent_.push_back(std::move(order));
  hear(urgent_.back().principal);
}

std::optional<Exchange::Work> Exchange::next(const std::stop_token& ended,
                                             std::chrono::milliseconds patience) {
  std::unique_lock lock{mutex_};
  auto chosen = waiting_.end();
  ready_.wait_for(lock, ended, patience, [this, &chosen] {
    chosen = waiting_.end();  // again: a request that came moves it
    if (!snapshot_) {
      return false;
    }
    chosen = std::ranges::find(waiting_, Turn::First, &Request::turn);
    if (chosen == waiting_.end()) {
      chosen = std::ranges::find_if(
          waiting_, [this](const Request& waits) { return waits.turn == Turn::Any || !pending_; });
    }
    return !done_.empty() || chosen != waiting_.end();
  });
  if (ended.stop_requested()) {
    return std::nullopt;
  }
  // In turns, so that a flood of stops does not keep the requests waiting.
  finished_ = !done_.empty() && (!finished_ || chosen == waiting_.end());
  if (finished_) {
    Order order = std::move(done_.front());
    done_.pop_front();
    pending_ = pending_ && std::holds_alternative<Stop>(order.command);
    return [order = std::move(order)]() mutable { order.finish(order.taken); };
  }
  if (chosen == waiting_.end()) {
    return std::nullopt;
  }
  Request request = std::move(*chosen);
  waiting_.erase(chosen);
  return [request = std::move(request)]() mutable { request.answer(request.stops); };
}

void Exchange::send(Order order) {
  const std::scoped_lock lock{mutex_};
  if (closed_) {
    return;
  }
  pending_ = pending_ || order.finish;
  orders_.push_back(std::move(order));
}

std::shared_ptr<const msg::GetMissionStateReply> Exchange::snapshot() const {
  const std::scoped_lock lock{mutex_};
  return snapshot_;
}

std::shared_ptr<const World> Exchange::world() const {
  const std::scoped_lock lock{mutex_};
  return world_;
}

std::optional<Order> Exchange::take() {
  const std::scoped_lock lock{mutex_};
  while (!urgent_.empty() || !orders_.empty()) {
    std::deque<Order>& from = urgent_.empty() ? orders_ : urgent_;
    Order order = std::move(from.front());
    from.pop_front();
    if (!std::holds_alternative<Start>(order.command) || order.stops == stops_) {
      return order;
    }
    if (order.finish) {
      order.taken = {.code = msg::RESULT_CODE_STOPPED,
                     .why = "a stop came after this start, so nothing was started"};
      done_.push_back(std::move(order));
      ready_.notify_one();
    }
  }
  return std::nullopt;
}

void Exchange::publish(std::vector<Order> taken,
                       std::shared_ptr<const msg::GetMissionStateReply> snapshot,
                       std::shared_ptr<const World> world) {
  {
    const std::scoped_lock lock{mutex_};
    if (closed_) {
      return;
    }
    stood_still();
    ticked_ = std::chrono::steady_clock::now();
    if (snapshot) {
      snapshot_.swap(snapshot);  // the old one is freed after the lock
    }
    world_.swap(world);
    for (Order& order : taken) {
      if (order.finish) {
        done_.push_back(std::move(order));
      }
    }
  }
  ready_.notify_one();
}

void Exchange::close() {
  // All of it goes after the lock, as what a stop leaves behind does.
  std::deque<Request> requests;
  std::deque<Order> urgent;
  std::deque<Order> orders;
  std::deque<Order> done;
  const std::scoped_lock lock{mutex_};
  closed_ = true;
  waiting_.swap(requests);
  urgent_.swap(urgent);
  orders_.swap(orders);
  done_.swap(done);
}

}  // namespace poseidon::api
