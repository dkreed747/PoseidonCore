#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <format>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <regex>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include <zenoh.hxx>

#include "poseidon/registry.hpp"

namespace {
using Seconds = std::chrono::duration<double>;

double now() {
  timespec since_boot{};
  clock_gettime(CLOCK_BOOTTIME, &since_boot);
  return static_cast<double>(since_boot.tv_sec) + (static_cast<double>(since_boot.tv_nsec) * 1e-9);
}

constexpr double kShortestEvery = 0.05;
constexpr double kLongestEvery = 60;
using Stamp = std::pair<double, double>;

struct Settings {
  std::vector<std::string> listen;
  std::vector<std::string> connect;
  std::int64_t frame = 1400;
  double every = 0.5;
};
POSEIDON_STRUCT(Settings, "zenoh.Link", listen, connect, frame, every)

void check_endpoints(std::string_view setting, const std::vector<std::string>& endpoints) {
  static const std::regex shape{
      R"((tcp/[^\s"\\#]+|udp/[0-9a-fA-F.:\[\]]+):([0-9]{1,5})(#[^\s"\\]*)?)"};
  for (const std::string& endpoint : endpoints) {
    std::smatch parts;
    const bool shaped = std::regex_match(endpoint, parts, shape);
    const int port = shaped ? std::stoi(parts[2]) : 0;
    if (port < 1 || port > 65'535) {
      throw std::invalid_argument(std::format(
          "'{}' has '{}', which is not as tcp/<name or address>:<port> or udp/<address>:<port>",
          setting, endpoint));
    }
  }
}

std::string json(const std::vector<std::string>& endpoints) {
  std::string list;
  for (const std::string& endpoint : endpoints) {
    list += (list.empty() ? "\"" : ", \"") + endpoint + "\"";
  }
  return "[" + list + "]";
}

Settings checked(const poseidon::Settings& given) {
  poseidon::Record all;
  for (const auto& [name, value] : given) {
    all.push_back({.name = name, .value = value});
  }
  const auto fitted = poseidon::coerce(all, poseidon::type_of<Settings>());
  if (!fitted) {
    throw std::invalid_argument(fitted.error());
  }
  auto set = poseidon::from_value<Settings>(*fitted);
  if (set.listen.empty() && set.connect.empty()) {
    throw std::invalid_argument(
        "needs 'listen' or 'connect', a list of endpoints such as tcp/192.168.1.2:7448");
  }
  check_endpoints("listen", set.listen);
  check_endpoints("connect", set.connect);
  if (set.frame < 32 || set.frame > 65'536) {
    throw std::invalid_argument(std::format("'frame' is {}, not from 32 to 65536", set.frame));
  }
  if (std::isnan(set.every) || set.every < kShortestEvery || set.every > kLongestEvery) {
    throw std::invalid_argument(
        std::format("'every' is {}, not from {} to {}", set.every, kShortestEvery, kLongestEvery));
  }
  return set;
}

zenoh::Config configured(const Settings& set) {
  zenoh::Config config = zenoh::Config::create_default();
  config.insert_json5("mode", R"("peer")");
  config.insert_json5("scouting/multicast/enabled", "false");
  config.insert_json5("transport/shared_memory/enabled", "false");
  config.insert_json5("transport/link/rx/max_message_size", "131072");
  config.insert_json5("transport/unicast/open_timeout", "2000");
  config.insert_json5("listen/endpoints", json(set.listen));
  config.insert_json5("connect/endpoints", json(set.connect));
  return config;
}

class Senders {
 public:
  double held_back(const std::string& sender, const Stamp& stamp, double heard) {
    const auto& [sent, every] = stamp;
    std::erase_if(known_, [&](const auto& each) {
      const Known& other = each.second;
      return heard - other.heard > std::max(kForget, 4 * other.every);
    });
    const double apart = heard - sent;
    if (known_.size() == kMostRobots && !known_.contains(sender)) {
      known_.erase(
          std::ranges::min_element(known_, {}, [](const auto& each) { return each.second.heard; }));
    }
    Known& known = known_.try_emplace(sender, apart, every, heard).first->second;
    known.least_apart = std::min(apart, known.least_apart + ((heard - known.heard) * kClocksDrift));
    known.every = every;
    known.heard = heard;
    return apart - known.least_apart;
  }
  [[nodiscard]] double longest_turn() const {
    double longest = 0;
    for (const auto& [sender, known] : known_) {
      longest = std::max(longest, known.every);
    }
    return longest;
  }

 private:
  static constexpr double kClocksDrift = 2e-4;
  static constexpr double kForget = 60;
  static constexpr std::size_t kMostRobots = 254;
  struct Known {
    double least_apart;
    double every;
    double heard;
  };
  std::map<std::string, Known> known_;
};

class Ears {
 public:
  Ears(poseidon::Mesh& mesh, double every) : mesh_{&mesh}, every_{every}, turn_{every} {}

  void hear(const zenoh::Sample& sample) {
    const double heard = now();
    const auto stamp = sample.get_attachment();
    if (!stamp || stamp->get().size() != sizeof(Stamp)) {
      return;
    }
    const auto [sent, every] = zenoh::ext::deserialize<Stamp>(*stamp);
    const bool usable =
        std::abs(sent) < kLongestUp && every >= kShortestEvery && every <= kLongestEvery;
    if (!usable) {
      return;
    }
    const std::vector<std::uint8_t> bytes = sample.get_payload().as_vector();
    const std::scoped_lock lock{mutex_};
    if (mesh_ == nullptr) {
      return;
    }
    const std::string sender{sample.get_keyexpr().as_string_view()};
    air_ = kAir + senders_.held_back(sender, {sent, every}, heard);
    turn_ = std::max(every_, senders_.longest_turn());
    mesh_->hear(std::as_bytes(std::span{bytes}));
  }
  void close() {
    const std::scoped_lock lock{mutex_};
    mesh_ = nullptr;
  }
  [[nodiscard]] double air_s() const { return air_; }
  [[nodiscard]] double turn_s() const { return turn_; }

 private:
  static constexpr double kAir = 0.01;
  static constexpr double kLongestUp = 1e10;

  std::mutex mutex_;
  poseidon::Mesh* mesh_;
  double every_;
  Senders senders_;
  std::atomic<double> air_{kAir};
  std::atomic<double> turn_;
};

std::recursive_mutex& handover() {
  static std::recursive_mutex lock;
  return lock;
}
void hand_over() { const std::scoped_lock seen{handover()}; }

zenoh::Subscriber<void> hears(const zenoh::Session& session, std::shared_ptr<Ears> ears) {
  const std::scoped_lock making{handover()};
  return session.declare_subscriber(
      zenoh::KeyExpr{"team/link/*"},
      [ears = std::move(ears)](const zenoh::Sample& sample) {
        hand_over();
        ears->hear(sample);
        hand_over();
      },
      [] { hand_over(); }, {.allowed_origin = zenoh::Locality::Z_LOCALITY_REMOTE});
}

class ZenohLink final : public poseidon::Link {
 public:
  ZenohLink(poseidon::Mesh& mesh, Settings set)
      : mesh_{&mesh},
        set_{std::move(set)},
        ears_{std::make_shared<Ears>(mesh, set_.every)},
        works_{[this](const std::stop_token& stop) { work(stop); }} {}
  ZenohLink(const ZenohLink&) = delete;
  ZenohLink& operator=(const ZenohLink&) = delete;
  ZenohLink(ZenohLink&&) = delete;
  ZenohLink& operator=(ZenohLink&&) = delete;
  ~ZenohLink() override { ears_->close(); }

  [[nodiscard]] poseidon::Capacity capacity() const override {
    return {.frame = static_cast<std::size_t>(set_.frame),
            .turn_s = ears_->turn_s(),
            .air_s = ears_->air_s()};
  }

 private:
  static constexpr double kLongestPause = 30;

  static void wait(const std::stop_token& stop, double seconds) {
    std::mutex mutex;
    std::condition_variable_any ended;
    std::unique_lock lock{mutex};
    ended.wait_for(lock, stop, Seconds{seconds}, [] { return false; });
  }

  void work(const std::stop_token& stop) const {
    bool said = false;
    double pause = 1;
    while (!stop.stop_requested()) {
      try {
        speak(stop);
      } catch (const zenoh::ZException& error) {
        if (!std::exchange(said, true)) {
          std::cerr << std::format(
              "the zenoh link that listens on {} is not open, and tries again until it is. Is the "
              "port taken, or the address not one of this machine? {}\n",
              json(set_.listen), error.what());
        }
      }
      wait(stop, pause);
      pause = std::min(2 * pause, kLongestPause);
    }
  }

  void speak(const std::stop_token& stop) const {
    const zenoh::Session session = zenoh::Session::open(configured(set_));
    const zenoh::Subscriber<void> heard = hears(session, ears_);
    const auto air = session.declare_publisher(
        zenoh::KeyExpr{"team/link/" + session.get_zid().to_string()},
        {.congestion_control = zenoh::CongestionControl::Z_CONGESTION_CONTROL_DROP,
         .is_express = true,
         .allowed_destination = zenoh::Locality::Z_LOCALITY_REMOTE});
    while (!stop.stop_requested()) {
      zenoh::Publisher::PutOptions stamped;
      stamped.attachment = zenoh::ext::serialize(Stamp{now(), set_.every});
      if (auto next = frame(); !next.empty()) {
        air.put(std::move(next), std::move(stamped));
      }
      wait(stop, set_.every);
    }
  }

  [[nodiscard]] std::vector<std::uint8_t> frame() const {
    const std::vector<std::byte> bytes = mesh_->next_frame();
    std::vector<std::uint8_t> sent(bytes.size());
    std::ranges::transform(bytes, sent.begin(), std::to_integer<std::uint8_t>);
    return sent;
  }

  poseidon::Mesh* mesh_;
  Settings set_;
  std::shared_ptr<Ears> ears_;
  std::jthread works_;
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add(
      poseidon::LinkManifest{.name = "zenoh",
                             .description = "Robots on a network, over Zenoh.",
                             .make = [](poseidon::Mesh& mesh, const poseidon::Settings& settings) {
                               return std::make_unique<ZenohLink>(mesh, checked(settings));
                             }});
}
