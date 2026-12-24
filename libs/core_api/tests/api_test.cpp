#include "poseidon/core/api.hpp"

#include <gtest/gtest.h>
#include <sys/socket.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>
#include <zenoh.hxx>

#include "poseidon/core/library.hpp"
#include "poseidon/registry.hpp"

namespace {
using namespace poseidon;

std::vector<int> tcp_links() {
  std::vector<int> links;
  for (const auto& file : std::filesystem::directory_iterator{"/proc/self/fd"}) {
    const int socket = std::stoi(file.path().filename());
    sockaddr peer{};
    socklen_t size = sizeof peer;
    if (getpeername(socket, &peer, &size) == 0 && peer.sa_family == AF_INET) {
      links.push_back(socket);
    }
  }
  return links;
}

TEST(ApiTest, NoLinkHasALingerThatWouldHoldUpItsClose) {
  const std::string config = testing::TempDir() + "linger.json5";
  std::ofstream{config} << "{ mode: 'router', scouting: { multicast: { enabled: false } }, "
                           "listen: { endpoints: ['tcp/127.0.0.1:17991'] } }";
  setenv("ZENOH_CONFIG", config.c_str(), 1);
  const Registry registry;
  MissionLibrary library{registry, {}};
  const Api api{registry,
                library,
                {},
                {.id = "0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41", .name = "auv1"},
                {},
                {},
                2,
                [] {},
                [] {},
                {},
                std::unexpected{std::string{"no mission was interrupted"}}};
  zenoh::Config to_core = zenoh::Config::create_default();
  to_core.insert_json5("mode", "'client'");
  to_core.insert_json5("scouting/multicast/enabled", "false");
  to_core.insert_json5("connect/endpoints", "['tcp/127.0.0.1:17991']");
  const zenoh::Session client = zenoh::Session::open(std::move(to_core));

  const std::vector<int> both_ends = tcp_links();
  EXPECT_EQ(both_ends.size(), 2U);
  for (const int link : both_ends) {
    linger asked{};
    socklen_t size = sizeof asked;
    ASSERT_EQ(getsockopt(link, SOL_SOCKET, SO_LINGER, &asked, &size), 0);
    EXPECT_EQ(asked.l_onoff, 0);
  }
}
}  // namespace
