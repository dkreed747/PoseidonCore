// Three processes: this test starts the Core, and runs the `poseidon` client against it.
#include <gtest/gtest.h>
#include <sys/wait.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <utility>

namespace {

// A Core for as long as this lives: the shell prints its process ID and becomes the Core.
struct Core {
  Core(const std::string& platform, const char* zenoh) {
    setenv("POSEIDON_PLUGINS", PLUGINS, 1);
    setenv("ZENOH_CONFIG", zenoh, 1);
    out = popen(("echo $$; exec " CORE " " CLI_DIR "/" + platform).c_str(), "r");
    setenv("ZENOH_CONFIG", CLI_DIR "/client.json5", 1);  // from here on, for the client
    std::array<char, 32> line{};
    if (out != nullptr && fgets(line.data(), line.size(), out) != nullptr) {
      pid = std::atoi(line.data());
    }
    EXPECT_GT(pid, 0);
  }
  Core(const Core&) = delete;
  Core& operator=(const Core&) = delete;
  Core(Core&&) = delete;
  Core& operator=(Core&&) = delete;
  // The Core ends cleanly on SIGTERM.
  ~Core() {
    if (pid > 0) {  // 0 would signal this process and its whole group
      kill(pid, SIGTERM);
    }
    EXPECT_EQ(out != nullptr ? pclose(out) : -1, 0);
  }
  FILE* out = nullptr;
  int pid = 0;
};

struct CliTest : testing::Test {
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
  // Asks until the answer starts as it should, for as long as a Core takes to start.
  // NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a command, then what it prints
  static std::string await(const std::string& arguments, const std::string& start) {
    std::string printed;
    for (int tries = 0; tries < 100 && !printed.starts_with(start); ++tries) {
      printed = poseidon(arguments).second;
    }
    EXPECT_TRUE(printed.starts_with(start)) << printed;
    return printed;
  }

  int library = setenv("POSEIDON_TREES", CLI_DIR "/trees", 1);  // before the Core starts
  std::unique_ptr<Core> core = std::make_unique<Core>("platform.yaml", CLI_DIR "/core.json5");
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
  await("state", "demo running, behavior is node 4, 0 faults");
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
  EXPECT_TRUE(done("--help").starts_with("usage: poseidon"));
  for (const char* wrong : {"", "fly", "start", "stop now", "start hop --now"}) {
    const auto [code, printed] = poseidon(wrong);
    EXPECT_EQ(code, 2) << wrong;
    EXPECT_EQ(printed.find("usage: poseidon"), 0);
    EXPECT_NE(printed.find("\n  start <tree> [--watch]  starts a saved mission"),
              std::string::npos);
  }
  const std::array<std::pair<const char*, const char*>, 3> refused{{
      {"start nowhere", "poseidon: no saved tree is 'nowhere'"},
      {"start LoiterFor", "poseidon: refused, wrong kind: 'LoiterFor' is a subtree"},
      {"--core auv2 trees", "poseidon: no Core is 'auv2'. There is auv1 (5b0c7a2e-"},
  }};
  for (const auto& [arguments, why] : refused) {
    const auto [code, printed] = poseidon(arguments);
    EXPECT_EQ(code, 1) << arguments;
    EXPECT_EQ(printed.find(why), 0) << printed;
  }
}

TEST_F(CliTest, WantsOneCoreNamedAmongSeveral) {
  const Core twin{"twin.yaml", CLI_DIR "/peer.json5"};  // two more, with one name
  const Core other{"other.yaml", CLI_DIR "/peer.json5"};
  std::string cores;
  for (int tries = 0; tries < 100 && std::ranges::count(cores, '\n') < 3; ++tries) {
    cores = poseidon("cores").second;
  }
  for (const char* several : {"trees", "--core auv2 stop"}) {
    const auto [code, printed] = poseidon(several);
    EXPECT_EQ(code, 1);
    EXPECT_TRUE(printed.starts_with("poseidon: several Cores answer. Choose one by its ID"));
    for (const char* each : {" auv1 (5b0c7a2e-", " auv2 (" TWIN ")", " auv2 (" OTHER ")"}) {
      EXPECT_NE(printed.find(each), std::string::npos) << printed;  // in the order they answer
    }
  }
  EXPECT_EQ(done("--core " TWIN " start hop"), "hop started\n");
  await("--core " TWIN " state", "hop succeeded");
  EXPECT_EQ(done("--core " OTHER " state"), "idle, 0 faults\n");  // the twin flew, nobody else
  EXPECT_EQ(done("--core auv1 state"), "idle, 0 faults\n");
}

TEST_F(CliTest, FollowsACoreThatRestartsAndLeavesOneThatWentSilent) {
  auto watcher = std::async(std::launch::async, poseidon, "watch & sleep 10; kill $!; wait $!");
  std::this_thread::sleep_for(std::chrono::seconds{2});  // the watcher has seen a summary
  core.reset();
  setenv("POSEIDON_TREES", CLI_DIR "/trees/few", 1);  // library IDs are new with a boot
  core = std::make_unique<Core>("platform.yaml", CLI_DIR "/core.json5");
  std::this_thread::sleep_for(std::chrono::seconds{4});  // the watcher takes two to connect again
  await("start slow", "slow started");
  const std::string watched = watcher.get().second;
  EXPECT_LT(watched.find("the Core restarted\n"), watched.find("mission slow running (command)\n"))
      << watched;
  EXPECT_EQ(watched.find("missed"), std::string::npos) << watched;

  watcher = std::async(std::launch::async, poseidon, "start slow --watch");
  std::this_thread::sleep_for(std::chrono::seconds{2});
  kill(core->pid, SIGSTOP);  // a Core that says nothing more
  const auto [code, printed] = watcher.get();
  kill(core->pid, SIGCONT);
  EXPECT_EQ(code, 1);
  EXPECT_EQ(printed, "slow is already running\nposeidon: the Core went silent\n");
}

TEST(Cli, SaysThatNoCoreAnswers) {
  setenv("ZENOH_CONFIG", CLI_DIR "/core.json5", 1);  // a peer of nobody: it opens, and is alone
  const auto [code, printed] = CliTest::poseidon("trees");
  EXPECT_EQ(code, 1);
  EXPECT_EQ(printed, "poseidon: no Core answers\n");
  setenv("ZENOH_CONFIG", CLI_DIR "/client.json5", 1);  // a client of a Core that is not there
  EXPECT_EQ(CliTest::poseidon("trees").second,
            "poseidon: cannot reach Zenoh. $ZENOH_CONFIG names its configuration file\n");
}
}  // namespace
