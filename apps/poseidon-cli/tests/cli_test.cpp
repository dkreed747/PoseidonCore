// Three processes: this test starts the Core, and runs the `poseidon` client against it.
#include <gtest/gtest.h>
#include <sys/wait.h>

#include <array>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <string>
#include <utility>

namespace {

struct CliTest : testing::Test {
  // The shell prints its process ID and becomes the Core.
  static FILE* serve() {
    setenv("POSEIDON_PLUGINS", PLUGINS, 1);
    setenv("POSEIDON_TREES", CLI_DIR "/trees", 1);
    setenv("ZENOH_CONFIG", CLI_DIR "/core.json5", 1);
    return popen("echo $$; exec " CORE " " CLI_DIR "/platform.yaml", "r");
  }
  CliTest() {
    std::array<char, 32> line{};
    if (core != nullptr && fgets(line.data(), line.size(), core) != nullptr) {
      pid = std::atoi(line.data());
    }
    EXPECT_GT(pid, 0);
    setenv("ZENOH_CONFIG", CLI_DIR "/client.json5", 1);
  }
  CliTest(const CliTest&) = delete;
  CliTest& operator=(const CliTest&) = delete;
  CliTest(CliTest&&) = delete;
  CliTest& operator=(CliTest&&) = delete;
  // The Core ends cleanly on SIGTERM.
  ~CliTest() override {
    if (pid > 0) {  // 0 would signal this process and its whole group
      kill(pid, SIGTERM);
    }
    EXPECT_EQ(core != nullptr ? pclose(core) : -1, 0);
  }

  // Runs `poseidon` with the arguments. Returns its exit code and what it printed.
  static std::pair<int, std::string> poseidon(const std::string& arguments) {
    FILE* out = popen((POSEIDON " " + arguments + " 2>&1").c_str(), "r");
    std::string printed;
    std::array<char, 256> part{};
    while (out != nullptr && fgets(part.data(), part.size(), out) != nullptr) {
      printed += part.data();
    }
    const int status = out != nullptr ? pclose(out) : -1;
    return {WIFEXITED(status) ? WEXITSTATUS(status) : -1, printed};
  }
  // What a command prints when it is done.
  static std::string done(const std::string& arguments) {
    const auto [code, printed] = poseidon(arguments);
    EXPECT_EQ(code, 0) << arguments << ": " << printed;
    return printed;
  }

  FILE* core = serve();
  int pid = 0;
};

TEST_F(CliTest, ListsTheCoreItsNodesAndItsTrees) {
  EXPECT_EQ(done("cores").find("auv1  5b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50  core "), 0);
  const std::string nodes = done("nodes");
  EXPECT_NE(nodes.find("action MoveToWaypoint  "), std::string::npos);
  EXPECT_NE(nodes.find("\n  input target list<float>  "), std::string::npos);
  EXPECT_NE(nodes.find("subtree LoiterFor"), std::string::npos);
  EXPECT_EQ(done("trees"),
            "1  subtree  DriftFor\n2  subtree  LoiterFor\n3  mission  demo\n"
            "4  mission  hop\n");
  EXPECT_EQ(done("--core auv1 state"), "idle, 0 faults\n");
  EXPECT_EQ(done("--core 5b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50 state"), "idle, 0 faults\n");
}

TEST_F(CliTest, StartsAMissionAndWatchesItToItsEnd) {
  const std::string flown = done("start hop --watch");
  EXPECT_EQ(flown.find("hop started\n"), 0);
  const auto running = flown.find("mission hop running (command)\n");
  const auto node = flown.find("node 1 running\n");
  const auto ended = flown.find("node 1 success\nmission hop succeeded (completed)\n");
  EXPECT_LT(running, node);
  EXPECT_LT(node, ended);
  EXPECT_NE(ended, std::string::npos);
  EXPECT_EQ(done("state"), "hop succeeded, 0 faults\n");
}

TEST_F(CliTest, StopsAMissionThatAnotherClientWatches) {
  auto watcher = std::async(std::launch::async, poseidon, "start 3 --watch");  // demo, by its ID
  std::string state;
  for (int tries = 0; tries < 100 && !state.starts_with("demo running, behavior is node");
       ++tries) {
    state = poseidon("state").second;
  }
  EXPECT_EQ(state.find("demo running, behavior is node 4, 0 faults"), 0) << state;
  EXPECT_EQ(done("start demo"), "demo is already running\n");
  const auto [busy, why] = poseidon("start hop");
  EXPECT_EQ(busy, 1);
  EXPECT_EQ(why, "poseidon: refused, busy: another mission is running\n");
  // `watch` never ends by itself. It opens with the state, then prints the summary it is sent.
  const auto [killed, watched] = poseidon("watch & sleep 2; kill $!; wait $!");
  EXPECT_EQ(watched.find("demo running, behavior is node 4, 0 faults\nsummary: demo running"), 0)
      << watched;

  EXPECT_EQ(done("stop"), "stopped\n");
  const auto [code, flown] = watcher.get();
  EXPECT_EQ(code, 1);  // the mission did not succeed
  EXPECT_NE(flown.find("mission demo stopped (command)\n"), std::string::npos) << flown;
  EXPECT_EQ(done("stop"), "nothing was running\n");
  EXPECT_EQ(done("state"), "demo stopped, 0 faults\n");
}

TEST_F(CliTest, SaysWhatItCannotDo) {
  for (const char* wrong : {"", "fly", "start", "stop now"}) {
    const auto [code, printed] = poseidon(wrong);
    EXPECT_EQ(code, 2) << wrong;
    EXPECT_EQ(printed.find("usage: poseidon"), 0);
    EXPECT_NE(printed.find("\n  start <tree> [--watch]  starts a saved mission"),
              std::string::npos);
  }
  const std::array<std::pair<const char*, const char*>, 4> refused{{
      {"start nowhere", "poseidon: no saved tree is 'nowhere'"},
      {"start hop --now", "poseidon: start does not know '--now'"},
      {"start LoiterFor", "poseidon: refused, wrong kind: 'LoiterFor' is a subtree"},
      {"--core auv2 trees", "poseidon: no Core is 'auv2'. There is auv1 (5b0c7a2e-"},
  }};
  for (const auto& [arguments, why] : refused) {
    const auto [code, printed] = poseidon(arguments);
    EXPECT_EQ(code, 1) << arguments;
    EXPECT_EQ(printed.find(why), 0) << printed;
  }
}

TEST(Cli, SaysThatNoCoreAnswers) {
  setenv("ZENOH_CONFIG", CLI_DIR "/core.json5", 1);  // a peer of nobody: it opens, and is alone
  const auto [code, printed] = CliTest::poseidon("trees");
  EXPECT_EQ(code, 1);
  EXPECT_EQ(printed, "poseidon: no Core answers\n");
}
}  // namespace
