#include <gtest/gtest.h>
#include <httplib.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <ctime>
#include <latch>
#include <list>
#include <memory>
#include <string>
#include <thread>
#include <utility>

#include "poseidon/triton/v1/triton.pb.h"

namespace {
namespace msg = poseidon::triton::v1;
using namespace std::chrono_literals;

constexpr const char* kRobot = "poseidon/5b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50/v1/";
constexpr const char* kSecond = "poseidon/6b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50/v1/";
constexpr const char* kNoRobot = "poseidon/00000000-0000-0000-0000-000000000000/v1/";
constexpr time_t kLookUpInThisThread = 0;

struct Process {
  Process(const char* zenoh, std::string program, std::string argument) {
    setenv("ZENOH_CONFIG", zenoh, 1);
    std::array<char*, 3> arguments{program.data(), argument.data(), nullptr};
    EXPECT_EQ(posix_spawn(&pid, program.c_str(), nullptr, nullptr, arguments.data(), environ), 0);
  }
  Process(const Process&) = delete;
  Process& operator=(const Process&) = delete;
  Process(Process&&) = delete;
  Process& operator=(Process&&) = delete;
  ~Process() {
    if (pid > 0) {
      kill(pid, frozen ? SIGKILL : SIGTERM);
      waitpid(pid, nullptr, 0);
    }
  }
  void freeze() {
    int status = 0;
    kill(pid, SIGSTOP);
    waitpid(pid, &status, WUNTRACED);
    frozen = WIFSTOPPED(status);
    EXPECT_TRUE(frozen);
  }
  bool frozen = false;
  pid_t pid = 0;
};

struct C2Test : testing::Test {
  static httplib::Client browser() {
    httplib::Client client{"127.0.0.1", 18600};
    client.set_connection_timeout(kLookUpInThisThread, std::chrono::microseconds{20s}.count());
    client.set_read_timeout(20s);
    return client;
  }
  static httplib::Result post(const std::string& path, const std::string& body = {},
                              const httplib::Headers& headers = {}) {
    return browser().Post("/" + path, headers, body, "application/x-protobuf");
  }
  template <class Reply, class Request>
  static Reply ask(const std::string& operation, Request request = {}) {
    request.mutable_header()->set_principal("station-a");
    request.mutable_header()->set_request_id(std::string(15, 'a') + ++count);
    const auto answer = post(kRobot + operation, request.SerializeAsString());
    Reply reply;
    EXPECT_TRUE(answer && answer->status == 200 && reply.ParseFromString(answer->body))
        << operation;
    EXPECT_EQ(reply.header().code(), msg::RESULT_CODE_OK) << reply.header().message();
    return reply;
  }
  void SetUp() override {
    setenv("POSEIDON_PLUGINS", PLUGINS, 1);
    setenv("POSEIDON_TREES", SITE "/trees", 1);
    setenv("POSEIDON_C2_PAGE", SITE "/page", 1);
    core = std::make_unique<Process>(SITE "/core.json5", CORE, SITE "/platform.yaml");
    station = std::make_unique<Process>(SITE "/station.json5", C2, "127.0.0.1:18600");
    await(kRobot);
  }
  static void await(const std::string& robot) {
    const auto late = std::chrono::steady_clock::now() + 20s;
    for (int status = 0; status != 200;) {
      ASSERT_LT(std::chrono::steady_clock::now(), late);
      std::this_thread::sleep_for(50ms);
      const auto answer = post(robot + "catalog/identity");
      status = answer ? answer->status : 0;
    }
  }
  static inline char count = 'a';
  std::unique_ptr<Process> core;
  std::unique_ptr<Process> station;
};

TEST_F(C2Test, PassesARequestToTheRobotAndItsReplyBack) {
  EXPECT_EQ(browser().Get("/")->body, "the page\n");
  EXPECT_EQ(
      (ask<msg::GetIdentityReply, msg::GetIdentityRequest>("catalog/identity").participant_name()),
      "auv1");
}

TEST_F(C2Test, PassesOnNothingButTheOperationsOfOneRobot) {
  EXPECT_EQ(post(std::string{kRobot} + "execution/explode")->status, 404);
  EXPECT_EQ(post("poseidon/*/v1/execution/stop")->status, 404);
  EXPECT_EQ(post(std::string{kRobot} + "execution/*")->status, 404);
  EXPECT_EQ(post("elsewhere")->status, 404);
}

TEST_F(C2Test, SaysWhenTheRobotDoesNotAnswer) {
  EXPECT_EQ(post(std::string{kNoRobot} + "catalog/identity")->status, 504);
}

TEST_F(C2Test, WaitsForASlowRobotAsLongAsThePageAsks) {
  core->freeze();
  for (const auto wait : {1s, 3s}) {
    const auto asked = std::chrono::steady_clock::now();
    const auto answer = post(std::string{kRobot} + "catalog/identity", {},
                             {{"Prefer", "wait=" + std::to_string(wait.count())}});
    const auto waited = std::chrono::steady_clock::now() - asked;
    EXPECT_EQ(answer->status, 504);
    EXPECT_GT(waited, wait - 100ms);
    EXPECT_LT(waited, wait + 1s);
  }
}

TEST_F(C2Test, AnswersForOneRobotWhileAnotherHangs) {
  Process second{SITE "/second.json5", CORE, SITE "/second.yaml"};
  await(kSecond);
  second.freeze();
  const auto asked = std::chrono::steady_clock::now();
  EXPECT_EQ(post(std::string{kRobot} + "execution/stop")->status, 200);
  EXPECT_LT(std::chrono::steady_clock::now() - asked, 1s);
}

TEST_F(C2Test, RefusesAPageTooManyAndStillStops) {
  std::latch open{32};
  std::atomic<bool> enough = false;
  std::list<std::jthread> pages;
  for (int i = 0; i < 32; ++i) {
    pages.emplace_back([&] {
      browser().Get("/status", [&, first = true](const char*, std::size_t) mutable {
        if (std::exchange(first, false)) {
          open.count_down();
        }
        return !enough;
      });
    });
  }
  open.wait();
  EXPECT_EQ(browser().Get("/status")->status, 503);
  EXPECT_EQ(post(std::string{kRobot} + "execution/stop")->status, 200);
  enough = true;
  pages.clear();
  int status = 503;
  for (int tries = 0; status == 503 && tries < 50; ++tries) {
    std::this_thread::sleep_for(100ms);
    browser().Get(
        "/status",
        [&status](const httplib::Response& page) {
          status = page.status;
          return false;
        },
        [](const char*, std::size_t) { return false; });
  }
  EXPECT_EQ(status, 200);
}

TEST_F(C2Test, LeavesAPortThatAnotherStationHas) {
  EXPECT_EQ(std::system("timeout 20 " C2 " 127.0.0.1:18600 2>&1 | grep 'cannot listen on'"), 0);
}

TEST_F(C2Test, TellsARefusalFromAnAnswer) {
  EXPECT_EQ(post(std::string{kRobot} + "catalog/identity", "no request")->status, 400);
}

TEST_F(C2Test, LetsNoOtherSiteFrameThePage) {
  EXPECT_NE(browser()
                .Get("/")
                ->get_header_value("Content-Security-Policy")
                .find("frame-ancestors 'none'"),
            std::string::npos);
}

TEST_F(C2Test, AnswersNoPageButItsOwn) {
  const std::string identity = std::string{kRobot} + "catalog/identity";
  EXPECT_EQ(post(identity, {}, {{"Origin", "http://127.0.0.1:18600"}})->status, 200);
  EXPECT_EQ(post(identity, {}, {{"Origin", "http://elsewhere.example"}})->status, 403);
  EXPECT_EQ(post(identity, {}, {{"Origin", "http://127.0.0.1:3000"}})->status, 403);
  EXPECT_EQ(post(identity, {}, {{"Host", "elsewhere.example:18600"}})->status, 403);
  EXPECT_EQ(post(identity, {}, {{"Host", "localhost.example:18600"}})->status, 403);
  EXPECT_EQ(browser().Get("/status", {{"Origin", "http://elsewhere.example"}})->status, 403);
}

TEST_F(C2Test, TakesNoRequestOutOfTheBodyOfARefusedOne) {
  httplib::Client page = browser();
  page.set_keep_alive(true);
  const httplib::Headers elsewhere{{"Origin", "http://elsewhere.example"}};
  const auto refused = page.Post("/" + std::string{kRobot} + "execution/stop", elsewhere,
                                 std::string(8192, 'x'), "text/plain");
  EXPECT_EQ(refused->status, 403);
  EXPECT_EQ(refused->get_header_value("Connection"), "close");
}

TEST_F(C2Test, StopsAMissionWhileManyPagesFollowIt) {
  std::list<std::string> heard(20);
  std::atomic<bool> enough = false;
  std::latch listening{20};
  std::list<std::jthread> pages;
  for (std::string& text : heard) {
    pages.emplace_back([&] {
      bool hears = false;
      browser().Get("/status", [&](const char* data, std::size_t size) {
        text.append(data, size);
        if (!hears && text.contains("status/summary ")) {
          hears = true;
          listening.count_down();
        }
        return !enough;
      });
    });
  }
  listening.wait();
  msg::SetControlRequest control;
  control.set_holder("station-a");
  ask<msg::SetControlReply>("authority/control", control);
  msg::StartMissionRequest start;
  start.set_library_id(1);
  ask<msg::StartMissionReply>("execution/start", start);
  const auto asked = std::chrono::steady_clock::now();
  EXPECT_EQ((ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop").outcome()),
            msg::OUTCOME_APPLIED);
  EXPECT_LT(std::chrono::steady_clock::now() - asked, 2s);
  std::this_thread::sleep_for(2s);
  enough = true;
  pages.clear();
  for (const std::string& text : heard) {
    EXPECT_NE(text.find(std::string{"data: "} + kRobot + "status/summary "), std::string::npos);
    EXPECT_NE(text.find(std::string{"data: "} + kRobot + "status/events "), std::string::npos);
  }
}

}  // namespace
