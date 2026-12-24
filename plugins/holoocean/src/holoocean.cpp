#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <sstream>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "poseidon/registry.hpp"
#include "uuv/platform.hpp"

namespace {
#ifdef POSEIDON_SURFACE
constexpr bool kDives = false;
#else
constexpr bool kDives = true;
#endif

using marine::GeoPosition2D;
using marine::LocalPosition2D;
using poseidon::Value;
using Clock = std::chrono::steady_clock;

constexpr std::string_view kWireVersion{"v4"};
constexpr std::chrono::milliseconds kPoll{100};
constexpr std::chrono::seconds kLost{1};
constexpr double kMaxDepth = 100;

struct Setpoints {
  double yaw = std::numeric_limits<double>::quiet_NaN();
  double speed = 0;
  double depth = 0;
  bool payload = false;
};

struct Address {
  std::string host = "host.docker.internal";
  std::int64_t port = 7500;
  std::string vehicle = "auv1";
  LocalPosition2D local_origin;
  std::optional<GeoPosition2D> geo_origin;
};

template <class Position>
Position place_from(const std::string& name, const Value& value) {
  const auto place = poseidon::coerce(value, poseidon::type_of<Position>());
  if (!place) {
    throw std::invalid_argument("holoocean: '" + name + "' " + place.error());
  }
  return from_value<Position>(*place);
}

Address address_from(const poseidon::Settings& settings) {
  Address address;
  for (const auto& [name, value] : settings) {
    const auto* text = std::get_if<std::string>(&value);
    const auto* number = std::get_if<std::int64_t>(&value);
    if (name == "host" && text != nullptr && !text->empty()) {
      address.host = *text;
    } else if (name == "vehicle" && text != nullptr && !text->empty() &&
               text->find_first_of(" \t\r\n") == std::string::npos) {
      address.vehicle = *text;
    } else if (name == "port" && number != nullptr && *number > 0 && *number < 65536) {
      address.port = *number;
    } else if (name == "local_origin") {
      address.local_origin = place_from<LocalPosition2D>(name, value);
      if (!std::isfinite(std::hypot(address.local_origin.north, address.local_origin.east))) {
        throw std::invalid_argument("holoocean: 'local_origin' must be finite");
      }
    } else if (name == "geo_origin") {
      address.geo_origin = place_from<GeoPosition2D>(name, value);
      if (!marine::is_origin(*address.geo_origin)) {
        throw std::invalid_argument("holoocean: 'geo_origin' must be on the Earth, off the poles");
      }
    } else if (name == "host" || name == "vehicle") {
      throw std::invalid_argument("holoocean: '" + name + "' must be text, a vehicle one word");
    } else if (name == "port") {
      throw std::invalid_argument("holoocean: 'port' must be a whole number from 1 to 65535");
    } else {
      throw std::invalid_argument("holoocean: unknown setting '" + name + "'");
    }
  }
  return address;
}

class Socket {
 public:
  explicit Socket(const Address& address) {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* found = nullptr;
    if (getaddrinfo(address.host.c_str(), std::to_string(address.port).c_str(), &hints, &found) !=
        0) {
      throw std::runtime_error("holoocean: cannot resolve host '" + address.host + "'");
    }
    const std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> owned{found, &freeaddrinfo};
    fd_ = socket(found->ai_family, found->ai_socktype | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd_ < 0 || connect(fd_, found->ai_addr, found->ai_addrlen) != 0) {
      close(fd_);
      throw std::runtime_error("holoocean: cannot open a socket to '" + address.host + "'");
    }
  }
  ~Socket() { close(fd_); }
  Socket(const Socket&) = delete;
  Socket& operator=(const Socket&) = delete;
  Socket(Socket&&) = delete;
  Socket& operator=(Socket&&) = delete;

  void send(std::string_view text) const { ::send(fd_, text.data(), text.size(), MSG_NOSIGNAL); }

  [[nodiscard]] std::string receive() const {
    pollfd ready{.fd = fd_, .events = POLLIN, .revents = 0};
    std::array<char, 512> bytes{};
    const ssize_t size =
        poll(&ready, 1, kPoll.count()) > 0 ? recv(fd_, bytes.data(), bytes.size(), 0) : 0;
    return size > 0 ? std::string{bytes.data(), static_cast<std::size_t>(size)} : std::string{};
  }

 private:
  int fd_ = -1;
};

class Hearing {
 public:
  Hearing(std::string what, std::string advice)
      : what_{std::move(what)}, advice_{std::move(advice)} {}

  void heard(bool something) {
    if (something) {
      last_ = Clock::now();
      if (std::exchange(lost_, false)) {
        std::cerr << std::format("holoocean: {} is back\n", what_);
      }
    } else if (!lost_ && Clock::now() - last_ > kLost) {
      lost_ = true;
      std::cerr << std::format("holoocean: {}\n", advice_);
    }
  }

 private:
  std::string what_;
  std::string advice_;
  Clock::time_point last_ = Clock::now();
  bool lost_ = false;
};

class HoloOcean final : public poseidon::Io {
 public:
  HoloOcean(poseidon::Ingest& ingest, const Address& address)
      : ingest_{&ingest},
        vehicle_{address.vehicle},
        local_origin_{address.local_origin},
        geo_origin_{address.geo_origin},
        bridge_{std::format("{}:{}", address.host, address.port)},
        socket_{address} {
    std::cerr << std::format("holoocean: flying {} through the bridge at {}\n", vehicle_, bridge_);
    listener_ = std::jthread{[this](const std::stop_token& stop) { listen(stop); }};
  }

  void send(const poseidon::Commands& commands) override {
    Setpoints wanted;
    const auto take = [&commands](std::string_view key, double& setpoint) {
      const double value = commands.value_or(key, setpoint);
      setpoint = std::isfinite(value) ? value : setpoint;
    };
    take("autopilot.yaw", wanted.yaw);
    take("autopilot.speed", wanted.speed);
    if constexpr (kDives) {
      take("autopilot.depth", wanted.depth);
      wanted.depth = std::min(wanted.depth, kMaxDepth);
    }
    wanted.payload = commands.value_or("payload.enable", wanted.payload);
    command(wanted);
  }

 private:
  void command(const Setpoints& wanted) const {
    socket_.send(std::format("{} {} {} {} {} {:d}", kWireVersion, vehicle_, wanted.yaw,
                             wanted.speed, kDives ? std::format("{}", wanted.depth) : "-",
                             wanted.payload));
  }

  void listen(const std::stop_token& stop) {
    Hearing hearing{
        vehicle_,
        std::format(
            "no telemetry of {0} from {1}. Is the bridge running there and of this adapter's "
            "version, is {0} in its world file, does another Core fly it, do the plugins fit it? "
            "The bridge says which.",
            vehicle_, bridge_)};
    while (!stop.stop_requested()) {
      hearing.heard(publish(socket_.receive()));
    }
  }

  bool publish(const std::string& datagram) {
    std::istringstream text{datagram};
    std::string wire;
    LocalPosition2D position;
    double depth = 0;
    double yaw = 0;
    double speed = 0;
    double battery = 0;
    bool engaged = false;
    bool payload = false;
    bool connected = false;
    marine::PlatformSpec spec{
        .type = kDives ? marine::VehicleType::Underwater : marine::VehicleType::Surface,
        .max_depth = kDives ? std::optional{kMaxDepth} : std::nullopt};
    marine::Velocity2D current;
    bool sighted = false;
    LocalPosition2D contact;
    double course = 0;
    double contact_speed = 0;
    text >> wire >> position.north >> position.east >> depth >> yaw >> speed >> engaged >>
        battery >> payload >> connected >> spec.min_speed >> spec.max_speed >> spec.yaw_rate >>
        current.north >> current.east >> sighted >> contact.north >> contact.east >> course >>
        contact_speed;
    if (!text || wire != kWireVersion) {
      return false;
    }
    ingest_->push("nav.position", LocalPosition2D{.north = position.north - local_origin_.north,
                                                  .east = position.east - local_origin_.east});
    if (geo_origin_) {
      ingest_->push("nav.geo_position", marine::to_geo(*geo_origin_, position));
    }
    if constexpr (kDives) {
      ingest_->push("nav.depth", depth);
    }
    ingest_->push("nav.yaw", yaw);
    ingest_->push("nav.speed", speed);
    ingest_->push("autopilot.engaged", engaged);
    ingest_->push("engineering.battery", battery);
    ingest_->push("payload.active", payload);
    ingest_->push("comms.connected", connected);
    ingest_->push("platform.spec", spec);
    ingest_->push("nav.current", current);
    if (sighted && geo_origin_) {
      ingest_->push("detector.contact",
                    marine::Contact{.id = 1,
                                    .position = marine::to_geo(*geo_origin_, contact),
                                    .course = course,
                                    .speed = contact_speed});
    } else if (sighted && !std::exchange(told_of_no_origin_, true)) {
      std::cerr << std::format(
          "holoocean: {} sees a target, but cannot report it without the setting 'geo_origin'\n",
          vehicle_);
    }
    return true;
  }

  poseidon::Ingest* ingest_;
  std::string vehicle_;
  LocalPosition2D local_origin_;
  std::optional<GeoPosition2D> geo_origin_;
  std::string bridge_;
  bool told_of_no_origin_ = false;
  Socket socket_;
  std::jthread listener_;
};

std::string to_hex(std::span<const std::byte> frame) {
  std::string text;
  for (const std::byte each : frame) {
    text += std::format("{:02x}", std::to_integer<unsigned>(each));
  }
  return text;
}

std::vector<std::byte> from_hex(std::string_view text) {
  std::vector<std::byte> frame;
  for (; text.size() >= 2; text.remove_prefix(2)) {
    const std::string_view digits = text.substr(0, 2);
    std::uint8_t each = 0;
    if (std::from_chars(digits.begin(), digits.end(), each, 16).ptr != digits.end()) {
      return {};
    }
    frame.push_back(std::byte{each});
  }
  return text.empty() ? frame : std::vector<std::byte>{};
}

class SoundLink final : public poseidon::Link {
 public:
  SoundLink(poseidon::Mesh& mesh, Address address)
      : mesh_{&mesh},
        address_{std::move(address)},
        works_{[this](const std::stop_token& stop) { work(stop); }} {}

  [[nodiscard]] poseidon::Capacity capacity() const override {
    const std::scoped_lock lock{mutex_};
    return capacity_;
  }

 private:
  void work(const std::stop_token& stop) {
    const std::string who = std::format("the modem of {}", address_.vehicle);
    Hearing hearing{
        who, std::format("{} does not answer from {}:{}. Is the bridge running there and of this "
                         "adapter's version, does its world file have a 'modem' and this vehicle, "
                         "does another Core use it? The bridge says which.",
                         who, address_.host, address_.port)};
    while (!stop.stop_requested()) {
      try {
        const Socket bridge{address_};
        converse(bridge, hearing, stop);
      } catch (const std::runtime_error&) {
        hearing.heard(false);
        std::this_thread::sleep_for(kPoll);
      }
    }
  }

  void converse(const Socket& bridge, Hearing& hearing, const std::stop_token& stop) {
    const std::string greeting = std::format("{} {} modem", kWireVersion, address_.vehicle);
    auto next_greeting = Clock::now();
    while (!stop.stop_requested()) {
      if (Clock::now() >= next_greeting) {
        next_greeting = Clock::now() + kGreeting;
        bridge.send(greeting);
      }
      std::istringstream text{bridge.receive()};
      std::string wire;
      std::string word;
      text >> wire >> word;
      hearing.heard(wire == kWireVersion && obey(word, text, bridge, greeting));
    }
  }

  bool obey(std::string_view word, std::istringstream& text, const Socket& bridge,
            std::string_view greeting) {
    if (word == "modem") {
      std::size_t frame = 0;
      double turn_s = 0;
      if (text >> frame >> turn_s && frame >= kLeastFrame && frame <= kMostFrame && turn_s > 0) {
        const std::scoped_lock lock{mutex_};
        capacity_.frame = frame;
        capacity_.turn_s = turn_s;
        return true;
      }
    } else if (word == "turn") {
      std::uint64_t turn = 0;
      if (text >> turn) {
        const std::vector<std::byte> frame = mesh_->next_frame();
        if (!frame.empty()) {
          bridge.send(std::format("{} {} {}", greeting, turn, to_hex(frame)));
        }
        return true;
      }
    } else if (word == "heard") {
      double air_s = 0;
      std::string hex;
      if (text >> air_s >> hex && air_s >= 0) {
        {
          const std::scoped_lock lock{mutex_};
          capacity_.air_s = air_s;
        }
        if (const std::vector<std::byte> frame = from_hex(hex); !frame.empty()) {
          mesh_->hear(frame);
        }
        return true;
      }
    }
    return false;
  }

  static constexpr std::chrono::milliseconds kGreeting{400};
  static constexpr std::size_t kLeastFrame = 32;
  static constexpr std::size_t kMostFrame = 200;

  poseidon::Mesh* mesh_;
  Address address_;
  mutable std::mutex mutex_;
  poseidon::Capacity capacity_{.frame = kLeastFrame, .turn_s = 10, .air_s = 3};
  std::jthread works_;
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  const marine::Keys keys = (kDives ? uuv::platform() : marine::platform()) + marine::detector();
  registry.add(poseidon::IoManifest{
      .name = "holoocean",
      .description = "A vehicle in the HoloOcean simulator, through its bridge.",
      .telemetry = keys.telemetry,
      .commands = keys.commands,
      .make = [](poseidon::Ingest& ingest, const poseidon::Settings& settings) {
        return std::make_unique<HoloOcean>(ingest, address_from(settings));
      }});
  registry.add(poseidon::LinkManifest{
      .name = "holoocean",
      .description = "A sound modem in the HoloOcean simulator, through its bridge.",
      .make = [](poseidon::Mesh& mesh, const poseidon::Settings& settings) {
        if (settings.contains("geo_origin")) {
          throw std::invalid_argument("holoocean: a link has no 'geo_origin'");
        }
        if (!settings.contains("vehicle")) {
          throw std::invalid_argument(
              "holoocean: a link needs 'vehicle', the one this Core drives");
        }
        return std::make_unique<SoundLink>(mesh, address_from(settings));
      }});
}
