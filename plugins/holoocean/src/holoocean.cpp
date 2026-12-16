#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <cstdint>
#include <format>
#include <limits>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>

#include "poseidon/platform.hpp"
#include "poseidon/registry.hpp"

// The platform profile over UDP, to one vehicle of the HoloOcean bridge: see
// plugins/holoocean/README.md for the two datagrams. Each carries the whole state, so a lost one
// is replaced by the next, and either side may restart at any time.
namespace {
using poseidon::Value;
using poseidon::Vec;

struct Address {
  std::string host = "host.docker.internal";  // the machine outside the Core's container
  std::int64_t port = 7500;
  std::string vehicle = "auv0";  // the vehicle of the bridge's world that this Core drives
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
    } else {
      throw std::invalid_argument("holoocean: setting '" + name + "' is unknown or not valid");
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
    const ssize_t size = poll(&ready, 1, 100) > 0 ? recv(fd_, bytes.data(), bytes.size(), 0) : 0;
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
        socket_{address},
        listener_{[this](const std::stop_token& stop) {
          while (!stop.stop_requested()) {
            publish(socket_.receive());
          }
        }} {}

  // Sent every tick, also with nothing commanded: to the bridge it is the sign that the Core is
  // alive. `nan` is a setpoint that is not commanded.
  void send(const poseidon::Commands& commands) override {
    const auto wanted = [&commands](std::string_view key) {
      const Value* value = commands.get(key);
      return value != nullptr ? std::get<double>(*value) : std::numeric_limits<double>::quiet_NaN();
    };
    const Value* payload = commands.get("payload.enable");
    socket_.send(std::format("{} {} {} {} {:d}", vehicle_, wanted("autopilot.heading"),
                             wanted("autopilot.speed"), wanted("autopilot.depth"),
                             payload != nullptr && std::get<bool>(*payload)));
  }

 private:
  // Pushes the vehicle's state, all of it or, if the datagram is not a whole one, nothing.
  void publish(const std::string& datagram) {
    std::istringstream text{datagram};
    Vec position(3);
    double heading = 0;
    double speed = 0;
    double battery = 0;
    bool engaged = false;
    bool payload = false;
    bool connected = false;
    if (text >> position[0] >> position[1] >> position[2] >> heading >> speed >> engaged >>
        battery >> payload >> connected) {
      ingest_->push("nav.position", position);
      ingest_->push("nav.heading", heading);
      ingest_->push("nav.speed", speed);
      ingest_->push("autopilot.engaged", engaged);
      ingest_->push("engineering.battery", battery);
      ingest_->push("payload.active", payload);
      ingest_->push("comms.connected", connected);
    }
  }

  poseidon::Ingest* ingest_;
  std::string vehicle_;
  Socket socket_;
  std::jthread listener_;  // last, so it stops before what it uses
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add(poseidon::IoManifest{
      .name = "holoocean",
      .description = "A vehicle in the HoloOcean simulator, through its bridge.",
      .telemetry = poseidon::platform_telemetry(),
      .commands = poseidon::platform_commands(),
      .make = [](poseidon::Ingest& ingest, const poseidon::Settings& settings) {
        return std::make_unique<HoloOcean>(ingest, address_from(settings));
      }});
}
