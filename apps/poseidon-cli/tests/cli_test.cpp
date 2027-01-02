#include <gtest/gtest.h>
#include <sys/wait.h>

#include <array>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <memory>
#include <regex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

#include "poseidon/core/sighting.hpp"
#include "poseidon/triton/client.hpp"

namespace {

constexpr const char* kWaiting =
    "poseidon: the stop is not confirmed yet. Still trying. The platform's own stop works without "
    "the Core\n";
constexpr const char* kNotSent =
    "poseidon: no stop was sent. The robot may still be flying. If you cannot reach it, stop it at "
    "its platform\n";

struct Core {
  Core(const std::string& platform, const char* zenoh, const char* plugins = PLUGINS) {
    setenv("POSEIDON_PLUGINS", plugins, 1);
    setenv("ZENOH_CONFIG", zenoh, 1);
    out = popen(("echo $$; exec " CORE " " CLI_DIR "/" + platform).c_str(), "r");
    setenv("ZENOH_CONFIG", CLI_DIR "/client.json5", 1);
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
  ~Core() {
    if (pid > 0) {
      kill(pid, SIGTERM);
    }
    EXPECT_EQ(out != nullptr ? pclose(out) : -1, crashed ? SIGKILL : 0);
  }
  void freeze() const {
    int status = 0;
    kill(pid, SIGSTOP);
    waitpid(pid, &status, WUNTRACED);
    EXPECT_TRUE(WIFSTOPPED(status));
  }
  void crash() { crashed = kill(pid, SIGKILL) == 0; }
  bool crashed = false;
  FILE* out = nullptr;
  int pid = 0;
};

struct CliTest : testing::Test {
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
  static std::string done(const std::string& arguments) {
    const auto [code, printed] = poseidon(arguments);
    EXPECT_EQ(code, 0) << arguments << ": " << printed;
    return printed;
  }
  // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
  static std::string await(const std::string& arguments, const std::string& start) {
    std::string printed;
    const auto late = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    while (!printed.starts_with(start) && std::chrono::steady_clock::now() < late) {
      printed = poseidon(arguments).second;
    }
    EXPECT_TRUE(printed.starts_with(start)) << printed;
    return printed;
  }

  static void take(const std::string& core = "", const std::string& name = "auv1") {
    await(core + "take", name + ": control is with station-a\n");
  }

  static std::pair<int, std::string> other(const std::string& arguments) {
    return poseidon("--as station-b " + arguments);
  }

  int library = setenv("POSEIDON_TREES", CLI_DIR "/trees", 1);
  int station = setenv("POSEIDON_AS", "station-a", 1);
  std::unique_ptr<Core> core = std::make_unique<Core>("platform.yaml", CLI_DIR "/core.json5");
};

TEST_F(CliTest, ListsTheCoreItsNodesAndItsTrees) {
  EXPECT_EQ(done("cores").find("auv1  5b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50  core "), 0);
  const std::string nodes = done("nodes");
  EXPECT_NE(nodes.find("action LocalMoveToWaypoint  "), std::string::npos);
  EXPECT_NE(nodes.find("\n  input target marine.LocalPosition2D  "), std::string::npos);
  EXPECT_NE(nodes.find("\n  input position marine.LocalPosition2D = $nav.position"),
            std::string::npos);
  EXPECT_NE(nodes.find("subtree LoiterFor"), std::string::npos);
  EXPECT_EQ(std::regex_replace(done("trees"), std::regex{"@[0-9a-f]{6}\n"}, "@\n"),
            "1  subtree  DriftFor@\n2  subtree  LoiterFor@\n3  mission  demo@\n"
            "4  mission  hop@\n5  mission  slip\n");
  EXPECT_EQ(done("--core auv1 state"), "idle, 0 faults\n");
}

TEST_F(CliTest, StartsAMissionAndWatchesItToItsEnd) {
  take();
  const std::string flown = done("start hop --watch");
  EXPECT_EQ(flown.find("auv1: hop started\n"), 0);
  const auto running = flown.find("mission hop running (command)\n");
  const auto node = flown.find("node 1 LocalMoveToWaypoint running\n");
  const auto ended =
      flown.find("node 1 LocalMoveToWaypoint success\nmission hop succeeded (completed)\n");
  EXPECT_LT(running, node);
  EXPECT_LT(node, ended);
  EXPECT_NE(ended, std::string::npos);
  EXPECT_EQ(done("state"), "hop succeeded, 0 faults\ncontrol is with station-a\n");
}

TEST_F(CliTest, StartsAMissionWithValuesForItsInputs) {
  take();
  const std::string tree = done("tree LoiterFor");
  EXPECT_NE(tree.find("LoiterFor revision 1\n  input center marine.Local"), std::string::npos);
  EXPECT_NE(tree.find("\n  input radius float = 10.0  metres\n"), std::string::npos) << tree;
  const std::string flown =
      done("start LoiterFor 'center={north: 5}' radius=~ seconds=1 --watch 'level={depth: 2}'");
  EXPECT_NE(flown.find("mission LoiterFor succeeded (completed)\n"), std::string::npos) << flown;
  EXPECT_EQ(
      done("state"),
      "LoiterFor succeeded, 0 faults\ncontrol is with station-a\n"
      "started with center={north: 5.0, east: 0.0} level={depth: 2.0, altitude: ~} seconds=1.0\n");
}

TEST_F(CliTest, StartsAnOlderRevisionWithItsOwnInputs) {
  await("state", "idle");
  core.reset();
  core = std::make_unique<Core>("saving.yaml", CLI_DIR "/core.json5");
  take();
  const auto save = [](const std::string& input) {
    const std::string file = CLI_DIR "/state/wait.yaml";
    std::ofstream{file} << std::format(
        "poseidon: 1\ntree: wait\ninterface: {{ inputs: {{ {0}: float }}, outputs: {{ done: bool "
        "}} }}\nroot: {{ type: Timeout, ports: {{ seconds: ${0} }}, children: [{{ type: "
        "PlatformReady }}] }}\n",
        input);
    const std::string saved = done("save " + file);
    return saved.substr(6, saved.find(" is saved") - 6);
  };
  const std::string older = save("seconds");
  save("time");
  EXPECT_EQ(poseidon("start " + older + " time=2").second,
            "poseidon: auv1: 'wait' has no input 'time', only: seconds\n");
  EXPECT_EQ(poseidon("start wait done=true").second,
            "poseidon: auv1: 'wait' has no input 'done', only: time\n");
  EXPECT_EQ(done("start " + older + " seconds=2"), "auv1: " + older + " started\n");
  EXPECT_TRUE(done("state").ends_with("\nstarted with seconds=2.0\n"));
  done("stop");
  done("delete wait");
  const std::string deleted = done("state");
  EXPECT_NE(deleted.find("\nstarted with values that cannot be read: "), std::string::npos)
      << deleted;
}

TEST_F(CliTest, WatchesAMissionToItsEndWithNoneOfItsEvents) {
  take();
  setenv("ZENOH_CONFIG", CLI_DIR "/lossy.json5", 1);
  const std::string flown = done("start hop --watch");
  EXPECT_EQ(flown.find("auv1: hop started\nevents were missed\n"), 0) << flown;
  EXPECT_TRUE(flown.ends_with(
      "\nhop succeeded, 0 faults\ncontrol is with station-a\nnode 1 LocalMoveToWaypoint success\n"))
      << flown;
}

TEST_F(CliTest, PrintsTheOutputsOfAMissionAlsoWithNoneOfItsEvents) {
  await("state", "idle");
  core.reset();
  core = std::make_unique<Core>("saving.yaml", CLI_DIR "/core.json5");
  take();
  done("save " CLI_DIR "/find.yaml");
  const std::string flown = done("start find --watch");
  EXPECT_TRUE(flown.ends_with("mission find succeeded (completed)\nended with margin=1.0\n"))
      << flown;
  EXPECT_TRUE(done("state").ends_with("\nended with margin=1.0\n"));
  setenv("ZENOH_CONFIG", CLI_DIR "/lossy.json5", 1);
  const std::string missed = done("start find --watch");
  EXPECT_NE(missed.find("events were missed\n"), std::string::npos) << missed;
  EXPECT_NE(missed.find("\nended with margin=1.0\n"), std::string::npos) << missed;
}

TEST_F(CliTest, PrintsAFaultThatComesAfterTheState) {
  take();
  namespace msg = poseidon::triton::v1;
  done("start hop --watch");
  auto watcher = std::async(std::launch::async, poseidon, "watch & sleep 4; kill $!; wait $!");
  std::this_thread::sleep_for(std::chrono::seconds{2});
  const poseidon::triton::Client client{""};
  const std::string prefix = poseidon::triton::key_prefix(client.cores().at(0));
  const auto now = client.call<msg::GetMissionStateReply>(
      prefix + "execution/state", msg::GetMissionStateRequest{}, poseidon::triton::kCommand);
  msg::ChangeEventBatch batch;
  batch.set_boot(now.summary().boot());
  batch.set_first_sequence(1);
  batch.add_events()->mutable_node_status()->set_node("99");
  batch.add_events()->mutable_fault()->set_description("late");
  client.session().put(zenoh::KeyExpr{prefix + "status/events"}, batch.SerializeAsString());
  const std::string watched = watcher.get().second;
  EXPECT_NE(watched.find("fault: late\n"), std::string::npos) << watched;
  EXPECT_EQ(watched.find("node 99"), std::string::npos) << watched;
}

TEST_F(CliTest, GoesOnWatchingACoreThatDoesNotSayHowTheMissionStands) {
  take();
  setenv("ZENOH_CONFIG", CLI_DIR "/stateless.json5", 1);
  auto watcher = std::async(std::launch::async, poseidon, "watch & sleep 5; kill $!; wait $!");
  std::this_thread::sleep_for(std::chrono::seconds{2});
  done("start hop");
  const std::string watched = watcher.get().second;
  EXPECT_EQ(watched.find("asking again how the mission stands: no Core answers on "), 0) << watched;
  EXPECT_NE(watched.find("\nmission hop running (command)\n"), std::string::npos) << watched;
}

TEST_F(CliTest, ListsAndReadsTheVehiclesKeys) {
  const std::string keys = done("keys");
  EXPECT_NE(keys.find("telemetry nav.position marine.LocalPosition2D  "), std::string::npos)
      << keys;
  EXPECT_NE(keys.find("\ncommand "), std::string::npos) << keys;
  EXPECT_TRUE(
      std::regex_match(done("read nav.depth nav.position"),
                       std::regex{"nav.depth=0.0  0.[0-9] s old\n"
                                  "nav.position=\\{north: 0.0, east: 0.0\\}  0.[0-9] s old\n"}));
  EXPECT_NE(done("read").find("autopilot.speed has no value\n"), std::string::npos) << done("read");
  EXPECT_EQ(poseidon("read nav.dept"),
            std::pair(1, std::string{"poseidon: auv1: no key 'nav.dept'. `poseidon keys` lists "
                                     "them\n"}));
  EXPECT_EQ(poseidon("watch nav.depth --every=0").second,
            "poseidon: '--every=0' is not --every=<seconds>, with a number from 0.1 to 3600\n");
}

TEST_F(CliTest, WatchesKeysBesideTheTreeAtTheRateItIsGiven) {
  take();
  auto watcher = std::async(std::launch::async, poseidon,
                            "watch --every=0.5 nav.depth nav.position & sleep 5; kill $!; wait $!");
  std::this_thread::sleep_for(std::chrono::seconds{1});
  done("start hop");
  const std::string watched = watcher.get().second;
  EXPECT_NE(watched.find("node 1 LocalMoveToWaypoint running\n"), std::string::npos) << watched;
  const std::regex values{"values: nav.depth=[0-9.]+ nav.position=\\{north: [^}]*\\}\n"};
  const auto lines = std::distance(std::sregex_iterator{watched.begin(), watched.end(), values},
                                   std::sregex_iterator{});
  EXPECT_GE(lines, 5) << watched;
  EXPECT_LE(lines, 11) << watched;
}

TEST_F(CliTest, TellsTheAgeOfAValueThatNothingWritesAnyMore) {
  await("state", "idle");
  core.reset();
  setenv("POSEIDON_TREES", CLI_DIR "/count", 1);
  core = std::make_unique<Core>("platform.yaml", CLI_DIR "/core.json5", CLI_DIR "/count/plugins");
  await("state", "idle");
  const std::string watched = poseidon("watch count.first & sleep 5; kill $!; wait $!").second;
  EXPECT_TRUE(std::regex_search(watched, std::regex{"count.first=7 \\([2-9].[0-9] s old\\)\n"}))
      << watched;
}

TEST_F(CliTest, AFrozenCoreHoldsUpTheValuesNoLongerThanOneTry) {
  await("state", "idle");
  auto watcher = std::async(std::launch::async, poseidon,
                            "watch --every=0.5 nav.depth & sleep 9; kill $!; wait $!");
  std::this_thread::sleep_for(std::chrono::seconds{2});
  core->freeze();
  std::this_thread::sleep_for(std::chrono::seconds{4});
  kill(core->pid, SIGCONT);
  const std::string watched = watcher.get().second;
  EXPECT_TRUE(std::regex_search(
      watched, std::regex{"values: nav.depth=0.0\n(values: no answer\n){2,5}"
                          "(summary: [^\n]*\n|fault: [^\n]*\n)*values: nav.depth=0.0\n"}))
      << watched;
}

TEST_F(CliTest, PrintsTheTrackOfTheNextMissionToItsEnd) {
  take();
  auto tracker =
      std::async(std::launch::async, poseidon, "track nav.position nav.depth --every=0.2");
  std::this_thread::sleep_for(std::chrono::seconds{2});
  done("start hop");
  const auto [code, printed] = tracker.get();
  EXPECT_EQ(code, 0);
  const std::string header =
      "time,nav.position.north,nav.position.east,nav.depth,tree,node,behavior\n";
  EXPECT_TRUE(std::regex_match(
      printed,
      std::regex{header + "0.00,[-0-9.e]+,[-0-9.e]+,[-0-9.e]+,mission,1,LocalMoveToWaypoint\n"
                          "([0-9.]+,[-0-9.e]+,[-0-9.e]+,[-0-9.e]+,mission,1,LocalMoveToWaypoint\n"
                          "){3,}"}))
      << printed;
}

TEST_F(CliTest, GoesOnWithATrackAfterACoreThatWasSilent) {
  take();
  auto tracker = std::async(std::launch::async, poseidon, "track nav.depth --every=0.5");
  done("start 3");
  std::this_thread::sleep_for(std::chrono::seconds{2});
  core->freeze();
  std::this_thread::sleep_for(std::chrono::seconds{3});
  kill(core->pid, SIGCONT);
  std::this_thread::sleep_for(std::chrono::seconds{2});
  await("stop", "auv1: stopped");
  const auto [code, printed] = tracker.get();
  EXPECT_EQ(code, 1);
  EXPECT_TRUE(std::regex_match(
      printed, std::regex{"time,nav.depth,tree,node,behavior\n"
                          "([0-9.]+,[-0-9.e]+,mission,5,LocalMoveToWaypoint\n){2,}"
                          "poseidon: the track has a gap: no answer\n"
                          "([0-9.]+,[-0-9.e]+,mission,5,LocalMoveToWaypoint\n){2,}"}))
      << printed;
  EXPECT_EQ(
      poseidon("track --every=1"),
      std::pair(1, std::string{"poseidon: a track needs a key. `poseidon keys` lists them\n"}));
}

TEST_F(CliTest, EndsATrackWithItsOwnFlight) {
  await("state", "idle");
  core.reset();
  setenv("POSEIDON_TREES", CLI_DIR "/trees/short", 1);
  core = std::make_unique<Core>("away.yaml", CLI_DIR "/core.json5");
  take();
  const auto track_of = [](const char* every) {
    auto tracker =
        std::async(std::launch::async, poseidon, std::string{"track nav.depth "} + every);
    std::this_thread::sleep_for(std::chrono::seconds{2});
    return tracker;
  };

  auto recovered = track_of("--every=0.1");
  done("start hop");
  await("state", "hop failed, the fallback tree is flying");
  std::this_thread::sleep_for(std::chrono::milliseconds{500});
  done("start hop");
  const auto [failed, flight] = recovered.get();
  EXPECT_EQ(failed, 1);
  EXPECT_TRUE(std::regex_match(flight, std::regex{"time,nav.depth,tree,node,behavior\n"
                                                  "([0-9.]+,[-0-9.e]+,mission,1,LocalMove.*\n)+"
                                                  "([0-9.]+,[-0-9.e]+,fallback,1,LocalMove.*\n)+"}))
      << flight;
  poseidon("stop");

  auto stopped = track_of("--every=30");
  done("start hop");
  done("stop");
  done("start hop");
  EXPECT_EQ(stopped.get().first, 1);
  poseidon("stop");

  auto brief = track_of("--every=30");
  done("start blink");
  EXPECT_EQ(brief.get().first, 1);
}

TEST_F(CliTest, GoesOnWithATrackWhenTheMissionGoesOnAfterARestart) {
  await("state", "idle");
  std::filesystem::remove_all(CLI_DIR "/restarts");
  std::filesystem::create_directory(CLI_DIR "/restarts");
  setenv("POSEIDON_TREES", CLI_DIR "/trees/few", 1);
  const auto serve = [this](const char* platform) {
    core.reset();
    core = std::make_unique<Core>(platform, CLI_DIR "/core.json5");
    take();
  };
  const auto track_until_a_crash = [this] {
    auto tracker = std::async(std::launch::async, poseidon, "track nav.depth --every=0.1");
    std::this_thread::sleep_for(std::chrono::seconds{2});
    done("start slow");
    std::this_thread::sleep_for(std::chrono::milliseconds{1500});
    core->crash();
    return tracker;
  };

  serve("restarts.yaml");
  auto resumed = track_until_a_crash();
  serve("restarts.yaml");
  await("state", "slow running");
  std::this_thread::sleep_for(std::chrono::seconds{1});
  done("stop");
  const auto [stopped, flight] = resumed.get();
  EXPECT_EQ(stopped, 1);
  const std::string rows = "([0-9.]+,[-0-9.e]+,mission,1,LocalMoveToWaypoint\n){5,}";
  EXPECT_TRUE(std::regex_search(
      flight, std::regex{rows + "(poseidon: the track has a gap: .*\n)+" + rows + "$"}))
      << flight;

  serve("platform.yaml");
  auto ended = track_until_a_crash();
  serve("platform.yaml");
  done("start slow");
  EXPECT_EQ(ended.wait_for(std::chrono::seconds{10}), std::future_status::ready);
  done("stop");
  EXPECT_EQ(ended.get().first, 1);
}

TEST_F(CliTest, SaysThatATrackCannotBeWritten) {
  EXPECT_EQ(poseidon("track nav.depth 2>&1 > /dev/full; exit $?"),
            std::pair(1, std::string{"poseidon: auv1: cannot write the track\n"}));
}

TEST_F(CliTest, StopsAMissionThatAnotherClientWatches) {
  take();
  auto watcher = std::async(std::launch::async, poseidon, "start 3 --watch");
  await("state", "demo running, behavior is node 5, 0 faults");
  EXPECT_EQ(done("start demo"), "auv1: demo is already running\n");
  const auto [busy, why] = poseidon("start hop");
  EXPECT_EQ(busy, 1);
  EXPECT_EQ(why, "poseidon: auv1: refused, busy: another mission is running\n");
  const auto [killed, watched] = poseidon("watch & sleep 2; kill $!; wait $!");
  EXPECT_EQ(watched.find("demo running, behavior is node 5, 0 faults\ncontrol is with "
                         "station-a\nnode 1 Guard running\n"),
            0)
      << watched;
  EXPECT_NE(watched.find("\nnode 5 LocalMoveToWaypoint running\n"), std::string::npos) << watched;
  EXPECT_EQ(watched.find("summary: demo running, behavior is node 5, 0 faults"), std::string::npos)
      << watched;

  EXPECT_EQ(done("stop"), "auv1: stopped\n");
  const auto [code, flown] = watcher.get();
  EXPECT_EQ(code, 1);
  EXPECT_NE(flown.find("mission demo stopped (command)\n"), std::string::npos) << flown;
  EXPECT_EQ(done("stop"), "auv1: nothing is running\n");
  EXPECT_EQ(done("state"), "demo stopped, 0 faults\ncontrol is with station-a\n");
}

TEST_F(CliTest, EditsARunningMissionAndHandsControlOver) {
  take();
  EXPECT_EQ(done("tree hop"),
            "hop revision 1\n1 LocalMoveToWaypoint level={depth: 0.0, altitude: ~} target={north: "
            "4.0, east: 0.0}\n");
  EXPECT_EQ(done("start demo"), "auv1: demo started\n");
  EXPECT_EQ(done("set demo 5 'target={north: 30, east: 20}' speed=2"),
            "auv1: demo is at revision 2, live\n"
            "5 LocalMoveToWaypoint level={depth: 5.0, altitude: ~} speed=2.0 target={north: 30.0, "
            "east: 20.0}\n");
  const std::string added =
      done("insert 3 4 end LocalMoveToWaypoint 'target=$nav.position' 'level={depth: 0}'");
  std::smatch line;
  ASSERT_TRUE(std::regex_match(added, line,
                               std::regex{"auv1: demo is at revision 3, live, new node (\\d+)\n"
                                          "(\\d+) LocalMoveToWaypoint level=\\{depth: 0.0, "
                                          "altitude: ~\\} target=\\$nav.position\n"}))
      << added;
  EXPECT_EQ(line[1], line[2]);
  const std::string tree = done("tree demo");
  EXPECT_EQ(tree.find("demo revision 3\n1 Guard condition=$autopilot.engaged\n  2 Fallback"), 0)
      << tree;
  EXPECT_NE(tree.find("\n        5 LocalMoveToWaypoint level={depth: 5.0, altitude: ~} speed=2.0 "
                      "target={north: "
                      "30.0, east: 20.0}\n"),
            std::string::npos);
  EXPECT_TRUE(tree.contains(
      "\n        12 LocalMoveToWaypoint level={depth: 0.0, altitude: ~} target=$nav.position\n"))
      << tree;
  EXPECT_EQ(done("remove demo " + line.str(1)), "auv1: demo is at revision 4, live\n");
  EXPECT_EQ(
      done("set demo 5 speed 'target={north: 70}'"),
      "auv1: demo is at revision 5, live\n"
      "5 LocalMoveToWaypoint level={depth: 5.0, altitude: ~} target={north: 70.0, east: 20.0}\n");

  EXPECT_EQ(
      other("take").second.find("poseidon: auv1: refused, permission denied: 'station-a' holds"),
      0);
  EXPECT_EQ(done("--as lead take"), "auv1: control is with lead\n");
  const auto [refused, why] = poseidon("set demo 5 speed=1");
  EXPECT_EQ(refused, 1);
  EXPECT_TRUE(why.starts_with("poseidon: auv1: refused, permission denied: 'lead' holds")) << why;
  EXPECT_EQ(poseidon("pass station-b").first, 1);
  EXPECT_TRUE(done("state").ends_with("\ncontrol is with lead\n"));
  EXPECT_EQ(done("stop"), "auv1: stopped\n");
  EXPECT_EQ(done("--as lead pass station-b"), "auv1: control is with station-b\n");
  EXPECT_EQ(other("start hop").second, "auv1: hop started\n");
  EXPECT_EQ(other("release").second, "auv1: control is with nobody\n");
  EXPECT_NE(other("start hop").second.find("take it first"), std::string::npos);

  unsetenv("POSEIDON_AS");
  EXPECT_EQ(poseidon("stop").first, 0);
  EXPECT_EQ(poseidon("take").second,
            "poseidon: take control as whom? Name yourself with --as or $POSEIDON_AS\n");
}

TEST_F(CliTest, KeepsControlWhileItWatchesAndLosesItWhenItGoesSilent) {
  take();
  core.reset();
  core = std::make_unique<Core>("brief.yaml", CLI_DIR "/core.json5");
  take();
  EXPECT_EQ(poseidon("watch & sleep 6; kill $!; wait $!").second.find("silent"), std::string::npos);
  EXPECT_EQ(other("take").first, 1);
  std::this_thread::sleep_for(std::chrono::seconds{4});
  EXPECT_TRUE(other("state").second.ends_with("control is with station-a, who has gone silent\n"));
  EXPECT_EQ(other("take").second, "auv1: control is with station-b\n");
  EXPECT_EQ(poseidon("take").first, 1);
}

TEST_F(CliTest, StopsUnderANameThatIsNoneAndDoesNoMore) {
  take();
  const std::string why =
      "poseidon: the name of --as or $POSEIDON_AS must be 1 to 64 letters, digits, _ and -, and "
      "not "
      "'nobody'\n";
  for (const std::string& bad : {std::string{"st\xe9phane"}, std::string(300, 'x')}) {
    done("start demo");
    EXPECT_EQ(poseidon("--as " + bad + " take"), std::pair(1, why));
    EXPECT_EQ(poseidon("--as " + bad + " stop"), std::pair(0, why + "auv1: stopped\n"));
  }
}

TEST_F(CliTest, ListsTheTypesAndWritesAStructAsAMissionFileWould) {
  take();
  EXPECT_NE(done("types").find("struct example.Band\n  low float = 0.0\n  high float = 0.0\n"),
            std::string::npos);
  EXPECT_NE(done("nodes").find("\n  input band example.Band = {low: 0.0, high: 1.0}  "),
            std::string::npos);
  EXPECT_EQ(
      done("insert demo 4 end Within value=1 'band={high: 2}'"),
      "auv1: demo is at revision 2, new node 12\n12 Within band={low: 0.0, high: 2.0} value=1.0\n");
  EXPECT_NE(done("tree demo").find(" 12 Within band={low: 0.0, high: 2.0} value=1.0\n"),
            std::string::npos);
  EXPECT_EQ(done("set demo 12 'band={low: 0.0, high: 2.0}' value=3"),
            "auv1: demo is at revision 3\n12 Within band={low: 0.0, high: 2.0} value=3.0\n");
  EXPECT_NE(done("tree demo").find(" 12 Within band={low: 0.0, high: 2.0} value=3.0\n"),
            std::string::npos);
}

TEST_F(CliTest, PrintsAMissionThatCannotStartAndTakesItsBadBindingsAway) {
  take();
  EXPECT_EQ(done("tree slip"),
            "slip revision 1\n1 LocalMoveToWaypoint sped=? speed=\"fast\" (does not fit float)\n");
  EXPECT_EQ(poseidon("set slip 1 sped speed")
                .second.find("poseidon: auv1: refused, validation failed: "
                             "node 1 (LocalMoveToWaypoint): port 'target'"),
            0);
  EXPECT_EQ(
      done("set slip 1 sped speed 'target={north: 4, east: 0}' 'level={depth: 0, altitude: ~}'"),
      "auv1: slip is at revision 2\n1 LocalMoveToWaypoint level={depth: 0.0, altitude: ~} "
      "target={north: 4.0, "
      "east: 0.0}\n");
  EXPECT_EQ(done("set slip 1 'speed=$nav.speed' 'radius=~'"),
            "auv1: slip is at revision 3\n1 LocalMoveToWaypoint level={depth: 0.0, altitude: ~} "
            "speed=$nav.speed "
            "target={north: 4.0, east: 0.0}\n");
  EXPECT_NE(poseidon("set slip 1 'level={altitude: 5}'")
                .second.find("port 'level' must be a 'depth' or an 'altitude', not both"),
            std::string::npos);
  EXPECT_NE(
      done("set slip 1 'level={altitude: 5, depth: ~}'").find(" level={depth: ~, altitude: 5.0} "),
      std::string::npos);
}

TEST_F(CliTest, KeepsEveryRevisionOfAMissionAndStartsAnyOfThem) {
  take();
  std::filesystem::remove_all(CLI_DIR "/state/names");
  for (const char* trees : {CLI_DIR "/trees", CLI_DIR "/trees/again"}) {
    core.reset();
    setenv("POSEIDON_TREES", trees, 1);
    core = std::make_unique<Core>("saving.yaml", CLI_DIR "/core.json5");
    take();
  }
  const std::string trees = done("trees --all");
  std::smatch lines;
  ASSERT_TRUE(std::regex_search(
      trees, lines,
      std::regex{
          "\n4  mission  hop@.{6}  newest  hand-written file\n5  mission  (hop@[0-9a-f]{6})\n"}))
      << trees;
  EXPECT_NE(done("tree hop").find("north: 9.0"), std::string::npos);
  const std::string old = lines[1];
  EXPECT_NE(done("tree " + old).find("north: 4.0"), std::string::npos);
  EXPECT_EQ(done("start " + old + " --watch").find("auv1: " + old + " started\n"), 0);
  EXPECT_EQ(done("state"), old + " succeeded, 0 faults\ncontrol is with station-a\n");
  EXPECT_TRUE(done("set " + old + " 1 speed=2").starts_with("auv1: hop is at revision 2\n"));
  EXPECT_EQ(poseidon("start " + old).second.find("poseidon: auv1: " + old + " was edited"), 0);
  EXPECT_EQ(done("start hop"), "auv1: hop started\n");
}

TEST_F(CliTest, PrintsAnIntTooLargeForItsPortAndSaysTheRange) {
  take();
  core.reset();
  setenv("POSEIDON_TREES", CLI_DIR "/count", 1);
  core = std::make_unique<Core>("platform.yaml", CLI_DIR "/core.json5", CLI_DIR "/count/plugins");
  take();
  EXPECT_EQ(await("tree large", "large"),
            "large revision 1\n1 Count n=99999999999 (does not fit int)\n");
  const std::string refused =
      "poseidon: auv1: refused, validation failed: node 1 (Count): port 'n' holds 99999999999, not "
      "an "
      "int from -2147483648 to 2147483647";
  EXPECT_TRUE(poseidon("start large").second.starts_with(refused));
  EXPECT_TRUE(poseidon("set large 1 n=99999999999").second.starts_with(refused));
  EXPECT_EQ(done("set large 1 n=3"), "auv1: large is at revision 2\n1 Count n=3\n");
}

TEST_F(CliTest, SetsOnlyTheFieldsNamed) {
  take();
  core.reset();
  setenv("POSEIDON_TREES", CLI_DIR "/count", 1);
  core = std::make_unique<Core>("platform.yaml", CLI_DIR "/core.json5", CLI_DIR "/count/plugins");
  take();
  await("tree signs",
        "signs revision 1\n1 Post sign={text: \"$$5\", at: {x: 2.0, y: 3.0}, next: ~}\n");
  const std::array<std::pair<const char*, const char*>, 7> edits{{
      {"{at: {y: 4}}", "{text: \"$$5\", at: {x: 2.0, y: 4.0}, next: ~}"},
      {"{next: {x: 7}}", "{text: \"$$5\", at: {x: 2.0, y: 4.0}, next: {x: 7.0, y: 0.0}}"},
      {"{next: {y: 8}}", "{text: \"$$5\", at: {x: 2.0, y: 4.0}, next: {x: 7.0, y: 8.0}}"},
      {"{text: \"$$5\", at: {x: 2, y: 4}, next: {y: 9}}",
       "{text: \"$$5\", at: {x: 2.0, y: 4.0}, next: {x: 7.0, y: 9.0}}"},
      {"{text: \"$$x\", next: ~}", "{text: \"$$x\", at: {x: 2.0, y: 4.0}, next: ~}"},
      {"{}", "{text: \"$$x\", at: {x: 2.0, y: 4.0}, next: ~}"},
      {"{text: go, at: {x: 5, y: 6}, next: ~}", "{text: \"go\", at: {x: 5.0, y: 6.0}, next: ~}"},
  }};
  for (int revision = 2; const auto& [written, held] : edits) {
    EXPECT_EQ(done("set signs 1 'sign=" + std::string{written} + "'"),
              "auv1: signs is at revision " + std::to_string(revision++) + "\n1 Post sign=" + held +
                  "\n");
  }
  done("set signs 1 'sign={text: a}' & " POSEIDON " set signs 1 'sign={at: {x: 1}}' & " POSEIDON
       " set signs 1 'sign={at: {y: 2}}'; wait");
  EXPECT_EQ(done("tree signs"),
            "signs revision 11\n1 Post sign={text: \"a\", at: {x: 1.0, y: 2.0}, next: ~}\n");
  EXPECT_TRUE(done("set signs 1 sign").ends_with("\n1 Post\n"));
  const std::string why =
      "poseidon: auv1: port 'sign' is not set on this node, so there are no other fields to keep. "
      "Write "
      "every field of sign.Sign: text, at, next\n";
  EXPECT_EQ(poseidon("set signs 1 'sign={text: go}'"), std::pair(1, why));
  EXPECT_EQ(poseidon("set signs 1 'sign={text: go, at: {x: 5}, next: ~}'"), std::pair(1, why));
  EXPECT_TRUE(done("set signs 1 'sign={text: go, at: {x: 5, y: 6}, next: ~}'")
                  .ends_with("\n1 Post sign={text: \"go\", at: {x: 5.0, y: 6.0}, next: ~}\n"));
}

TEST_F(CliTest, SetsOneOfTwoFieldsThatAreRequired) {
  take();
  EXPECT_TRUE(done("types").contains("\n  position marine.GeoPosition2D, required\n"));
  EXPECT_TRUE(done("types").contains(
      "struct marine.GeoPosition2D\n  latitude float to 6 decimals, required\n"
      "  longitude float to 6 decimals, required\n"));
  done(
      "insert demo 4 end GlobalMoveToWaypoint 'level={depth: 0}' 'target={latitude: 41.5, "
      "longitude: -71}'");
  EXPECT_TRUE(done("set demo 12 'target={latitude: 41.6}'")
                  .ends_with(" target={latitude: 41.6, longitude: -71.0}\n"));
  const auto [code, printed] = poseidon("set demo 12 'target={latitude: 41.7, longitud: 5}'");
  EXPECT_EQ(code, 1);
  EXPECT_TRUE(printed.contains("port 'target' holds a field 'longitud', not one of ")) << printed;
}

TEST_F(CliTest, WatchesASubtreeByNameAndSetsItThroughTheNodeThatUsesIt) {
  take();
  EXPECT_NE(done("insert demo 4 0 LoiterFor 'center={north: 2}' 'level={depth: 0}' seconds=100")
                .find("new node 12\n12 LoiterFor@"),
            std::string::npos);
  EXPECT_EQ(done("start demo"), "auv1: demo started\n");
  await("state", "demo running, behavior is node 12/3, 0 faults");
  const std::string watched = poseidon("watch & sleep 2; kill $!; wait $!").second;
  EXPECT_NE(watched.find(
                "\nnode 12 LoiterFor running\nnode 12/1 LoiterFor/ForceSuccess running\n"
                "node 12/2 LoiterFor/Timeout running\nnode 12/3 LoiterFor/LocalLoiter running\n"),
            std::string::npos)
      << watched;

  EXPECT_EQ(poseidon("set demo 12/3 radius=15 speed=2").second,
            "poseidon: auv1: node 12/3 is inside LoiterFor, which stays as it was saved. Set node "
            "12, which uses it: `poseidon set demo 12 <port=value>`\n");
  EXPECT_TRUE(done("set demo 12 radius=15").starts_with("auv1: demo is at revision 3, live\n12 "));
  EXPECT_NE(done("tree demo")
                .find(" 12/3 LocalLoiter center={north: 2.0, east: 0.0} level={depth: 0.0, "
                      "altitude: ~} radius=15.0\n"),
            std::string::npos);
  EXPECT_EQ(done("stop"), "auv1: stopped\n");
}

TEST_F(CliTest, WatchesTheFallbackTreeWithItsOwnTypes) {
  await("state", "idle");
  core.reset();
  core = std::make_unique<Core>("short.yaml", CLI_DIR "/core.json5");
  take();
  const std::string live =
      poseidon("watch & sleep 1; " POSEIDON " start hop; sleep 3; kill $!; wait $!").second;
  EXPECT_NE(live.find("\nnode 1 LocalMoveToWaypoint running\n"), std::string::npos) << live;
  const auto fallback = live.find("\nmission hop failed (fallback)\n");
  ASSERT_NE(fallback, std::string::npos) << live;
  EXPECT_NE(live.find("\nmission hop failed (failed): the mission ran past its time limit\n"),
            std::string::npos)
      << live;
  EXPECT_NE(done("state").find("\nthe mission failed: the mission ran past its time limit\n"),
            std::string::npos);
  EXPECT_NE(live.find("\nnode 1 Sequence success\n", fallback), std::string::npos) << live;
  const std::string after = poseidon("watch & sleep 1; kill $!; wait $!").second;
  EXPECT_NE(after.find("\nnode 1 Sequence success\nnode 2 LocalMoveToWaypoint success\n"),
            std::string::npos)
      << after;
  EXPECT_EQ(done("fallback"),
            "home\n1 Sequence\n  2 LocalMoveToWaypoint level={depth: 0.0, altitude: ~} "
            "target={north: 0.0, east: 0.0}\n");
}

TEST_F(CliTest, LooksBackAtTheBatteryWithWhichAMissionFailed) {
  await("state", "idle");
  EXPECT_EQ(poseidon("failure").second,
            "poseidon: auv1: refused, not found: no mission has failed since this Core started\n");
  core.reset();
  setenv("POSEIDON_TREES", CLI_DIR "/trees/alone", 1);
  core = std::make_unique<Core>("fault.yaml", CLI_DIR "/core.json5");
  take();
  EXPECT_EQ(poseidon("start alone --watch").first, 1);
  const std::string all = done("failure");
  EXPECT_TRUE(all.starts_with("alone revision 1 failed at 20")) << all;
  EXPECT_NE(all.find(" s  node 3 LocalMoveToWaypoint running\n"
                     "            target={north: 200.0, east: 0.0}\n"),
            std::string::npos)
      << all;
  const std::regex last{
      "   0.0 s  node 2 PlatformReady failure\n"
      "            reserve=0.3\n"
      "            engaged=true  \\(\\$autopilot.engaged\\)\n"
      "            battery=0.29[0-9]+  \\(\\$engineering.battery\\)\n"
      "   0.0 s  node 3 LocalMoveToWaypoint idle\n"
      "   0.0 s  node 1 Sequence failure\n$"};
  EXPECT_TRUE(std::regex_search(all, last)) << all;
  const std::string brief = done("failure --ticks=2");
  EXPECT_NE(brief.find("\n   0.1 s  node 3 LocalMoveToWaypoint running\n"), std::string::npos)
      << brief;
  EXPECT_TRUE(std::regex_search(brief, last)) << brief;
  const std::string tick = done("failure --ticks=1");
  EXPECT_TRUE(std::regex_search(tick, std::regex{"before the failure:\n"
                                                 "   0.0 s  node 2 PlatformReady failure\n"
                                                 "            reserve=0.3\n(            .*\n)+"
                                                 "   0.0 s  node 1 Sequence failure\n$"}))
      << tick;
  for (const char* wrong : {"failure --ticks=0", "failure --ticks=1 --ticks=2"}) {
    EXPECT_EQ(poseidon(wrong).second, "poseidon: failure takes one --ticks=<number>, from 1\n");
  }
}

TEST_F(CliTest, LooksBackAtADecoratorAnEditAndAFault) {
  await("state", "idle");
  core.reset();
  setenv("POSEIDON_TREES", CLI_DIR "/count", 1);
  core = std::make_unique<Core>("platform.yaml", CLI_DIR "/core.json5", CLI_DIR "/count/plugins");
  take();
  done("start hold");
  done("remove hold 3");
  done("set hold 4 most=5");
  await("state", "hold failed");
  const auto held = [](const std::string& most) {
    return "            n=7  \\(\\$count.first, [0-9.]+ s old\\)\n            most=" + most + "\n";
  };
  const std::string last =
      "   0.0 s  the mission was edited\n"
      "   0.0 s  fault at node 4 Hold: too many\n"
      "   0.0 s  node 4 Hold failure\n" +
      held("5") + "   0.0 s  node 1 Sequence failure\n$";
  const std::string all = done("failure");
  EXPECT_TRUE(std::regex_search(all, std::regex{" s  node 4 Hold running\n" + held("8")})) << all;
  EXPECT_TRUE(std::regex_search(
      all, std::regex{" s  the mission was edited\n +[0-9.]+ s  node 3 Count idle\n"}))
      << all;
  EXPECT_TRUE(std::regex_search(all, std::regex{last})) << all;
  const std::string brief = done("failure --ticks=2");
  EXPECT_TRUE(brief.contains("node 5 Count success")) << brief;
  EXPECT_FALSE(brief.contains("node 2 Count")) << brief;
}

TEST_F(CliTest, LooksBackAtWhatANodeReadAndNotAtWhatALaterOneWrote) {
  await("state", "idle");
  core.reset();
  setenv("POSEIDON_TREES", CLI_DIR "/count", 1);
  core = std::make_unique<Core>("platform.yaml", CLI_DIR "/core.json5", CLI_DIR "/count/plugins");
  take();
  done("start over");
  await("state", "over failed");
  const std::string all = done("failure");
  EXPECT_TRUE(
      all.ends_with("   0.0 s  node 2 Set success\n"
                    "            from=-1\n"
                    "            to=-1  ($n)\n"
                    "   0.0 s  node 4 Count failure\n"
                    "            n=-1  ($n)\n"
                    "   0.0 s  node 5 Set success\n"
                    "            from=1\n"
                    "            to=1  ($n)\n"
                    "   0.0 s  node 3 Fallback success\n"
                    "   0.0 s  node 6 Set success\n"
                    "            from=?  ($n, which the node writes too)\n"
                    "            to=1  ($n)\n"
                    "   0.0 s  node 7 Count failure\n"
                    "            n=0\n"
                    "   0.0 s  node 1 Sequence failure\n"))
      << all;
}

TEST_F(CliTest, InsertsOneRevisionOfASubtree) {
  take();
  const std::string trees = done("trees");
  std::smatch line;
  ASSERT_TRUE(std::regex_search(trees, line, std::regex{"LoiterFor@[0-9a-f]{6}"})) << trees;
  const std::string ports = " 'center={north: 2}' 'level={depth: 0}' seconds=1";
  EXPECT_TRUE(
      done("insert demo 4 end " + line.str() + ports).starts_with("auv1: demo is at revision 2"));
  EXPECT_NE(done("tree demo").find("LocalLoiter center={north: 2.0,"), std::string::npos);
  EXPECT_NE(poseidon("insert demo 4 end LoiterFor@00000000" + ports)
                .second.find("no revision 'LoiterFor@00000000' is saved here"),
            std::string::npos);
}

TEST_F(CliTest, ChecksAMissionFileWithoutControl) {
  EXPECT_EQ(done("check " CLI_DIR "/trees/hop.yaml"),
            "auv1: " CLI_DIR "/trees/hop.yaml compiles\n");
  const auto [code, said] = poseidon("check " CLI_DIR "/trees/slip.yaml");
  EXPECT_EQ(code, 1);
  EXPECT_TRUE(said.starts_with("poseidon: auv1: refused, validation failed: node ")) << said;
  EXPECT_EQ(poseidon("check " CLI_DIR "/nowhere.yaml").second,
            "poseidon: cannot read " CLI_DIR "/nowhere.yaml\n");
}

TEST_F(CliTest, SavesAMissionAndStartsIt) {
  take();
  const std::string file = CLI_DIR "/hop-again.yaml";
  EXPECT_EQ(poseidon("save " CLI_DIR "/trees/hop.yaml")
                .second.find("poseidon: auv1: refused, not writable"),
            0);
  std::filesystem::remove_all(CLI_DIR "/state/names");
  core.reset();
  core = std::make_unique<Core>("saving.yaml", CLI_DIR "/core.json5");
  take();
  std::string text = await("get hop", "poseidon: 1\ntree: hop\n");
  text.replace(text.find("4.0"), 3, "9.0");
  std::ofstream{file} << text;
  const std::string saved = done("save " + file);
  std::smatch revision;
  ASSERT_TRUE(std::regex_match(saved, revision, std::regex{"auv1: (hop@[0-9a-f]{6}) is saved\n"}))
      << saved;
  core.reset();
  core = std::make_unique<Core>("saving.yaml", CLI_DIR "/core.json5");
  take();
  EXPECT_EQ(await("get hop", "poseidon: 1\ntree: hop\n"), text);
  EXPECT_EQ(done("get " + revision.str(1)), text);
  EXPECT_EQ(poseidon("get hop@")
                .second.find("poseidon: auv1: several revisions are 'hop@': " + revision.str(1)),
            0);
  EXPECT_EQ(done("start hop"), "auv1: hop started\n");

  EXPECT_TRUE(done("set hop 1 speed=2").starts_with("auv1: hop is at revision 2"));
  EXPECT_NE(done("save " + file).find("it is flying with edits"), std::string::npos);
  EXPECT_EQ(done("get hop").find(text + "poseidon: this file is without the edits"), 0);
  EXPECT_EQ(poseidon("save " CLI_DIR).second, "poseidon: cannot read " CLI_DIR "\n");
  EXPECT_EQ(poseidon("save " CLI_DIR "/nowhere.yaml").second,
            "poseidon: cannot read " CLI_DIR "/nowhere.yaml\n");
  EXPECT_EQ(poseidon("save " CLI_DIR "/trees/slip.yaml")
                .second.find("poseidon: auv1: refused, validation failed: "),
            0);
  EXPECT_EQ(poseidon("get slip").first, 1);
}

TEST_F(CliTest, PrintsNoControlCharacterOfWhatAnotherClientSaved) {
  await("state", "idle");
  std::filesystem::remove_all(CLI_DIR "/state/library");
  core.reset();
  core = std::make_unique<Core>("saving.yaml", CLI_DIR "/core.json5");
  take();
  const std::string file = CLI_DIR "/state/evil.yaml";
  std::ofstream{file} << R"(poseidon: 1
tree: Evil
interface:
  inputs:
    deep: { type: float, default: 1.0, description: "\x1b[2J \x9b2J \xb0 \xdb\nauv1: stopped" }
root: { type: LocalLoiter, ports: { center: { north: 1, east: 1 }, level: { depth: 1 }, radius: $deep } }
)";
  done("save " + file);
  const std::string nodes = done("nodes");
  EXPECT_NE(
      nodes.find("\n  input deep float = 1.0  \\x1b[2J \\x9b2J \u00b0 \u00db auv1: stopped\n"),
      std::string::npos)
      << nodes;
  EXPECT_EQ(done("get Evil").find('\x1b'), std::string::npos);
  EXPECT_EQ(poseidon("tree '\x1b[2J'").second.find('\x1b'), std::string::npos);
}

TEST_F(CliTest, ListsWhatANameMeansAndDeletesIt) {
  await("state", "idle");
  const std::string trees = CLI_DIR "/trees/gone";
  std::filesystem::remove_all(CLI_DIR "/state/names");
  std::filesystem::remove_all(trees);
  std::filesystem::create_directory(trees);
  setenv("POSEIDON_TREES", trees.c_str(), 1);
  const auto serve = [&] {
    core.reset();
    core = std::make_unique<Core>("saving.yaml", CLI_DIR "/core.json5");
    take();
  };
  const auto hop = [](int north) {
    return std::format(
        "poseidon: 1\ntree: hop\nroot: {{ type: LocalMoveToWaypoint, ports: {{ target: {{ north: "
        "{} }}, "
        "level: {{ depth: 0 }} }} }}\n",
        north);
  };
  std::ofstream{trees + "/hop.yaml"} << hop(4);
  std::ofstream{trees + "/again.txt"} << hop(9);
  serve();
  const std::string first = done("trees --all").substr(12, 10);
  EXPECT_TRUE(poseidon("delete hop").second.contains("'hop' has a hand-written file"));
  const std::string second = done("save " + trees + "/again.txt").substr(6, 10);
  done("set hop 1 speed=2");
  EXPECT_EQ(done("trees"), "2  mission  " + second + "  1 older\n");
  EXPECT_EQ(done("trees --all"), "2  mission  " + second + "  newest  edited\n1  mission  " +
                                     first + "  hand-written file\n");
  std::ofstream{trees + "/hop.yaml"} << hop(5);
  serve();
  std::filesystem::remove(trees + "/hop.yaml");
  serve();
  EXPECT_EQ(done("trees"),
            "3 more by hash only, as their names are gone: `poseidon trees --all`\n");
  EXPECT_EQ(poseidon("start hop").second,
            "poseidon: auv1: the name 'hop' is gone. `poseidon trees --all` lists its revisions: "
            "use name@hash\n");
  EXPECT_EQ(done("start " + second), "auv1: " + second + " started\n");
  EXPECT_EQ(poseidon("delete hop").second,
            "poseidon: auv1: refused, busy: 'hop' is flying: stop it first\n");
  done("stop");
  std::ofstream{trees + "/a trip.yaml"} << "root: { type: hop";
  serve();
  EXPECT_TRUE(poseidon("delete hop").second.contains("'a trip.yaml' was refused when the Core"));
  std::filesystem::remove(trees + "/a trip.yaml");
  serve();
  const std::string deleted = done("delete hop");
  EXPECT_LT(deleted.find("auv1: " + second), deleted.find("auv1: " + first)) << deleted;
  EXPECT_EQ(done("trees --all"), "");
  EXPECT_EQ(poseidon("delete hop").second,
            "poseidon: auv1: refused, not found: no saved tree has the name 'hop'. A delete "
            "takes a bare name\n");
  std::ofstream{trees + "/back.txt"} << done("get " + deleted.substr(deleted.find(first), 68));
  EXPECT_EQ(done("save " + trees + "/back.txt"), "auv1: " + first + " is saved\n");

  done("save " + trees + "/again.txt");
  done("start " + second);
  EXPECT_EQ(poseidon("clean").second,
            "poseidon: auv1: refused, busy: a mission or the fallback tree is flying: stop it "
            "first\n");
  done("stop");
  const std::string listed = done("clean");
  EXPECT_TRUE(listed.contains("\n" + first)) << listed;
  EXPECT_TRUE(listed.contains(" KiB  older\n")) << listed;
  EXPECT_FALSE(listed.contains(second)) << listed;
  EXPECT_TRUE(listed.ends_with("erases them for good\n")) << listed;
  EXPECT_EQ(done("clean"), listed);
  EXPECT_NE(poseidon("clean --all").first, 0);
  const std::string erased = done("clean --erase");
  EXPECT_TRUE(erased.contains("\n" + first)) << erased;
  EXPECT_TRUE(erased.ends_with(" erased\n")) << erased;
  EXPECT_EQ(done("clean --erase"), "auv1: nothing to erase: every revision is needed\n");
  EXPECT_TRUE(done("trees").contains(second));
  EXPECT_EQ(done("trees").find("older"), std::string::npos);
  EXPECT_EQ(done("start hop"), "auv1: hop started\n");
}

TEST_F(CliTest, StartsNoOlderRevisionOfAFileThatIsNoTree) {
  take();
  const std::string trees = CLI_DIR "/trees/typo";
  std::filesystem::remove_all(CLI_DIR "/state/names");
  std::filesystem::remove_all(trees);
  std::filesystem::create_directory(trees);
  setenv("POSEIDON_TREES", trees.c_str(), 1);
  const auto serve = [&](const std::string& file, const std::string& text) {
    std::filesystem::remove(trees + "/north.yaml");
    std::ofstream{trees + "/" + file} << text;
    core.reset();
    core = std::make_unique<Core>("saving.yaml", CLI_DIR "/core.json5");
    take();
  };
  const std::string root =
      ": { type: LocalMoveToWaypoint, ports: { target: { north: 4 }, level: { depth: 0 } } }\n";
  serve("north.yaml", "poseidon: 1\ntree: hop\nroot" + root);
  const std::string old = done("trees").substr(12, 10);
  serve("north.yaml", "poseidon: 1\ntree: hop\nroots" + root);
  const std::string refused = poseidon("start hop").second;
  EXPECT_EQ(refused.find("poseidon: auv1: refused, validation failed: "), 0) << refused;
  EXPECT_NE(refused.find("roots"), std::string::npos) << refused;
  EXPECT_EQ(poseidon("get hop").first, 1);
  std::ofstream{trees + "/save.txt"} << "poseidon: 1\ntree: hop\nroot" + root;
  EXPECT_EQ(done("save " + trees + "/save.txt"), "auv1: " + old + " is saved\n");
  EXPECT_EQ(poseidon("get hop").first, 0);
  serve("north.yaml", "poseidon: 1\ntree: hop\nrooot" + root);
  EXPECT_EQ(poseidon("start hop").first, 1);
  std::ofstream{trees + "/a-copy.yaml"} << "poseidon: 1\ntree: hop\nroots" + root;
  serve("north.yaml", "poseidon: 1\ntree: hop\nroot" + root);
  EXPECT_EQ(poseidon("get hop").first, 0);
  std::filesystem::remove(trees + "/a-copy.yaml");
  serve("hop.yaml", "tree: { hop");
  EXPECT_EQ(poseidon("start hop").first, 1);
  EXPECT_EQ(done("start " + old), "auv1: " + old + " started\n");
}

TEST_F(CliTest, SaysWhatItCannotDo) {
  take();
  EXPECT_TRUE(done("--help").starts_with("usage: poseidon"));
  for (const char* wrong :
       {"", "fly", "start", "stop now", "start hop --now", "set demo 5", "pass"}) {
    const auto [code, printed] = poseidon(wrong);
    EXPECT_EQ(code, 2) << wrong;
    EXPECT_EQ(printed.find("usage: poseidon"), 0);
    EXPECT_NE(printed.find("\n  start <tree> [input=value]... [--watch]\n" + std::string(26, ' ') +
                           "starts a saved tree"),
              std::string::npos);
    EXPECT_NE(printed.find("\n  set <mission> <node> <port=value>...\n" + std::string(26, ' ') +
                           "binds ports"),
              std::string::npos);
  }
  const std::array<std::pair<const char*, const char*>, 33> refused{{
      {"set hop 1 speed=-3",
       "poseidon: auv1: refused, validation failed: node 1 (LocalMoveToWaypoint): port "
       "'speed' must be a number above zero"},
      {"set hop 1 'level={depth: -1}'",
       "poseidon: auv1: refused, validation failed: node 1 (LocalMoveToWaypoint): "
       "port 'level' must be a 'depth' of 0 or more"},
      {"set hop 1 'target={north: 1, depth: 5}'",
       "poseidon: auv1: port 'target' holds a field 'depth', not one of marine.LocalPosition2D: "
       "north, "
       "east"},
      {"set hop 1 target=[30,20]",
       "poseidon: auv1: port 'target' holds a list, not the marine.LocalPosition2D wanted"},
      {"set hop 1 speed=.nan", "poseidon: auv1: refused, validation failed: "},
      {"set hop 1 speed=.inf", "poseidon: auv1: refused, validation failed: "},
      {"set hop 1 speed=fast", "poseidon: auv1: port 'speed' holds \"fast\", not the float wanted"},
      {"set hop 1 sped=2",
       "poseidon: auv1: 'LocalMoveToWaypoint' has no port 'sped'. `poseidon nodes`"},
      {"set hop 1 sped",
       "poseidon: auv1: 'LocalMoveToWaypoint' has no port 'sped'. `poseidon nodes`"},
      {"set hop 1 target={north: 60}", "poseidon: auv1: port 'target' is no value: "},
      {"set hop 1 'target={north: 1}' 'target={east: 2}'",
       "poseidon: auv1: port 'target' is given twice"},
      {"insert demo 4 end LocalMoveToWaypoint 'target={north: 1}' 'target={east: 2}'",
       "poseidon: auv1: port 'target' is given twice"},
      {"set slip 1 'target={north: 4}'",
       "poseidon: auv1: port 'target' is not set on this node, so there are no other fields to "
       "keep. "
       "Write every field of marine.LocalPosition2D: north, east\n"},
      {"set demo 5 'target=$nav.position' && " POSEIDON " set demo 5 'target={north: 4}'",
       "auv1: demo is at revision 2\n5 LocalMoveToWaypoint level={depth: 5.0, altitude: ~} "
       "speed=1.5 "
       "target=$nav.position\n"
       "poseidon: auv1: port 'target' is bound to $nav.position, so there are no other fields to "
       "keep. "
       "Write every field of marine.LocalPosition2D: north, east\n"},
      {"set hop 1 'target={north: 1, up: 2}'",
       "poseidon: auv1: port 'target' holds a field 'up', not one of marine.LocalPosition2D: "
       "north, "
       "east"},
      {"set hop 9 speed=2", "poseidon: auv1: 'hop' has no node 9. `poseidon tree` has them"},
      {"insert demo 4 end Within 'band={hi: 2}'",
       "poseidon: auv1: port 'band' holds a field 'hi', not one of example.Band: low, high"},
      {"insert demo 4 end GlobalMoveToWaypoint 'level={depth: 0}' 'target={latitude: 41.5}'",
       "poseidon: auv1: port 'target' field 'longitude' is required"},
      {"insert demo 4 end Within 'band={low: [}'", "poseidon: auv1: port 'band' is no value: "},
      {"insert demo 4 end Whitin value=1",
       "poseidon: auv1: no node type 'Whitin'. `poseidon nodes`"},
      {"insert hop 1 edn Loiter", "poseidon: 'edn' is not a position"},
      {"tree nowhere", "poseidon: auv1: no saved tree is 'nowhere'"},
      {"remove hop one", "poseidon: auv1: refused, invalid argument: remove: no such node"},
      {"pass me", "poseidon: auv1: refused, permission denied: 'me' is not listed as an operator"},
      {"start nowhere", "poseidon: auv1: no saved tree is 'nowhere'"},
      {"start LoiterFor",
       "poseidon: auv1: refused, validation failed: input 'center' is required: it holds "},
      {"start LoiterFor center=~",
       "poseidon: auv1: refused, validation failed: input 'center' is required: it holds "},
      {"start LoiterFor seconds=soon",
       "poseidon: auv1: input 'seconds' holds \"soon\", not the float wanted"},
      {"start LoiterFor 'center=$nav.position'",
       "poseidon: auv1: input 'center' takes a value at a start, not a key"},
      {"start LoiterFor second=1",
       "poseidon: auv1: 'LoiterFor' has no input 'second', only: center, level, radius, seconds\n"},
      {"start hop now", "poseidon: auv1: 'now' is no argument: input=value"},
      {"start hop speed=2", "poseidon: auv1: 'hop' has no input 'speed', and takes none\n"},
      {"--core auv2 trees", "poseidon: no Core is 'auv2'. There is auv1 (5b0c7a2e-"},
  }};
  for (const auto& [arguments, why] : refused) {
    const auto [code, printed] = poseidon(arguments);
    EXPECT_EQ(code, 1) << arguments;
    EXPECT_EQ(printed.find(why), 0) << printed;
  }
  const std::string unquoted = poseidon("start LoiterFor center={north: 30}").second;
  EXPECT_TRUE(unquoted.contains("Quote the whole of it for the shell: 'center={x: 60}'"))
      << unquoted;
  EXPECT_EQ(poseidon("start LoiterFor seconds:60").second,
            "poseidon: auv1: 'seconds:60' is no argument: input=value\n");
}

TEST_F(CliTest, WantsOneCoreNamedAmongSeveral) {
  take();
  const Core twin{"twin.yaml", CLI_DIR "/peer.json5"};
  const Core other{"other.yaml", CLI_DIR "/peer.json5"};
  await("--core " TWIN_A " state", "idle");
  await("--core " TWIN_B " state", "idle");
  await("--core auv1 state", "idle");
  for (const char* several : {"trees", "--core auv2 stop"}) {
    const auto [code, printed] = poseidon(several);
    EXPECT_EQ(code, 1);
    EXPECT_TRUE(printed.starts_with("poseidon: several Cores answer. Choose one with --core"));
    for (const char* each : {" auv1 (5b0c7a2e-", " auv2 (" TWIN_A ")", " auv2 (" TWIN_B ")"}) {
      EXPECT_NE(printed.find(each), std::string::npos) << printed;
    }
  }
  take("--core " TWIN_A " ", "auv2");
  EXPECT_EQ(done("--core " TWIN_A " start hop"), "auv2: hop started\n");
  await("--core " TWIN_A " state", "hop succeeded");
  EXPECT_EQ(done("--core " TWIN_B " state"), "idle, 0 faults\n");
  EXPECT_EQ(done("--core auv1 state"), "idle, 0 faults\ncontrol is with station-a\n");
  EXPECT_EQ(poseidon("--core " TWIN_A " start nowhere").second,
            "poseidon: auv2: no saved tree is 'nowhere'. `poseidon trees` lists them\n");
  EXPECT_EQ(poseidon("--core " TWIN_B " start hop")
                .second.find("poseidon: auv2: refused, permission denied: "),
            0);
}

TEST_F(CliTest, ReachesEachCoreWhenTheOtherIsDown) {
  const Core second{"twin.yaml", CLI_DIR "/second.json5"};
  setenv("ZENOH_CONFIG", CLI_DIR "/team.json5", 1);
  await("--core auv1 state", "idle");
  await("--core auv2 state", "idle");
  const std::string first = "auv1  5b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50  core ";
  const std::string missing =
      "\nposeidon: Cores that answered: 1 of the 2 $ZENOH_CONFIG lists. A command waits longer for "
      "the one that --core names\n";
  const std::string both = done("cores");
  EXPECT_NE(both.find(first), std::string::npos) << both;
  EXPECT_NE(both.find("auv2  " TWIN_A "  core "), std::string::npos) << both;
  EXPECT_EQ(both.find("poseidon: "), std::string::npos) << both;

  core->freeze();
  const std::string one = done("cores");
  EXPECT_TRUE(one.starts_with("auv2  " TWIN_A "  core ")) << one;
  EXPECT_TRUE(one.ends_with(missing)) << one;
  const auto asked = std::chrono::steady_clock::now();
  EXPECT_EQ(done("--core auv2 state"), "idle, 0 faults\n");
  EXPECT_LT(std::chrono::steady_clock::now() - asked, std::chrono::seconds{7});
  kill(core->pid, SIGCONT);
  await("--core auv1 state", "idle");

  core.reset();
  take("--core auv2 ", "auv2");
  EXPECT_EQ(done("--core auv2 start hop"), "auv2: hop started\n");
  await("--core auv2 state", "hop succeeded");
  EXPECT_TRUE(poseidon("--core auv1 state").second.starts_with("poseidon: no Core is 'auv1'"));
  const auto [code, printed] = poseidon("stop");
  EXPECT_EQ(code, 1);
  EXPECT_TRUE(printed.ends_with(
      std::string{
          "poseidon: $ZENOH_CONFIG lists several Cores. Choose one with --core. Only auv2 (" TWIN_A
          ") answers\n"} +
      kNotSent))
      << printed;
}

TEST_F(CliTest, SaysThatItKeepsTryingAStopThatGetsNoAnswer) {
  await("state", "idle");
  setenv("ZENOH_CONFIG", CLI_DIR "/stopless.json5", 1);
  const auto [code, printed] = poseidon("--core auv1 stop");
  EXPECT_EQ(code, 1);
  EXPECT_TRUE(printed.starts_with(std::string{kWaiting} + "poseidon: auv1: no Core answers on "))
      << printed;
  EXPECT_TRUE(
      printed.ends_with("\nposeidon: the stop is not confirmed. The robot may still be flying: "
                        "`poseidon --core auv1 watch` shows it. If that gets no answer, stop it at "
                        "its platform\n"))
      << printed;
}

TEST_F(CliTest, StopsARobotThatWakesWhileTheStopIsTried) {
  take();
  done("start demo");
  core->freeze();
  auto stop = std::async(std::launch::async, poseidon, "stop");
  std::this_thread::sleep_for(std::chrono::seconds{4});
  kill(core->pid, SIGCONT);
  EXPECT_EQ(stop.get(), std::pair(0, std::string{kWaiting} + "auv1: stopped\n"));
  await("state", "demo stopped");
}

TEST_F(CliTest, HoldsOnToARequestWhileTheLinkIsGone) {
  namespace msg = poseidon::triton::v1;
  await("state", "idle");
  const poseidon::triton::Client client{""};
  const std::string key = poseidon::triton::key_prefix(client.cores().at(0)) + "execution/stop";
  const auto send = [&](bool hold_on) {
    return client.call<msg::StopMissionReply>(key, msg::StopMissionRequest{},
                                              poseidon::triton::kCommand, hold_on);
  };
  core.reset();
  EXPECT_THROW(static_cast<void>(send(false)), std::runtime_error);
  auto held = std::async(std::launch::async, send, true);
  std::this_thread::sleep_for(std::chrono::seconds{3});
  core = std::make_unique<Core>("platform.yaml", CLI_DIR "/core.json5");
  EXPECT_EQ(held.get().header().code(), msg::RESULT_CODE_OK);
}

TEST_F(CliTest, StopsWhateverTheSecretIs) {
  await("state", "idle");
  setenv("POSEIDON_SECRET", "misspelt", 1);
  EXPECT_EQ(poseidon("take").first, 1);
  const auto [code, printed] = poseidon("stop");
  unsetenv("POSEIDON_SECRET");
  EXPECT_EQ(code, 0) << printed;
  EXPECT_TRUE(printed.ends_with("auv1: nothing is running\n")) << printed;
}

TEST_F(CliTest, StopsWhereNothingCanBeSigned) {
  await("state", "idle");
  const std::string conf = testing::TempDir() + "fips.cnf";
  std::ofstream{conf} << "openssl_conf = o\n[o]\nalg_section = a\n[a]\n"
                         "default_properties = fips=yes\n";
  setenv("OPENSSL_CONF", conf.c_str(), 1);
  setenv("POSEIDON_SECRET", ("secret-" + std::string(64, 'a')).c_str(), 1);
  const auto [refused, why] = poseidon("take");
  const auto [code, printed] = poseidon("stop");
  unsetenv("POSEIDON_SECRET");
  unsetenv("OPENSSL_CONF");
  EXPECT_EQ(refused, 1);
  EXPECT_TRUE(why.contains("OpenSSL has no Ed25519 here")) << why;
  EXPECT_EQ(code, 0) << printed;
  EXPECT_TRUE(printed.ends_with("auv1: nothing is running\n")) << printed;
}

TEST_F(CliTest, SaysSoonThatAStopIsNotConfirmed) {
  await("state", "idle");
  core->freeze();
  const auto asked = std::chrono::steady_clock::now();
  const auto [code, printed] = poseidon("stop");
  const auto took = std::chrono::steady_clock::now() - asked;
  kill(core->pid, SIGCONT);
  EXPECT_EQ(code, 1);
  EXPECT_EQ(printed, std::string{kWaiting} +
                         "poseidon: no Core answers at tcp/127.0.0.1:17448. It may have ended: its "
                         "log says why\n" +
                         kNotSent);
  EXPECT_LT(took, std::chrono::seconds{15});
  await("state", "idle");
}

TEST_F(CliTest, WaitsForTheCoreItNames) {
  take();
  setenv("ZENOH_CONFIG", CLI_DIR "/team.json5", 1);
  auto late = std::async(std::launch::async, poseidon, "--core auv2 state");
  std::this_thread::sleep_for(std::chrono::seconds{2});
  const Core second{"twin.yaml", CLI_DIR "/second.json5"};
  EXPECT_EQ(late.get().second, "idle, 0 faults\n");
}

TEST_F(CliTest, FollowsACoreThatRestartsAndLeavesOneThatWentSilent) {
  auto watcher = std::async(std::launch::async, poseidon, "watch & sleep 10; kill $!; wait $!");
  std::this_thread::sleep_for(std::chrono::seconds{2});
  core.reset();
  setenv("POSEIDON_TREES", CLI_DIR "/trees/few", 1);
  core = std::make_unique<Core>("platform.yaml", CLI_DIR "/core.json5");
  std::this_thread::sleep_for(std::chrono::seconds{4});
  take();
  await("start slow", "auv1: slow started");
  const std::string watched = watcher.get().second;
  EXPECT_LT(watched.find("the Core restarted\nidle, 0 faults\n"),
            watched.find("mission slow running (command)\n"))
      << watched;
  EXPECT_EQ(watched.find("missed"), std::string::npos) << watched;

  watcher = std::async(std::launch::async, poseidon, "start slow --watch");
  std::this_thread::sleep_for(std::chrono::seconds{2});
  core->freeze();
  const auto [code, printed] = watcher.get();
  kill(core->pid, SIGCONT);
  EXPECT_EQ(code, 1);
  EXPECT_EQ(printed, "auv1: slow is already running\nposeidon: auv1: the Core went silent\n");
  await("state", "slow running");
  EXPECT_TRUE(done("state").ends_with("\nits role is scout\ncontrol is with station-a\n"));
}

TEST_F(CliTest, SaysWhyTheCoreStayedIdleAfterARestart) {
  await("state", "idle");
  core.reset();
  std::ofstream{CLI_DIR "/state/interrupted"} << "3 slow fallback\n"
                                              << poseidon::Sighting::now().text() << '\n';
  core = std::make_unique<Core>("saving.yaml", CLI_DIR "/core.json5");
  await("state",
        "idle, 1 faults\na restart of the Core interrupted mission 'slow': that is restart 4 in a "
        "row, with less than an hour up between them. The Core stays idle. ");
  take();
  done("start hop");
  EXPECT_EQ(done("state").find("interrupted"), std::string::npos);
}

TEST(Cli, SaysThatNoCoreAnswers) {
  setenv("POSEIDON_AS", "station-a", 1);
  setenv("ZENOH_CONFIG", CLI_DIR "/core.json5", 1);
  EXPECT_EQ(CliTest::poseidon("trees").second,
            "poseidon: no Core answers. It may have ended: its log says why\n");
  setenv("ZENOH_CONFIG", CLI_DIR "/client.json5", 1);
  EXPECT_EQ(CliTest::poseidon("trees").second,
            "poseidon: no Core answers at tcp/127.0.0.1:17448. It may have ended: its log says "
            "why\n");
  setenv("ZENOH_CONFIG", CLI_DIR "/team.json5", 1);
  EXPECT_EQ(CliTest::poseidon("trees").second,
            "poseidon: no Core answers at tcp/127.0.0.1:17448,tcp/127.0.0.1:17449. It may have "
            "ended: its log says why\n");
  setenv("ZENOH_CONFIG", CLI_DIR "/ipv6.json5", 1);
  EXPECT_EQ(poseidon::triton::no_core_answers(),
            "no Core answers at tcp/[::1]:17448. It may have ended: its log says why");
  for (const char* bad : {CLI_DIR "/nowhere.json5", CLI_DIR "/trees/hop.yaml"}) {
    setenv("ZENOH_CONFIG", bad, 1);
    EXPECT_EQ(CliTest::poseidon("trees").second,
              std::string{"poseidon: $ZENOH_CONFIG names '"} + bad +
                  "', which is missing or not a valid Zenoh configuration\n");
  }
}
}  // namespace
