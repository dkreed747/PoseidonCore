#include "sim/link.hpp"

#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <iostream>
#include <memory>
#include <mutex>
#include <random>
#include <span>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace sim {
namespace {
using Clock = std::chrono::steady_clock;
using Seconds = std::chrono::duration<double>;

using Place = marine::GeoPosition2D;
struct Here {
  std::mutex mutex;
  Place place;
};
Here& here() {
  static Here one;
  return one;
}
Place place_now() {
  const std::scoped_lock lock{here().mutex};
  return here().place;
}

struct Settings {
  std::string medium;
  std::int64_t frame = 1400;
  double rate = 1e6;
  double delay = 0;
  double loss = 0;
  double range = 0;
  std::int64_t turns = 1;
  std::int64_t turn = 1;
  double every = 0.5;
};
POSEIDON_STRUCT(Settings, "sim.Link", medium, frame, rate, delay, loss, range, turns, turn, every)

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
  if (!std::filesystem::path{set.medium}.is_absolute()) {
    throw std::invalid_argument(
        "needs a 'medium', the whole path of a folder that the links that hear it share");
  }
  const auto hold = [](std::string_view name, double value, double least, double most) {
    if (std::isnan(value) || value < least || value > most) {
      throw std::invalid_argument(
          std::format("'{}' is {}, not from {} to {}", name, value, least, most));
    }
  };
  constexpr double kHour = 3600;
  hold("frame", static_cast<double>(set.frame), 32, 65'536);
  hold("rate", set.rate, 1, 1e12);
  hold("delay", set.delay, 0, kHour);
  hold("loss", set.loss, 0, 1);
  hold("range", set.range, 0, 1e9);
  hold("turns", static_cast<double>(set.turns), 1, 254);
  hold("turn", static_cast<double>(set.turn), 1, static_cast<double>(set.turns));
  hold("every", set.every, 0.001, kHour);
  return set;
}

constexpr std::string_view kEnding = ".link";

sockaddr_un address(const std::filesystem::path& file) {
  sockaddr_un named{};
  named.sun_family = AF_UNIX;
  const std::string path = file.string();
  const std::span room{named.sun_path};
  if (path.size() >= room.size()) {
    throw std::invalid_argument("has a 'medium' with too long a path: " + path);
  }
  std::ranges::copy(path, room.begin());
  return named;
}
const sockaddr* plain(const sockaddr_un& named) {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
  return reinterpret_cast<const sockaddr*>(&named);
}

class Radio final : public poseidon::Link {
 public:
  Radio(poseidon::Mesh& mesh, const Settings& set)
      : mesh_{&mesh},
        set_{set},
        air_{(static_cast<double>(set.frame) * 8 / set.rate) + set.delay},
        cycle_{std::max(set.every, static_cast<double>(set.turns) * air_)},
        socket_{socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0)} {
    try {
      open();
    } catch (...) {
      close(socket_);
      throw;
    }
    if (set_.range > 0 && std::isnan(place_now().latitude)) {
      std::cerr << std::format(
          "the link on {} has a 'range' but hears everybody: its vehicle's place comes only from a "
          "'sim' with a 'geo_origin'\n",
          set_.medium);
    }
    speaks_ = std::jthread{[this](const std::stop_token& stop) { speak(stop); }};
    hears_ = std::jthread{[this](const std::stop_token& stop) { listen(stop); }};
  }
  Radio(const Radio&) = delete;
  Radio& operator=(const Radio&) = delete;
  Radio(Radio&&) = delete;
  Radio& operator=(Radio&&) = delete;
  ~Radio() override {
    speaks_ = {};
    hears_ = {};
    close(socket_);
    std::error_code gone;
    std::filesystem::remove(file_, gone);
  }

  [[nodiscard]] poseidon::Capacity capacity() const override {
    return {.frame = static_cast<std::size_t>(set_.frame), .turn_s = cycle_, .air_s = air_};
  }

 private:
  void open() {
    std::filesystem::create_directories(set_.medium);
    std::random_device random;
    const std::filesystem::path making =
        std::filesystem::path{set_.medium} / std::format("{:08x}{:08x}", random(), random());
    file_ = making.string() + std::string{kEnding};
    static_cast<void>(address(file_));
    const sockaddr_un mine = address(making);
    constexpr timeval kWait{.tv_sec = 0, .tv_usec = 100'000};
    if (socket_ < 0 || bind(socket_, plain(mine), sizeof mine) != 0 ||
        setsockopt(socket_, SOL_SOCKET, SO_RCVTIMEO, &kWait, sizeof kWait) != 0) {
      throw std::system_error(errno, std::generic_category(), "cannot join " + set_.medium);
    }
    std::filesystem::rename(making, file_);
  }

  void speak(const std::stop_token& stop) {
    std::mutex mutex;
    std::condition_variable_any ended;
    std::unique_lock lock{mutex};
    const auto wait_until = [&](double time) {
      const Clock::time_point then{std::chrono::duration_cast<Clock::duration>(Seconds{time})};
      ended.wait_until(lock, stop, then, [] { return false; });
      return !stop.stop_requested();
    };
    const double offset =
        cycle_ * static_cast<double>(set_.turn - 1) / static_cast<double>(set_.turns);
    double turn = 0;
    while (true) {
      const double now = Seconds{Clock::now().time_since_epoch()}.count();
      const double due = (now - offset) / cycle_;
      const double late = 0.5 / static_cast<double>(set_.turns);
      turn = due < turn + 1 + late ? turn + 1 : std::ceil(due);
      const double begins = offset + (turn * cycle_);
      if (!wait_until(begins)) {
        return;
      }
      const std::vector<std::byte> frame = mesh_->next_frame();
      if (frame.empty()) {
        continue;
      }
      if (!wait_until(begins + air_)) {
        return;
      }
      send(frame);
    }
  }

  void send(const std::vector<std::byte>& frame) const {
    const Place from = place_now();
    std::vector<std::byte> sent(sizeof from + frame.size());
    std::memcpy(sent.data(), &from, sizeof from);
    std::ranges::copy(frame, sent.begin() + sizeof from);
    std::error_code failed;
    for (std::filesystem::directory_iterator each{set_.medium, failed};
         !failed && each != std::filesystem::directory_iterator{}; each.increment(failed)) {
      std::error_code gone;
      if (each->path() == file_ || each->path().extension() != kEnding ||
          each->path().native().size() != file_.native().size() ||
          each->symlink_status(gone).type() != std::filesystem::file_type::socket) {
        continue;
      }
      const sockaddr_un other = address(each->path());
      if (sendto(socket_, sent.data(), sent.size(), MSG_DONTWAIT, plain(other), sizeof other) < 0 &&
          errno == ECONNREFUSED) {
        std::filesystem::remove(each->path(), gone);
      }
    }
  }

  void listen(const std::stop_token& stop) {
    std::mt19937 random{std::random_device{}()};
    std::uniform_real_distribution<double> chance;
    std::vector<std::byte> bytes(sizeof(Place) + static_cast<std::size_t>(set_.frame));
    while (!stop.stop_requested()) {
      const ssize_t size = recv(socket_, bytes.data(), bytes.size(), MSG_TRUNC);
      if (std::cmp_less(size, sizeof(Place)) || std::cmp_greater(size, bytes.size()) ||
          chance(random) < set_.loss) {
        continue;
      }
      Place from;
      std::memcpy(&from, bytes.data(), sizeof from);
      if (in_range(from)) {
        mesh_->hear(std::span{bytes}.first(static_cast<std::size_t>(size)).subspan(sizeof from));
      }
    }
  }

  [[nodiscard]] bool in_range(const Place& from) const {
    const auto way = marine::to_local(place_now(), from);
    return set_.range == 0 || !(std::hypot(way.north, way.east) > set_.range);
  }

  poseidon::Mesh* mesh_;
  Settings set_;
  double air_;
  double cycle_;
  std::filesystem::path file_;
  int socket_;
  std::jthread speaks_;
  std::jthread hears_;
};
}  // namespace

void add_link(poseidon::Registry& registry) {
  registry.add(poseidon::LinkManifest{
      .name = "sim",
      .description = "A simulated radio or sound modem between the Cores of one machine.",
      .make = [](poseidon::Mesh& mesh, const poseidon::Settings& settings) {
        return std::make_unique<Radio>(mesh, checked(settings));
      }});
}

void vehicle_is_at(const marine::GeoPosition2D& place) {
  const std::scoped_lock lock{here().mutex};
  here().place = place;
}

}  // namespace sim
