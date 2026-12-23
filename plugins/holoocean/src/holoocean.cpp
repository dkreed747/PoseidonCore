#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include "poseidon/registry.hpp"
#include "uuv/platform.hpp"

// The UUV platform over UDP, to one vehicle of the HoloOcean bridge. The two datagrams are in
// plugins/holoocean/README.md. Each is the whole state, so the next one replaces a lost one.
namespace {
using marine::GeoPosition2D;
using poseidon::Value;
using Clock = std::chrono::steady_clock;

// The first word of every datagram, both ways: its version. Another one's numbers may mean
// something else, so neither half takes them. A change to a field makes it the next, here and in
// bridge.py.
constexpr std::string_view kWire{"v2"};
constexpr std::chrono::milliseconds kPoll{100};  // one wait for a datagram
constexpr std::chrono::milliseconds kRetry{50};  // before a greeting that was refused goes again
constexpr std::chrono::seconds kGreeting{2};     // the longest wait for the platform at the start
constexpr std::chrono::seconds kLost{1};         // without telemetry before the adapter says so
// What the bridge's HoveringAUV can do. It turns on the spot, at up to 0.42 radians/s. HoloOcean
// lets it go as deep as the water is, so the depth is a choice, the simulator's.
constexpr double kMaxDepth = 100;
constexpr marine::PlatformSpec kSpec{.type = marine::VehicleType::Underwater,
                                     .min_speed = 0,
                                     .max_speed = 2,
                                     .yaw_rate = 0.35,
                                     .max_depth = kMaxDepth};

// What the bridge is told to do. As made it is what is safe while nobody commands: stop, surface,
// payload off, and hold the yaw, which is what the bridge does with one that is no number.
struct Setpoints {
  double yaw = std::numeric_limits<double>::quiet_NaN();
  double speed = 0;
  double depth = 0;
  bool payload = false;
};

struct Address {
  std::string host = "host.docker.internal";  // the machine outside the Core's container
  std::int64_t port = 7500;
  std::string vehicle = "auv1";  // the vehicle of the bridge's world that this Core drives
  std::optional<GeoPosition2D> geo_origin;  // where on the Earth the local frame's zero is
};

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
    } else if (name == "geo_origin") {
      const auto place = poseidon::coerce(value, poseidon::type_of<GeoPosition2D>());
      if (!place) {
        throw std::invalid_argument("holoocean: 'geo_origin' " + place.error());
      }
      address.geo_origin = from_value<GeoPosition2D>(*place);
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

// A UDP socket that exchanges datagrams with one address only.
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

  // A datagram that cannot go, as when the bridge is not up, is dropped like any other lost one.
  void send(std::string_view text) const { ::send(fd_, text.data(), text.size(), MSG_NOSIGNAL); }

  // The next datagram, or nothing after a short wait without one.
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

class HoloOcean final : public poseidon::Io {
 public:
  HoloOcean(poseidon::Ingest& ingest, const Address& address)
      : ingest_{&ingest},
        vehicle_{address.vehicle},
        geo_origin_{address.geo_origin},
        bridge_{std::format("{}:{}", address.host, address.port)},
        socket_{address} {
    std::cerr << std::format("holoocean: flying {} through the bridge at {}\n", vehicle_, bridge_);
    ingest_->push("platform.spec", kSpec);
    // The first tick must find the platform's keys: after a restart the fallback tree flies at
    // once. The bridge answers whoever commands, so this is what is safe. The wait is longer than
    // the bridge takes to let go of the Core that flew this vehicle before.
    const auto end = Clock::now() + kGreeting;
    command({});
    while (!publish(socket_.receive()) && Clock::now() < end) {
      std::this_thread::sleep_for(kRetry);
      command({});
    }
    listener_ = std::jthread{[this](const std::stop_token& stop) { listen(stop); }};
  }

  // Sent every tick, also with nothing commanded: to the bridge it is the sign that the Core is
  // alive.
  void send(const poseidon::Commands& commands) override {
    Setpoints wanted;
    // A setpoint that is not a number counts as not commanded.
    const auto take = [&commands](std::string_view key, double& setpoint) {
      const double value = commands.value_or(key, setpoint);
      setpoint = std::isfinite(value) ? value : setpoint;
    };
    take("autopilot.yaw", wanted.yaw);
    take("autopilot.speed", wanted.speed);
    take("autopilot.depth", wanted.depth);
    wanted.depth = std::min(wanted.depth, kMaxDepth);
    wanted.payload = commands.value_or("payload.enable", wanted.payload);
    command(wanted);
  }

 private:
  void command(const Setpoints& wanted) const {
    socket_.send(std::format("{} {} {} {} {} {:d}", kWire, vehicle_, wanted.yaw, wanted.speed,
                             wanted.depth, wanted.payload));
  }

  // Passes the telemetry on, and says when it stops and when it is back.
  void listen(const std::stop_token& stop) {
    auto heard = Clock::now();
    bool lost = false;
    while (!stop.stop_requested()) {
      if (publish(socket_.receive())) {
        heard = Clock::now();
        if (std::exchange(lost, false)) {
          std::cerr << std::format("holoocean: {} is back\n", vehicle_);
        }
      } else if (!lost && Clock::now() - heard > kLost) {
        lost = true;
        std::cerr << std::format(
            "holoocean: no telemetry of {0} from {1}. Is the bridge running there and of this "
            "adapter's version, is {0} in its world file, does another Core fly it?\n",
            vehicle_, bridge_);
      }
    }
  }

  // Pushes the vehicle's state. False, and nothing is pushed, if the datagram is not a whole one.
  bool publish(const std::string& datagram) {
    std::istringstream text{datagram};
    std::string wire;
    marine::LocalPosition2D position;
    double depth = 0;
    double yaw = 0;
    double speed = 0;
    double battery = 0;
    bool engaged = false;
    bool payload = false;
    bool connected = false;
    text >> wire >> position.north >> position.east >> depth >> yaw >> speed >> engaged >>
        battery >> payload >> connected;
    if (!text || wire != kWire) {
      return false;
    }
    ingest_->push("nav.position", position);
    if (geo_origin_) {
      ingest_->push("nav.geo_position", marine::to_geo(*geo_origin_, position));
    }
    ingest_->push("nav.depth", depth);
    ingest_->push("nav.yaw", yaw);
    ingest_->push("nav.speed", speed);
    ingest_->push("autopilot.engaged", engaged);
    ingest_->push("engineering.battery", battery);
    ingest_->push("payload.active", payload);
    ingest_->push("comms.connected", connected);
    return true;
  }

  poseidon::Ingest* ingest_;
  std::string vehicle_;
  std::optional<GeoPosition2D> geo_origin_;
  std::string bridge_;  // host:port
  Socket socket_;
  std::jthread listener_;  // last, so it stops before what it uses
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add(poseidon::IoManifest{
      .name = "holoocean",
      .description = "A vehicle in the HoloOcean simulator, through its bridge.",
      .telemetry = uuv::platform().telemetry,
      .commands = uuv::platform().commands,
      .make = [](poseidon::Ingest& ingest, const poseidon::Settings& settings) {
        return std::make_unique<HoloOcean>(ingest, address_from(settings));
      }});
}
