#include "poseidon/core/api.hpp"

#include <gtest/gtest.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>

#include "poseidon/core/library.hpp"
#include "poseidon/registry.hpp"

namespace {
using namespace poseidon;
using namespace std::chrono_literals;

sockaddr address(decltype(getsockname) end, int socket) {
  sockaddr found{};
  socklen_t size = sizeof found;
  end(socket, &found, &size);
  return found;
}
std::string tcp(const sockaddr& end) {
  return end.sa_family == AF_INET ? std::string{std::begin(end.sa_data), std::end(end.sa_data)}
                                  : "";
}

template <class Option>
Option option(int socket, int name) {
  Option value{};
  socklen_t size = sizeof value;
  getsockopt(socket, SOL_SOCKET, name, &value, &size);
  return value;
}

int own_socket(const auto& wanted) {
  for (const auto& file : std::filesystem::directory_iterator{"/proc/self/fd"}) {
    const int socket = std::stoi(file.path().filename());
    if (wanted(socket)) {
      return socket;
    }
  }
  return -1;
}

TEST(ApiTest, ClosesTheLinkOfAClientThatStoppedReadingWithoutWaitingForIt) {
  const std::string config = testing::TempDir() + "linger.json5";
  std::ofstream{config} << "{ mode: 'router', scouting: { multicast: { enabled: false } }, "
                           "listen: { endpoints: ['tcp/127.0.0.1:0'] } }";
  setenv("ZENOH_CONFIG", config.c_str(), 1);
  const Registry registry;
  MissionLibrary library{registry, {}};
  const Api api{registry, library, {.id = "0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41", .name = "auv1"},
                {},       {},      2,
                [] {},    [] {}};

  const int listener = own_socket([](int socket) {
    return !tcp(address(getsockname, socket)).empty() && option<int>(socket, SO_ACCEPTCONN) == 1;
  });
  ASSERT_GE(listener, 0);
  const sockaddr core = address(getsockname, listener);
  const int client = socket(AF_INET, SOCK_STREAM, 0);
  ASSERT_EQ(connect(client, &core, sizeof core), 0);
  std::this_thread::sleep_for(500ms);

  const std::string mine = tcp(address(getsockname, client));
  const int link =
      own_socket([&mine](int socket) { return tcp(address(getpeername, socket)) == mine; });
  ASSERT_GE(link, 0);
  EXPECT_EQ(option<linger>(link, SO_LINGER).l_onoff, 0);
  close(client);
}
}  // namespace
