// A second process: this test starts the Core as a child, and is a client of its API on Zenoh.
#include <gtest/gtest.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/triton/client.hpp"

namespace {
namespace msg = poseidon::triton::v1;
using poseidon::triton::Answer;
using poseidon::triton::Client;
using namespace std::chrono_literals;

const std::string kPrefix = "poseidon/0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41/v1/";

// The Core as a child process, for as long as this lives.
struct Core {
  Core() {
    std::string core = CORE;
    std::string platform = API_DIR "/platform.yaml";
    std::array<char*, 3> args{core.data(), platform.data(), nullptr};
    setenv("POSEIDON_PLUGINS", PLUGINS, 1);
    setenv("POSEIDON_TREES", API_DIR "/trees", 1);
    setenv("ZENOH_CONFIG", API_DIR "/core.json5", 1);
    EXPECT_EQ(posix_spawn(&pid, CORE, nullptr, nullptr, args.data(), environ), 0);
    setenv("ZENOH_CONFIG", API_DIR "/client.json5", 1);  // from here on, for the client
  }
  Core(const Core&) = delete;
  Core& operator=(const Core&) = delete;
  Core(Core&&) = delete;
  Core& operator=(Core&&) = delete;
  // The Core ends cleanly on SIGTERM, which is how a container is stopped.
  ~Core() {
    int status = -1;
    if (pid > 0) {  // 0 would signal this process and its whole group
      kill(pid, SIGTERM);
      waitpid(pid, &status, 0);
    }
    EXPECT_EQ(status, 0);
  }
  pid_t pid = 0;
};

struct ApiTest : testing::Test {
  // The Core answers once it has declared its last operation.
  ApiTest() {
    for (int tries = 0; tries < 50 && query("execution/state", "").empty(); ++tries) {
      std::this_thread::sleep_for(100ms);
    }
  }

  // The Core's reply to one request.
  template <class Reply, class Request = msg::GetIdentityRequest>
  Reply ask(const std::string& operation, const Request& request = {}) {
    return client.call<Reply>(kPrefix + operation, request, 2s);
  }
  // Every answer to a payload, which need not be a request.
  [[nodiscard]] std::vector<Answer> query(const std::string& operation,
                                          const std::string& payload) const {
    return client.get(kPrefix + operation, payload, 2s);
  }
  msg::StartMissionReply start(std::uint32_t library_id) {
    msg::StartMissionRequest request;
    request.set_library_id(library_id);
    return ask<msg::StartMissionReply>("execution/start", request);
  }
  std::uint32_t library_id(const std::string& name) {
    const auto listed = ask<msg::ListSavedTreesReply>("library/list");
    for (const msg::SavedTree& tree : listed.trees()) {
      if (tree.name() == name) {
        return tree.library_id();
      }
    }
    return 0;
  }

  // Reads the next message of a subscription, for up to 30 seconds.
  template <class Message>
  static Message next(const auto& subscriber) {
    Message message;
    for (int tries = 0; tries < 3000; ++tries) {
      const auto got = subscriber.handler().try_recv();
      if (const auto* sample = std::get_if<zenoh::Sample>(&got)) {
        EXPECT_TRUE(message.ParseFromString(sample->get_payload().as_string()));
        return message;
      }
      std::this_thread::sleep_for(10ms);
    }
    ADD_FAILURE() << "nothing was published";
    return message;
  }
  // Follows the change events up to the next change of the mission, and returns that. No
  // sequence number may be missing. `statuses` holds the node statuses seen on the way.
  msg::MissionChanged watch() {
    statuses.clear();
    for (;;) {
      while (at == batch.events_size()) {
        batch = next<msg::ChangeEventBatch>(events);
        EXPECT_EQ(batch.first_sequence(), sequence + 1);
        sequence += batch.events_size();
        at = 0;
        if (batch.events_size() == 0) {
          return {};
        }
      }
      const msg::ChangeEvent& event = batch.events(at++);
      if (event.has_mission()) {
        return event.mission();
      }
      if (event.has_node_status()) {
        statuses.push_back(event.node_status());
      }
    }
  }
  // Reads summaries until one fits.
  [[nodiscard]] msg::Summary summary_where(
      const std::function<bool(const msg::Summary&)>& fits) const {
    for (int tries = 0; tries < 100; ++tries) {
      const auto summary = next<msg::Summary>(summaries);
      if (fits(summary)) {
        return summary;
      }
    }
    ADD_FAILURE() << "no summary fits";
    return {};
  }

  Core core;
  Client client;
  Client::Feed events = client.subscribe(kPrefix + "status/events");
  Client::Feed summaries = client.subscribe(kPrefix + "status/summary");
  msg::ChangeEventBatch batch;
  int at = 0;                  // the next event of `batch` to read
  std::uint64_t sequence = 0;  // of the last event received
  std::vector<msg::NodeStatusChanged> statuses;
};

TEST_F(ApiTest, ListsWhoItIsAndWhatItCanDo) {
  const auto identity = ask<msg::GetIdentityReply>("catalog/identity");
  EXPECT_EQ(identity.header().code(), msg::RESULT_CODE_OK);
  EXPECT_EQ(identity.participant_id().size(), 16);
  EXPECT_EQ(identity.participant_id().substr(0, 2), "\x0d\x9e");
  EXPECT_EQ(identity.participant_name(), "auv1");
  EXPECT_GT(identity.boot(), 0);

  const auto catalog = ask<msg::ListNodesReply>("catalog/nodes");
  std::map<std::string, msg::NodeManifest> nodes;
  for (const msg::NodeManifest& node : catalog.nodes()) {
    nodes[node.type()] = node;
  }
  EXPECT_EQ(nodes["Sequence"].kind(), msg::NODE_KIND_COMPOSITE);
  EXPECT_EQ(nodes["Timeout"].kind(), msg::NODE_KIND_DECORATOR);
  EXPECT_EQ(nodes["PlatformReady"].kind(), msg::NODE_KIND_CONDITION);
  const msg::NodeManifest& move = nodes["MoveToWaypoint"];
  EXPECT_EQ(move.kind(), msg::NODE_KIND_ACTION);
  EXPECT_FALSE(move.description().empty());
  ASSERT_GT(move.ports_size(), 0);
  EXPECT_EQ(move.ports(0).name(), "target");
  EXPECT_EQ(move.ports(0).direction(), msg::PORT_DIRECTION_INPUT);
  EXPECT_EQ(move.ports(0).type().kind(), msg::TYPE_KIND_LIST);
  EXPECT_EQ(move.ports(0).type().element().kind(), msg::TYPE_KIND_FLOAT);
  EXPECT_EQ(nodes["LoiterFor"].kind(),
            msg::NODE_KIND_SUBTREE);  // a saved subtree is a node type too
  EXPECT_EQ(nodes["LoiterFor"].ports_size(), 3);
  EXPECT_FALSE(nodes.contains("demo"));

  const auto listed = ask<msg::ListSavedTreesReply>("library/list");
  ASSERT_EQ(listed.trees_size(), 6);  // in name order
  EXPECT_EQ(listed.trees(0).name(), "DriftFor");
  EXPECT_EQ(listed.trees(0).kind(), msg::TREE_KIND_SUBTREE);
  EXPECT_EQ(listed.trees(3).name(), "demo");
  EXPECT_EQ(listed.trees(3).kind(), msg::TREE_KIND_MISSION);
  EXPECT_EQ(listed.trees(3).library_id(), 4);
}

TEST_F(ApiTest, RefusesWhatItCannotDo) {
  // A request needs its header, and its payload must be the request.
  msg::GetIdentityReply bare;
  ASSERT_TRUE(bare.ParseFromString(query("catalog/identity", "").at(0).payload));
  EXPECT_EQ(bare.header().code(), msg::RESULT_CODE_INVALID_ARGUMENT);
  EXPECT_TRUE(bare.participant_name().empty());
  const std::vector<Answer> unread = query("execution/stop", "\xff\xff\xff");
  ASSERT_EQ(unread.size(), 1);
  EXPECT_FALSE(unread[0].ok);
  EXPECT_EQ(unread[0].encoding, "text/plain");
  EXPECT_THROW(ask<msg::StopMissionReply>("catalog/none"), std::runtime_error);  // nobody answers
  // A query for every Core is answered on this Core's own key, not on the wildcard.
  const auto everyone = client.get("poseidon/*/v1/catalog/identity", "", 2s, true);
  ASSERT_EQ(everyone.size(), 1);
  EXPECT_EQ(everyone[0].key, kPrefix + "catalog/identity");
  ASSERT_EQ(client.cores().size(), 1);  // discovery finds it, and the prefix of its keys
  EXPECT_EQ(poseidon::triton::key_prefix(client.cores().at(0)), kPrefix);

  EXPECT_EQ(start(99).header().code(), msg::RESULT_CODE_NOT_FOUND);
  EXPECT_EQ(start(0).header().code(), msg::RESULT_CODE_NOT_FOUND);
  EXPECT_EQ(start(library_id("LoiterFor")).header().code(), msg::RESULT_CODE_WRONG_KIND);
  const auto broken = start(library_id("broken"));
  EXPECT_EQ(broken.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_NE(broken.header().message().find("Nowhere"), std::string::npos);
  const auto idle = ask<msg::GetMissionStateReply>("execution/state");
  EXPECT_EQ(idle.summary().state(), msg::MISSION_STATE_IDLE);  // none of them started anything
  EXPECT_EQ(idle.summary().latest_sequence(), 0);
}

TEST_F(ApiTest, StartsAMissionAndWatchesItToItsEnd) {
  const std::uint32_t hop = library_id("hop");
  for (int flight = 0; flight < 2; ++flight) {  // the second flight starts from a clean slate
    const auto started = start(hop);
    EXPECT_EQ(started.header().code(), msg::RESULT_CODE_OK);
    EXPECT_EQ(started.outcome(), msg::OUTCOME_APPLIED);
    const msg::MissionChanged running = watch();
    EXPECT_EQ(running.state(), msg::MISSION_STATE_RUNNING);
    EXPECT_EQ(running.library_id(), hop);
    EXPECT_EQ(running.cause(), msg::MISSION_CAUSE_COMMAND);
    EXPECT_EQ(running.client_id(), client.header().client_id());
    EXPECT_TRUE(statuses.empty());  // nothing of the mission before comes after its end

    const msg::MissionChanged ended = watch();
    EXPECT_EQ(ended.state(), msg::MISSION_STATE_SUCCEEDED);
    EXPECT_EQ(ended.cause(), msg::MISSION_CAUSE_COMPLETED);
    ASSERT_GE(statuses.size(), 2);  // every node of the new tree reports from its first tick
    EXPECT_EQ(statuses.front().node(), 2);  // the behavior, then its parent. No node is 0
    EXPECT_EQ(statuses.back().node(), 1);
    EXPECT_EQ(statuses.back().status(), msg::NODE_STATUS_SUCCESS);
    const msg::Summary summary = summary_where(
        [this](const msg::Summary& last) { return last.latest_sequence() == sequence; });
    EXPECT_EQ(summary.state(), msg::MISSION_STATE_SUCCEEDED);
    EXPECT_EQ(summary.library_id(), hop);
  }
}

TEST_F(ApiTest, StopsAMissionAndRefusesASecondOne) {
  const std::uint32_t demo = library_id("demo");
  EXPECT_EQ(start(demo).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  const msg::Summary flying =
      summary_where([](const msg::Summary& last) { return last.active_node() != 0; });
  EXPECT_EQ(flying.state(), msg::MISSION_STATE_RUNNING);
  EXPECT_EQ(flying.active_node(), 4);  // the first MoveToWaypoint

  EXPECT_EQ(start(demo).outcome(), msg::OUTCOME_NO_EFFECT);
  const auto busy = start(library_id("hop"));
  EXPECT_EQ(busy.header().code(), msg::RESULT_CODE_BUSY);
  EXPECT_EQ(busy.active_library_id(), demo);

  const auto stopped = ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_EQ(stopped.outcome(), msg::OUTCOME_APPLIED);
  const msg::MissionChanged ended = watch();
  EXPECT_EQ(ended.state(), msg::MISSION_STATE_STOPPED);
  EXPECT_EQ(ended.cause(), msg::MISSION_CAUSE_COMMAND);
  EXPECT_EQ(ended.client_id(), client.header().client_id());
  const auto again = ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_EQ(again.outcome(), msg::OUTCOME_NO_EFFECT);
  const auto state = ask<msg::GetMissionStateReply>("execution/state");
  EXPECT_EQ(state.summary().state(), msg::MISSION_STATE_STOPPED);
  EXPECT_EQ(state.summary().active_node(), 0);                          // nothing runs
  EXPECT_EQ(start(library_id("hop")).outcome(), msg::OUTCOME_APPLIED);  // a stop frees the Core
}

TEST_F(ApiTest, ReportsAFailedMissionAndTheFallbackTree) {
  EXPECT_EQ(start(library_id("sink")).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  const msg::MissionChanged failed = watch();
  EXPECT_EQ(failed.state(), msg::MISSION_STATE_FAILED);
  EXPECT_EQ(failed.cause(), msg::MISSION_CAUSE_FAILED);
  EXPECT_EQ(watch().cause(), msg::MISSION_CAUSE_FALLBACK);
  const msg::Summary recovering =
      summary_where([](const msg::Summary& last) { return last.fallback_active(); });
  EXPECT_EQ(recovering.state(), msg::MISSION_STATE_FAILED);
  // The fallback tree does not block a start, and a stop ends it.
  const auto stopped = ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_EQ(stopped.outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(summary_where([](const msg::Summary& last) { return !last.fallback_active(); }).state(),
            msg::MISSION_STATE_FAILED);
}
}  // namespace
