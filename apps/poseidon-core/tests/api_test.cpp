// A second process: this test starts the Core as a child, and is a client of its API on Zenoh.
#include <gtest/gtest.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <latch>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/triton/client.hpp"

namespace {
namespace msg = poseidon::triton::v1;
using poseidon::triton::Client;
using namespace std::chrono_literals;

const std::string kPrefix = "poseidon/0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41/v1/";
// Who the site's authority file lists: two operators, of whom the second succeeds, and a
// supervisor.
const std::string kClient = "station-1";
const std::string kOther = "station-2";
const std::string kThird = "station-3";  // an operator who is not in the succession
const std::string kLead = "lead";

// The Core as a child process, for as long as this lives.
// Where a Core finds its files: `dir` holds its platform.yaml, core.json5 and trees.
struct Site {
  std::string dir = API_DIR;
  std::string plugins = PLUGINS;
  std::string platform = "platform.yaml";
};

struct Core {
  explicit Core(const Site& site) {
    const std::string& dir = site.dir;
    std::string core = CORE;
    std::string platform = dir + "/" + site.platform;
    std::array<char*, 3> args{core.data(), platform.data(), nullptr};
    setenv("POSEIDON_PLUGINS", site.plugins.c_str(), 1);
    setenv("POSEIDON_TREES", (dir + "/trees").c_str(), 1);
    setenv("ZENOH_CONFIG", (dir + "/core.json5").c_str(), 1);
    EXPECT_EQ(posix_spawn(&pid, CORE, nullptr, nullptr, args.data(), environ), 0);
    setenv("ZENOH_CONFIG", API_DIR "/client.json5", 1);  // from here on, for the client
  }
  Core(const Core&) = delete;
  Core& operator=(const Core&) = delete;
  Core(Core&&) = delete;
  Core& operator=(Core&&) = delete;
  // The Core ends cleanly on SIGTERM, which is how a container is stopped.
  ~Core() {
    if (pid > 0) {  // 0 would signal this process and its whole group
      kill(pid, SIGTERM);
      EXPECT_EQ(ended(), 0);
    }
  }
  // Waits for the Core to end, and returns how it did, as waitpid reports it.
  int ended() {
    int status = -1;
    waitpid(std::exchange(pid, 0), &status, 0);
    return status;
  }
  pid_t pid = 0;
};

struct ApiTest : testing::Test {
  // `holds`: the client has control from the start.
  explicit ApiTest(const Site& site = {}, bool holds = true) : core{site} {
    state_where([](const msg::Summary& /*any*/) { return true; });
    if (holds) {
      EXPECT_EQ(control(client).header().code(), msg::RESULT_CODE_OK);
    }
  }
  // The Core's summary once it answers and `met` holds for it, asked for fifteen seconds at most.
  msg::Summary state_where(const std::function<bool(const msg::Summary&)>& met) {
    const zenoh::KeyExpr last{kPrefix + "execution/state"};
    msg::GetMissionStateRequest request;
    request.mutable_header()->set_principal(client);
    request.mutable_header()->set_request_id(std::string(16, 's'));
    std::optional<msg::GetMissionStateReply> reply;
    for (int tries = 0; tries < 150 && !(reply && met(reply->summary())); ++tries) {
      std::this_thread::sleep_for(100ms);
      reply = query<msg::GetMissionStateReply>(last, request.SerializeAsString());
    }
    return reply ? reply->summary() : msg::Summary{};
  }
  using Feed = Client::Feed;
  [[nodiscard]] Feed subscribe(const std::string& suffix) const {
    return api.subscribe(kPrefix + suffix);
  }

  // The Core's reply to one request, each under a request ID of its own. `bare` leaves the header
  // empty.
  template <class Reply, class Request = msg::GetIdentityRequest>
  Reply ask(const std::string& operation, Request request = {}, bool bare = false) {
    if (!bare) {
      request.mutable_header()->set_principal(client);
      request.mutable_header()->set_request_id(std::format("{:016}", ++asked));
    }
    const auto reply =
        query<Reply>(zenoh::KeyExpr{kPrefix + operation}, request.SerializeAsString());
    EXPECT_TRUE(reply) << "no reply to " << operation;
    return reply.value_or(Reply{});
  }
  // The reply to a payload, or nothing if the Core sent none or an error.
  template <class Reply>
  std::optional<Reply> query(const zenoh::KeyExpr& operation, const std::string& payload) {
    const auto answers = api.get(std::string{operation.as_string_view()}, payload, 2s);
    Reply reply;
    if (!answers.empty() && !answers[0].ok) {
      refused_as = answers[0].encoding;
    }
    if (answers.empty() || !answers[0].ok || !reply.ParseFromString(answers[0].payload)) {
      return std::nullopt;
    }
    replied_on = answers[0].key;
    return reply;
  }
  // Sends a request as it is. Its reply is read later: an empty one, if it never comes.
  [[nodiscard]] auto send(const std::string& operation,
                          const google::protobuf::Message& request) const {
    zenoh::Session::GetOptions options;
    options.payload = request.SerializeAsString();
    return api.session().get(zenoh::KeyExpr{kPrefix + operation}, "",
                             zenoh::channels::FifoChannel{1}, std::move(options));
  }
  template <class Reply>
  static Reply received(const zenoh::channels::FifoHandler<zenoh::Reply>& replies) {
    const auto got = replies.recv();
    const auto* answer = std::get_if<zenoh::Reply>(&got);
    Reply reply;
    if (answer != nullptr && answer->is_ok()) {
      reply.ParseFromString(answer->get_ok().get_payload().as_string());
    }
    return reply;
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

  // A LocalMoveToWaypoint to a point this far north, as an edit sends it.
  static msg::NodeDefinition leg(double north) {
    msg::NodeDefinition node;
    node.set_type("LocalMoveToWaypoint");
    *node.add_ports() = target(north);
    *node.add_ports() = depth(0);
    return node;
  }
  static msg::PortBinding target(double north) {
    msg::PortBinding binding;
    binding.set_port("target");
    for (const double item : {north, 0.0}) {
      binding.mutable_literal()->mutable_struct_value()->add_items()->set_float_value(item);
    }
    return binding;
  }
  // A new value for one port of a node.
  static msg::EditOp set(const std::string& node, const msg::PortBinding& binding) {
    msg::EditOp change;
    change.mutable_set()->set_node(node);
    *change.mutable_set()->mutable_binding() = binding;
    return change;
  }
  static msg::PortBinding depth(double value) {
    msg::PortBinding binding;
    binding.set_port("level");
    binding.mutable_literal()->mutable_struct_value()->add_items()->set_float_value(value);
    return binding;
  }
  static msg::PortBinding speed(double value) {
    msg::PortBinding binding;
    binding.set_port("speed");
    binding.mutable_literal()->set_float_value(value);
    return binding;
  }
  // An edit made against the revision `base`.
  msg::EditTreeReply edit(std::uint32_t library_id, const std::vector<msg::EditOp>& ops,
                          std::uint32_t base) {
    msg::EditTreeRequest request;
    request.set_library_id(library_id);
    request.set_base_revision(base);
    request.mutable_ops()->Assign(ops.begin(), ops.end());
    return ask<msg::EditTreeReply>("tree/edit", request);
  }
  // Asks that `holder` holds control from now on.
  msg::SetControlReply control(const std::string& holder) {
    msg::SetControlRequest request;
    request.set_holder(holder);
    return ask<msg::SetControlReply>("authority/control", request);
  }
  // The mission as the Core has it: its revision, and the paths of the root's children in order.
  std::pair<std::uint32_t, std::vector<std::string>> tree(std::uint32_t library_id) {
    msg::GetTreeRequest request;
    request.set_library_id(library_id);
    const auto reply = ask<msg::GetTreeReply>("tree/get", request);
    EXPECT_EQ(reply.tree().library_id(), library_id);
    std::vector<std::string> children;
    for (const msg::NodeDefinition& child : reply.tree().root().children()) {
      children.push_back(child.path());
    }
    return {reply.tree().revision(), children};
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
  // sequence number may be missing. `statuses` holds the node statuses seen on the way, and
  // `handoffs` every change of control so far.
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
      } else if (event.has_control()) {
        handoffs.push_back(event.control());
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
  Client api;  // the library every client is built on
  Feed events = subscribe("status/events");
  Feed summaries = subscribe("status/summary");
  std::string client = kClient;  // the station that asks
  int asked = 0;                 // requests so far, which numbers the next one
  std::string replied_on;        // the key of the last reply
  std::string refused_as;        // the encoding of the last error reply
  msg::ChangeEventBatch batch;
  int at = 0;                  // the next event of `batch` to read
  std::uint64_t sequence = 0;  // of the last event received
  std::vector<msg::NodeStatusChanged> statuses;
  std::vector<msg::ControlChanged> handoffs;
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
  const msg::NodeManifest& move = nodes["LocalMoveToWaypoint"];
  EXPECT_EQ(move.kind(), msg::NODE_KIND_ACTION);
  EXPECT_FALSE(move.description().empty());
  ASSERT_GT(move.ports_size(), 0);
  EXPECT_EQ(move.ports(0).name(), "target");
  EXPECT_EQ(move.ports(0).direction(), msg::PORT_DIRECTION_INPUT);
  EXPECT_EQ(move.ports(0).type().kind(), msg::TYPE_KIND_STRUCT);
  EXPECT_EQ(move.ports(0).type().name(), "marine.LocalPosition2D");
  EXPECT_EQ(nodes["LoiterFor"].kind(),
            msg::NODE_KIND_SUBTREE);  // a saved subtree is a node type too
  EXPECT_EQ(nodes["LoiterFor"].ports_size(), 4);
  ASSERT_TRUE(nodes.contains("demo"));  // and so is a mission
  EXPECT_EQ(nodes["demo"].ports_size(), 0);

  const auto listed = ask<msg::ListSavedTreesReply>("library/list");
  ASSERT_EQ(listed.trees_size(), 9);
  EXPECT_EQ(listed.trees(0).name(), "DriftFor");
  EXPECT_EQ(listed.trees(0).kind(), msg::TREE_KIND_SUBTREE);
  EXPECT_EQ(listed.trees(3).name(), "demo");
  EXPECT_EQ(listed.trees(3).kind(), msg::TREE_KIND_MISSION);
  EXPECT_EQ(listed.trees(3).library_id(), 4);
}

TEST_F(ApiTest, RefusesWhatItCannotDo) {
  // A request needs its header, and its payload must be the request.
  const auto bare = ask<msg::GetIdentityReply>("catalog/identity", {}, true);
  EXPECT_EQ(bare.header().code(), msg::RESULT_CODE_INVALID_ARGUMENT);
  EXPECT_TRUE(bare.participant_name().empty());
  EXPECT_FALSE(
      query<msg::GetIdentityReply>(zenoh::KeyExpr{kPrefix + "catalog/identity"}, "\xff\xff\xff"));
  EXPECT_EQ(refused_as, "text/plain");
  // A query for every Core is answered on this Core's own key, not on the wildcard.
  EXPECT_TRUE(query<msg::GetIdentityReply>(zenoh::KeyExpr{"poseidon/*/v1/catalog/identity"}, ""));
  EXPECT_EQ(replied_on, kPrefix + "catalog/identity");
  ASSERT_EQ(api.cores().size(), 1);  // discovery finds it, and the prefix of its keys
  EXPECT_EQ(poseidon::triton::key_prefix(api.cores().at(0)), kPrefix);

  EXPECT_EQ(start(99).header().code(), msg::RESULT_CODE_NOT_FOUND);
  EXPECT_EQ(start(0).header().code(), msg::RESULT_CODE_NOT_FOUND);
  const auto lacking = start(library_id("LoiterFor"));
  EXPECT_EQ(lacking.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_EQ(
      lacking.header().message(),
      "input 'center' is required: it holds nothing, not the marine.LocalPosition2D wanted: its "
      "fields are north, east\ninput 'seconds' is required: it holds nothing, not the float "
      "wanted\n");
  const auto broken = start(library_id("broken"));
  EXPECT_EQ(broken.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_NE(broken.header().message().find("Nowhere"), std::string::npos);
  // None of them started anything: the one event is that this client took control.
  const auto idle = state_where([](const msg::Summary& now) { return now.latest_sequence() > 0; });
  EXPECT_EQ(idle.state(), msg::MISSION_STATE_IDLE);
  EXPECT_EQ(idle.latest_sequence(), 1);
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
    EXPECT_EQ(running.principal(), kClient);
    EXPECT_TRUE(statuses.empty());  // nothing of the mission before comes after its end

    const msg::MissionChanged ended = watch();
    EXPECT_EQ(ended.state(), msg::MISSION_STATE_SUCCEEDED);
    EXPECT_EQ(ended.cause(), msg::MISSION_CAUSE_COMPLETED);
    ASSERT_GE(statuses.size(), 2);  // every node of the new tree reports from its first tick
    EXPECT_EQ(statuses.front().node(), "2");  // the behavior, then its parent
    EXPECT_EQ(statuses.back().node(), "1");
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
      summary_where([](const msg::Summary& last) { return !last.active_node().empty(); });
  EXPECT_EQ(flying.state(), msg::MISSION_STATE_RUNNING);
  EXPECT_EQ(flying.active_node(), "4");  // the first LocalMoveToWaypoint

  EXPECT_EQ(start(demo).outcome(), msg::OUTCOME_NO_EFFECT);
  const auto busy = start(library_id("hop"));
  EXPECT_EQ(busy.header().code(), msg::RESULT_CODE_BUSY);
  EXPECT_EQ(busy.active_library_id(), demo);

  const auto stopped = ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_EQ(stopped.outcome(), msg::OUTCOME_APPLIED);
  const msg::MissionChanged ended = watch();
  EXPECT_EQ(ended.state(), msg::MISSION_STATE_STOPPED);
  EXPECT_EQ(ended.cause(), msg::MISSION_CAUSE_COMMAND);
  EXPECT_EQ(ended.principal(), kClient);
  const auto again = ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_EQ(again.outcome(), msg::OUTCOME_NO_EFFECT);
  const auto state = ask<msg::GetMissionStateReply>("execution/state");
  EXPECT_EQ(state.summary().state(), msg::MISSION_STATE_STOPPED);
  EXPECT_EQ(state.summary().active_node(), "");                         // nothing runs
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
  EXPECT_EQ(ask<msg::GetMissionStateReply>("execution/state").role(), "");
  // The fallback tree does not block a start, and a stop ends it.
  const auto stopped = ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_EQ(stopped.outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(summary_where([](const msg::Summary& last) { return !last.fallback_active(); }).state(),
            msg::MISSION_STATE_FAILED);
  EXPECT_FALSE(ask<msg::GetMissionStateReply>("execution/state").summary().fallback_active());
}

TEST_F(ApiTest, NoFallbackTreeFollowsAFailedMissionThatWantsNone) {
  EXPECT_EQ(start(library_id("sink-alone")).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  EXPECT_EQ(watch().cause(), msg::MISSION_CAUSE_FAILED);
  std::this_thread::sleep_for(500ms);
  const auto idle = ask<msg::GetMissionStateReply>("execution/state");
  EXPECT_EQ(idle.summary().state(), msg::MISSION_STATE_FAILED);
  EXPECT_FALSE(idle.summary().fallback_active());
  const auto stopped = ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_EQ(stopped.outcome(), msg::OUTCOME_NO_EFFECT);

  EXPECT_EQ(start(library_id("sink")).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_TRUE(summary_where([](const msg::Summary& last) {
                return last.fallback_active();
              }).fallback_active());
}

// The mission `route` is a Sequence, node 1, of two legs, nodes 2 and 3. The second is 500 m long.
TEST_F(ApiTest, ChangesAWaypointOfARunningMissionAndTheRestFliesOn) {
  const std::uint32_t route = library_id("route");
  EXPECT_EQ(tree(route), (std::pair{1U, std::vector<std::string>{"2", "3"}}));
  EXPECT_EQ(start(route).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  EXPECT_EQ(ask<msg::GetMissionStateReply>("execution/state").role(), "scout");

  msg::EditOp nearer;  // the leg ahead, while the first one is flown
  nearer.mutable_set()->set_node("3");
  *nearer.mutable_set()->mutable_binding() = target(14);
  const auto edited = edit(route, {nearer}, 1);
  EXPECT_EQ(edited.header().code(), msg::RESULT_CODE_OK) << edited.header().message();
  EXPECT_TRUE(edited.live());
  EXPECT_EQ(edited.revision(), 2);
  const msg::MissionChanged changed = watch();
  EXPECT_EQ(changed.state(), msg::MISSION_STATE_RUNNING);
  EXPECT_EQ(changed.cause(), msg::MISSION_CAUSE_EDITED);
  EXPECT_EQ(changed.revision(), 2);
  EXPECT_EQ(changed.principal(), kClient);
  for (const msg::NodeStatusChanged& status : statuses) {  // nothing was stopped for the edit
    EXPECT_EQ(status.status(), msg::NODE_STATUS_RUNNING) << status.node();
  }

  // The first leg and the Sequence kept their state: each ends once, and the second leg is short.
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_SUCCEEDED);
  std::vector<std::pair<std::string, msg::NodeStatus>> flown;
  flown.reserve(statuses.size());
  for (const msg::NodeStatusChanged& status : statuses) {
    flown.emplace_back(status.node(), status.status());
  }
  EXPECT_EQ(flown, (std::vector<std::pair<std::string, msg::NodeStatus>>{
                       {"2", msg::NODE_STATUS_SUCCESS},
                       {"3", msg::NODE_STATUS_RUNNING},
                       {"3", msg::NODE_STATUS_SUCCESS},
                       {"1", msg::NODE_STATUS_SUCCESS}}));
  EXPECT_EQ(ask<msg::GetMissionStateReply>("execution/state").summary().revision(), 2);
}

TEST_F(ApiTest, EditsAMissionInSmallStepsAndRefusesWhatDoesNotCompile) {
  const std::uint32_t route = library_id("route");
  msg::EditOp remove;
  remove.mutable_remove()->set_node("3");
  msg::EditOp insert;
  insert.mutable_insert()->set_parent("1");
  insert.mutable_insert()->set_position(0);
  msg::NodeDefinition& detour = *insert.mutable_insert()->mutable_node();
  detour.set_type("Sequence");
  *detour.add_children() = leg(5);
  // To replace a node is to remove it and insert another, in one request.
  const auto replaced = edit(route, {remove, insert}, 1);
  EXPECT_EQ(replaced.header().code(), msg::RESULT_CODE_OK) << replaced.header().message();
  EXPECT_FALSE(replaced.live());
  EXPECT_EQ(std::vector(replaced.assigned().begin(), replaced.assigned().end()),
            (std::vector<std::string>{"4", "5"}));  // new IDs. The old ones are as they were
  EXPECT_EQ(tree(route), (std::pair{2U, std::vector<std::string>{"4", "2"}}));
  // The same edit again from a client that read revision 1: it is not applied twice, and the
  // reply names the revision to read.
  const auto stale = edit(route, {insert}, 1);
  EXPECT_EQ(stale.header().code(), msg::RESULT_CODE_STALE_REVISION);
  EXPECT_EQ(stale.revision(), 2);
  EXPECT_EQ(stale.assigned_size(), 0);

  // All or nothing: a good op beside one that does not compile changes nothing.
  insert.mutable_insert()->mutable_node()->set_type("Nowhere");
  remove.mutable_remove()->set_node("2");
  const auto broken = edit(route, {remove, insert}, 2);
  EXPECT_EQ(broken.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_NE(broken.header().message().find("Nowhere"), std::string::npos);
  EXPECT_EQ(broken.assigned_size(), 0);
  remove.mutable_remove()->set_node("1");  // the root stays
  EXPECT_EQ(edit(route, {remove}, 2).header().code(), msg::RESULT_CODE_INVALID_ARGUMENT);
  msg::EditOp lost;
  lost.mutable_set()->set_node("3");  // removed above
  *lost.mutable_set()->mutable_binding() = target(1);
  EXPECT_EQ(edit(route, {lost}, 2).header().code(), msg::RESULT_CODE_INVALID_ARGUMENT);
  lost.mutable_set()->set_node("2");
  lost.mutable_set()->mutable_binding()->mutable_literal()->set_string_value("north");
  EXPECT_EQ(edit(route, {lost}, 2).header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  // Too many ops, and a tree too deep, are refused before they can hold up the tick.
  EXPECT_EQ(edit(route, std::vector<msg::EditOp>(257), 2).header().code(),
            msg::RESULT_CODE_INVALID_ARGUMENT);
  std::vector<msg::EditOp> deeper(2);  // the first chain's nodes would be 6 to 66
  for (msg::EditOp& chain : deeper) {
    chain.mutable_insert()->set_parent("1");
    msg::NodeDefinition* node = chain.mutable_insert()->mutable_node();
    for (int level = 0; level < 60; ++level) {
      node->set_type("Sequence");
      node = node->add_children();
    }
  }
  deeper[1].mutable_insert()->set_parent("65");  // its deepest Sequence
  const auto deep = edit(route, deeper, 2);
  EXPECT_EQ(deep.header().code(), msg::RESULT_CODE_INVALID_ARGUMENT);
  EXPECT_NE(deep.header().message().find("100 levels"), std::string::npos);
  EXPECT_EQ(edit(route, {}, 2).revision(), 2);  // nothing to do is no new revision
  EXPECT_EQ(edit(99, {}, 1).header().code(), msg::RESULT_CODE_NOT_FOUND);
  EXPECT_EQ(tree(route), (std::pair{2U, std::vector<std::string>{"4", "2"}}));

  // The edited mission is what a start flies: 5 m north, then the first leg.
  EXPECT_EQ(start(route).revision(), 2);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  EXPECT_EQ(summary_where([](const msg::Summary& last) {
              return !last.active_node().empty();
            }).active_node(),
            "5");
}

// `Within` is the example plugin's node, with a port of its struct `example.Band{low, high}`.
TEST_F(ApiTest, ListsItsTypesAndTakesAStructByItsFieldsInOrder) {
  const auto listed = ask<msg::ListTypesReply>("catalog/types");
  EXPECT_EQ(listed.header().code(), msg::RESULT_CODE_OK);
  EXPECT_NE(listed.type_table_hash(), 0);
  EXPECT_EQ(listed.type_table_hash(),
            ask<msg::GetIdentityReply>("catalog/identity").type_table_hash());
  const auto band = std::ranges::find(listed.types(), "example.Band", &msg::TypeDescriptor::name);
  ASSERT_NE(band, listed.types().end());
  EXPECT_EQ(band->kind(), msg::TYPE_KIND_STRUCT);
  ASSERT_EQ(band->fields_size(), 2);
  EXPECT_EQ(band->fields(1).name(), "high");
  EXPECT_EQ(band->fields(1).type().kind(), msg::TYPE_KIND_FLOAT);
  EXPECT_TRUE(band->fields(1).default_value().has_float_value());
  EXPECT_TRUE(std::ranges::is_sorted(listed.types(), {}, &msg::TypeDescriptor::name));

  // A band of which only `low` is sent, and as an int: `high` takes its default.
  const std::uint32_t route = library_id("route");
  msg::EditOp insert;
  insert.mutable_insert()->set_parent("1");
  msg::NodeDefinition& within = *insert.mutable_insert()->mutable_node();
  within.set_type("Within");
  msg::PortBinding& value = *within.add_ports();
  value.set_port("value");
  value.mutable_literal()->set_float_value(-1);
  msg::PortBinding& sent = *within.add_ports();
  sent.set_port("band");
  sent.mutable_literal()->mutable_struct_value()->add_items()->set_int_value(-2);
  const auto added = edit(route, {insert}, 1);
  ASSERT_EQ(added.header().code(), msg::RESULT_CODE_OK) << added.header().message();
  msg::GetTreeRequest request;
  request.set_library_id(route);
  const auto read = ask<msg::GetTreeReply>("tree/get", request);
  const msg::NodeDefinition& node = read.tree().root().children(0);
  const auto kept = std::ranges::find(node.ports(), "band", &msg::PortBinding::port);
  ASSERT_NE(kept, node.ports().end());
  ASSERT_EQ(kept->literal().struct_value().items_size(), 2);  // every field, in order, typed
  EXPECT_EQ(kept->literal().struct_value().items(0).float_value(), -2);
  EXPECT_EQ(kept->literal().struct_value().items(1).float_value(), 0);

  // What is not of the port's shape is refused in the port's words, and nothing changes.
  sent.mutable_literal()->mutable_struct_value()->add_items()->set_string_value("high");
  auto refused = edit(route, {insert}, 2);
  EXPECT_EQ(refused.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_NE(refused.header().message().find(
                "port 'band' field 'high' holds \"high\", not the float wanted"),
            std::string::npos)
      << refused.header().message();
  sent.mutable_literal()->mutable_list_value();
  refused = edit(route, {insert}, 2);
  EXPECT_EQ(refused.header().message(),
            "insert: port 'band' holds a list, not the example.Band wanted");
  EXPECT_EQ(refused.revision(), 2);
  // A literal for a port the node lacks cannot be read, whatever its shape: the compiler says so.
  sent.set_port("bend");
  refused = edit(route, {insert}, 2);
  EXPECT_NE(refused.header().message().find("(Within): no port 'bend'"), std::string::npos)
      << refused.header().message();
}

TEST_F(ApiTest, RefusesAStructWithoutAFieldThatIsRequired) {
  msg::EditOp insert;
  insert.mutable_insert()->set_parent("1");
  msg::NodeDefinition& leg = *insert.mutable_insert()->mutable_node();
  leg.set_type("GlobalMoveToWaypoint");
  *leg.add_ports() = depth(0);
  msg::PortBinding& sent = *leg.add_ports();
  sent.set_port("target");
  msg::ValueList& place = *sent.mutable_literal()->mutable_struct_value();
  place.add_items()->set_float_value(41.5);
  const std::uint32_t route = library_id("route");
  const auto refusal = [&] {
    const auto refused = edit(route, {insert}, 1);
    EXPECT_EQ(refused.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
    return refused.header().message();
  };
  constexpr std::string_view kWhy = "port 'target' field 'longitude' is required";
  EXPECT_TRUE(refusal().contains(kWhy)) << refusal();
  place.add_items();
  EXPECT_TRUE(refusal().contains(kWhy)) << refusal();
  place.mutable_items(1)->set_float_value(-71.3);
  EXPECT_EQ(edit(route, {insert}, 1).header().code(), msg::RESULT_CODE_OK);
}

// A value its port's check refuses never reaches the vehicle: the edit is refused whole, with the
// reason, and the mission flies on as it was.
TEST_F(ApiTest, RefusesABadValueInALiveEditAndTheMissionFliesOn) {
  const std::uint32_t route = library_id("route");
  EXPECT_EQ(start(route).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);

  const std::vector<std::pair<msg::PortBinding, std::string>> bad{
      {speed(-3), "node 3 (LocalMoveToWaypoint): port 'speed' must be a number above zero"},
      {speed(std::numeric_limits<double>::infinity()), "port 'speed' must be a number above zero"},
      {depth(-1), "port 'level' must be a 'depth' of 0 or more"}};
  for (const auto& [binding, why] : bad) {
    // Beside a good op, which is refused with it. Node 2 is the leg being flown.
    const auto refused =
        edit(route, {set("3", target(14)), set("2", binding), set("3", binding)}, 1);
    EXPECT_EQ(refused.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
    EXPECT_NE(refused.header().message().find(why), std::string::npos)
        << refused.header().message();
    EXPECT_FALSE(refused.live());
    EXPECT_EQ(refused.revision(), 1);
  }
  EXPECT_EQ(edit(route, {set("3", target(14))}, 1).revision(), 2);  // a good one, to end the flight
  EXPECT_EQ(watch().cause(), msg::MISSION_CAUSE_EDITED);  // the first change since the start
  for (const msg::NodeStatusChanged& status : statuses) {
    EXPECT_EQ(status.status(), msg::NODE_STATUS_RUNNING) << status.node();  // nothing stopped
  }
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_SUCCEEDED);
  EXPECT_EQ(ask<msg::GetMissionStateReply>("execution/state").summary().fault_count(), 0);
}

TEST_F(ApiTest, RefusesALiveEditThatLeavesAParallelTooFewChildrenAndTheMissionFliesOn) {
  const auto successes = [](std::int64_t count) {
    msg::PortBinding binding;
    binding.set_port("successes");
    binding.mutable_literal()->set_int_value(count);
    return binding;
  };
  const std::uint32_t route = library_id("route");
  EXPECT_EQ(start(route).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  msg::EditOp insert;  // behind the leg of 500 m: node 4, over nodes 5 and 6
  insert.mutable_insert()->set_parent("1");
  insert.mutable_insert()->set_position(2);
  msg::NodeDefinition& both = *insert.mutable_insert()->mutable_node();
  both.set_type("Parallel");
  *both.add_ports() = successes(2);
  *both.add_children() = leg(5);
  *both.add_children() = leg(6);
  EXPECT_TRUE(edit(route, {insert}, 1).live());
  EXPECT_EQ(watch().cause(), msg::MISSION_CAUSE_EDITED);

  msg::EditOp remove;
  remove.mutable_remove()->set_node("6");
  const std::vector<std::pair<msg::EditOp, std::string>> bad{
      {set("4", successes(3)), "node 4 (Parallel): port 'successes' is 3, with 2 children"},
      {remove, "node 4 (Parallel): port 'successes' is 2, with 1 children"}};
  for (const auto& [change, why] : bad) {
    const auto refused = edit(route, {change}, 2);
    EXPECT_EQ(refused.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
    EXPECT_NE(refused.header().message().find(why), std::string::npos)
        << refused.header().message();
    EXPECT_EQ(refused.revision(), 2);
  }
  // Both in one edit fit each other. It is the first change since the last good one.
  EXPECT_TRUE(edit(route, {remove, set("4", successes(1))}, 2).live());
  const msg::MissionChanged changed = watch();
  EXPECT_EQ(changed.cause(), msg::MISSION_CAUSE_EDITED);
  EXPECT_EQ(changed.revision(), 3);
  EXPECT_EQ(changed.state(), msg::MISSION_STATE_RUNNING);
}

// `LoiterFor` takes a place and a time. A live edit of it keeps both.
TEST_F(ApiTest, FliesAMissionWithTheArgumentsOfItsStart) {
  msg::StartMissionRequest request;
  request.set_library_id(library_id("LoiterFor"));
  const auto give = [&request](const msg::PortBinding& bound) {
    msg::PortValue& argument = *request.add_arguments();
    argument.set_port(bound.port() == "target" ? "center" : bound.port());
    *argument.mutable_value() = bound.literal();
  };
  give(target(0));
  give(depth(0));
  msg::PortBinding time = speed(2);
  time.set_port("seconds");
  give(time);
  const auto begun = ask<msg::StartMissionReply>("execution/start", request);
  EXPECT_EQ(begun.outcome(), msg::OUTCOME_APPLIED) << begun.header().message();
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  const auto flying = ask<msg::GetMissionStateReply>("execution/state");
  ASSERT_EQ(flying.arguments_size(), 3);
  EXPECT_EQ(flying.arguments(2).port(), "seconds");
  EXPECT_EQ(flying.arguments(2).value().float_value(), 2);

  // Refused, so the edit below flies on with the two seconds.
  msg::StartMissionRequest longer = request;
  longer.mutable_arguments(2)->mutable_value()->set_float_value(500);
  EXPECT_EQ(ask<msg::StartMissionReply>("execution/start", longer).header().code(),
            msg::RESULT_CODE_BUSY);
  msg::PortBinding radius = speed(5);
  radius.set_port("radius");
  const auto edited = edit(request.library_id(), {set("3", radius)}, 1);
  EXPECT_TRUE(edited.live()) << edited.header().message();
  EXPECT_EQ(watch().cause(), msg::MISSION_CAUSE_EDITED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_SUCCEEDED);  // after the two seconds
  EXPECT_EQ(ask<msg::GetMissionStateReply>("execution/state").arguments_size(), 3);
}

// `LoiterFor` is a saved subtree of three nodes. A client that got no reply asks again under the
// same request ID, and gets the first reply: the edit is not applied a second time.
TEST_F(ApiTest, InsertsASavedSubtreeLiveAndAnswersARepeatedEditFromMemory) {
  const std::uint32_t route = library_id("route");
  EXPECT_EQ(start(route).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  msg::EditOp insert;
  insert.mutable_insert()->set_parent("1");
  insert.mutable_insert()->set_position(9);
  msg::NodeDefinition& hold = *insert.mutable_insert()->mutable_node();
  hold.set_type("LoiterFor");
  *hold.add_ports() = target(0);
  hold.mutable_ports(0)->set_port("center");
  *hold.add_ports() = depth(0);
  const int first = asked;
  const auto incomplete = edit(route, {insert}, 1);
  EXPECT_EQ(incomplete.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_NE(incomplete.header().message().find("port 'seconds' is required"), std::string::npos);
  hold.add_ports()->set_port("seconds");
  hold.mutable_ports(2)->mutable_literal()->set_int_value(5);

  for (const bool again : {false, true}) {
    asked = first;  // so all three have one request ID. The refusal was not kept, the reply is
    const auto inserted = edit(route, {insert}, 1);
    EXPECT_EQ(inserted.header().code(), msg::RESULT_CODE_OK)
        << again << inserted.header().message();
    EXPECT_TRUE(inserted.live());
    EXPECT_EQ(inserted.revision(), 2);
    EXPECT_EQ(std::vector(inserted.assigned().begin(), inserted.assigned().end()),
              (std::vector<std::string>{"4"}));  // what is in it keeps its own
    EXPECT_EQ(tree(route), (std::pair{2U, std::vector<std::string>{"2", "3", "4"}}));
  }
  // Under a new request ID it is another edit, made against a revision that has gone by.
  EXPECT_EQ(edit(route, {insert}, 1).header().code(), msg::RESULT_CODE_STALE_REVISION);
  EXPECT_EQ(watch().cause(), msg::MISSION_CAUSE_EDITED);
}

// A client that was not there from the start, or has missed events, asks where the mission is. It
// then knows what a client knows that has read them all.
TEST_F(ApiTest, TellsAClientThatJoinsLateWhereEachNodeIs) {
  EXPECT_EQ(start(library_id("route")).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  const auto late = ask<msg::GetMissionStateReply>("execution/state");
  EXPECT_EQ(late.summary().latest_sequence(), sequence);
  std::map<std::string, msg::NodeStatus> told;
  for (const msg::NodeStatusChanged& node : late.nodes()) {
    told[node.node()] = node.status();
  }
  EXPECT_EQ(told, (std::map<std::string, msg::NodeStatus>{{"1", msg::NODE_STATUS_RUNNING},
                                                          {"2", msg::NODE_STATUS_RUNNING}}));
}

// A station that got no reply sends its request again. Meanwhile the supervisor has taken control,
// and keeps it.
TEST_F(ApiTest, ChangesControlOnceForARequestSentTwice) {
  const int first = asked;
  EXPECT_EQ(control(kClient).holder(), kClient);
  client = kLead;
  EXPECT_EQ(control(kLead).holder(), kLead);
  client = kClient;
  asked = first;                                  // so the next request has the ID of the first
  EXPECT_EQ(control(kClient).holder(), kClient);  // what the first was told
  EXPECT_EQ(ask<msg::GetMissionStateReply>("execution/state").summary().holder(), kLead);
  client = kLead;
  for (const int last = asked; const bool again : {false, true}) {  // it passes control on
    asked = last;
    EXPECT_EQ(control(kClient).header().code(), msg::RESULT_CODE_OK) << again;
  }
}

// What the Core says to a station that starts and edits: nothing, if it may.
struct AuthorityTest : ApiTest {
  explicit AuthorityTest(const std::string& platform = "platform.yaml", bool holds = false)
      : ApiTest{{.dir = API_DIR, .plugins = PLUGINS, .platform = platform}, holds} {}
  std::string denied(const std::string& name) {
    client = name;
    const auto started = start(route);
    msg::EditOp nearer = set("3", target(14));
    const auto edited = edit(route, {nearer}, 1);
    const bool refused = started.header().code() == msg::RESULT_CODE_PERMISSION_DENIED;
    EXPECT_EQ(edited.header().code() == msg::RESULT_CODE_PERMISSION_DENIED, refused);
    return refused ? started.header().message() : "";
  }
  // Asks as `name` that `holder` holds control.
  msg::ResultCode hand(std::string_view name, const std::string& holder) {
    client = name;
    return control(holder).header().code();
  }
  msg::Summary now() { return ask<msg::GetMissionStateReply>("execution/state").summary(); }
  // The next change of control, past all else.
  msg::ControlChanged handoff() {
    for (;;) {
      while (at < batch.events_size()) {
        if (const msg::ChangeEvent& event = batch.events(at++); event.has_control()) {
          return event.control();
        }
      }
      batch = next<msg::ChangeEventBatch>(events);
      at = 0;
      if (batch.events_size() == 0) {
        return {};
      }
    }
  }
  std::uint32_t route = library_id("route");
};

TEST_F(AuthorityTest, OneStationCommandsAndAnyoneStops) {
  EXPECT_EQ(now().lease(), msg::LEASE_UNHELD);
  EXPECT_EQ(denied(kClient), "nobody holds control of this Core: take it first");
  EXPECT_EQ(hand(kClient, kClient), msg::RESULT_CODE_OK);
  EXPECT_EQ(denied(kClient), "");
  EXPECT_EQ(watch().principal(), kClient);
  EXPECT_TRUE(
      denied(kOther).starts_with("'station-1' holds control of this Core. It can pass it on"));
  EXPECT_EQ(hand(kOther, kOther), msg::RESULT_CODE_PERMISSION_DENIED);
  EXPECT_EQ(hand(kOther, ""), msg::RESULT_CODE_PERMISSION_DENIED);
  EXPECT_EQ(now().holder(), kClient);

  // The supervisor takes control at any time. Whoever lost it still stops the vehicle, and so does
  // whoever the file does not list.
  EXPECT_EQ(hand(kLead, kLead), msg::RESULT_CODE_OK);
  EXPECT_NE(denied(kClient), "");
  for (const std::string& name : {kClient, std::string{"stranger"}, std::string{}}) {
    client = kLead;
    EXPECT_EQ(start(route).header().code(), msg::RESULT_CODE_OK);
    client = name;
    const auto stopped = ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
    EXPECT_EQ(stopped.outcome(), msg::OUTCOME_APPLIED) << name;
  }
  EXPECT_EQ(now().holder(), kLead);  // and a stop gives nobody control

  EXPECT_EQ(hand(kLead, kOther), msg::RESULT_CODE_OK);  // passed on
  EXPECT_EQ(hand(kOther, ""), msg::RESULT_CODE_OK);     // given up
  EXPECT_NE(denied(kOther), "");
  // Every watcher sees control change hands.
  at = batch.events_size();
  for (const auto& [holder, principal] :
       {std::pair{kLead, kLead}, {kOther, kLead}, {std::string{}, kOther}}) {
    const msg::ControlChanged seen = handoff();
    EXPECT_EQ(seen.holder(), holder);
    EXPECT_EQ(seen.principal(), principal);
    EXPECT_EQ(seen.lease(), holder.empty() ? msg::LEASE_UNHELD : msg::LEASE_HELD);
  }
}

TEST_F(AuthorityTest, WhoIsNotListedReadsAndNoMore) {
  for (const std::string& name : {std::string{"stranger"}, std::string{}}) {
    EXPECT_NE(denied(name).find("may read and stop only"), std::string::npos);
    EXPECT_EQ(hand(name, name.empty() ? kClient : name), msg::RESULT_CODE_PERMISSION_DENIED);
    EXPECT_EQ(ask<msg::ListNodesReply>("catalog/nodes").header().code(), msg::RESULT_CODE_OK);
  }
}

// Every watcher sees a name, so it is a short word. And no name, good or bad, holds up a stop.
TEST_F(AuthorityTest, ANameThatIsNoneStopsAndIsNotRepeated) {
  EXPECT_EQ(hand(kClient, kClient), msg::RESULT_CODE_OK);
  EXPECT_EQ(hand(kClient, "x\nauv1: stopped"), msg::RESULT_CODE_PERMISSION_DENIED);
  EXPECT_EQ(start(route).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  EXPECT_EQ(denied("x\nauv1: stopped").find("the principal of the request is not listed"), 0);
  ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  const msg::MissionChanged ended = watch();
  EXPECT_EQ(ended.state(), msg::MISSION_STATE_STOPPED);
  EXPECT_EQ(ended.principal(), "");
}

// A platform file that names no authority file.
struct UnlistedTest : AuthorityTest {
  UnlistedTest() : AuthorityTest{"unlisted.yaml"} {}
};
TEST_F(UnlistedTest, ACoreWithoutAnAuthorityFileTakesReadsAndStopsOnly) {
  EXPECT_EQ(hand(kLead, kLead), msg::RESULT_CODE_PERMISSION_DENIED);
  EXPECT_TRUE(denied(kLead).starts_with("this Core has no authority file"));
  EXPECT_EQ((ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop").header().code()),
            msg::RESULT_CODE_OK);
}

// The lease of this site is three seconds.
struct LeaseTest : AuthorityTest {
  LeaseTest() : AuthorityTest{"brief.yaml", true} {}
};
TEST_F(LeaseTest, ASuccessorTakesOverFromAStationThatWentSilentAndTheMissionFliesOn) {
  EXPECT_EQ(handoff().lease(), msg::LEASE_HELD);
  EXPECT_EQ(denied(kClient), "");
  for (int renewal = 0; renewal < 5; ++renewal) {  // longer than the lease
    std::this_thread::sleep_for(800ms);
    const auto kept = ask<msg::RenewControlReply, msg::RenewControlRequest>("authority/renew");
    EXPECT_EQ(kept.header().code(), msg::RESULT_CODE_OK);
    EXPECT_EQ(kept.lease_ms(), 3000);
  }
  EXPECT_EQ(hand(kOther, kOther), msg::RESULT_CODE_PERMISSION_DENIED);

  const msg::ControlChanged lapsed = handoff();  // nobody asks for anything meanwhile
  EXPECT_EQ(lapsed.lease(), msg::LEASE_LAPSED);
  EXPECT_EQ(lapsed.holder(), kClient);
  EXPECT_EQ(lapsed.principal(), "");
  EXPECT_EQ(summary_where([](const msg::Summary& last) {
              return last.lease() == msg::LEASE_LAPSED;
            }).state(),
            msg::MISSION_STATE_RUNNING);
  EXPECT_EQ(hand(kThird, kThird), msg::RESULT_CODE_PERMISSION_DENIED);  // not in the succession
  EXPECT_TRUE(denied(kOther).ends_with("has gone silent: take it first"));
  EXPECT_EQ(hand(kOther, kOther), msg::RESULT_CODE_OK);
  client = kClient;
  const auto lost = ask<msg::RenewControlReply, msg::RenewControlRequest>("authority/renew");
  EXPECT_EQ(lost.header().code(), msg::RESULT_CODE_PERMISSION_DENIED);
  EXPECT_EQ(lost.holder(), kOther);
  EXPECT_EQ(now().state(), msg::MISSION_STATE_RUNNING);
}

// It is no change of control to be refused it, and whoever asked is not named, by any name.
TEST_F(LeaseTest, ALapseNamesNobodyWhoeverIsRefusedMeanwhile) {
  EXPECT_EQ(handoff().principal(), kClient);
  for (int tries = 0; tries < 80; ++tries) {  // four seconds, past the lease
    hand("x\nauv1: stopped", kThird);
    std::this_thread::sleep_for(50ms);
  }
  const msg::ControlChanged lapsed = handoff();
  EXPECT_EQ(lapsed.lease(), msg::LEASE_LAPSED);
  EXPECT_EQ(lapsed.principal(), "");
}

// As a container that is paused: what the holder sent meanwhile waits in the socket.
TEST_F(LeaseTest, ACoreThatStoodStillTakesControlFromNobody) {
  EXPECT_EQ(handoff().lease(), msg::LEASE_HELD);
  kill(core.pid, SIGSTOP);
  std::this_thread::sleep_for(4s);
  kill(core.pid, SIGCONT);
  EXPECT_EQ(hand(kOther, kOther), msg::RESULT_CODE_PERMISSION_DENIED);
  const msg::Summary after = now();
  EXPECT_EQ(after.holder(), kClient);
  EXPECT_EQ(after.lease(), msg::LEASE_HELD);
}

TEST_F(LeaseTest, TheHolderComesBackIfNobodyTookOver) {
  EXPECT_EQ(handoff().lease(), msg::LEASE_HELD);
  EXPECT_EQ(handoff().lease(), msg::LEASE_LAPSED);
  EXPECT_EQ(denied(kClient), "");
  EXPECT_EQ(handoff().lease(), msg::LEASE_HELD);
  EXPECT_EQ(hand(kOther, kOther), msg::RESULT_CODE_PERMISSION_DENIED);
}

// A live edit holds the requests behind it for a tick, a tenth of a second. A stop is not behind.
TEST_F(ApiTest, StopsAtOnceBehindAQueueOfLiveEditsAndWithoutAHeader) {
  const std::uint32_t route = library_id("route");
  EXPECT_EQ(start(route).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  msg::EditTreeRequest request;
  request.mutable_header()->set_principal(kClient);
  request.set_library_id(route);
  request.add_ops()->mutable_set()->set_node("3");
  std::vector<zenoh::channels::FifoHandler<zenoh::Reply>> edits;  // sent, their replies not awaited
  edits.reserve(15);
  for (std::uint32_t revision = 1; revision <= 15; ++revision) {
    request.mutable_header()->set_request_id(std::format("{:016}", revision));
    request.set_base_revision(revision);
    *request.mutable_ops(0)->mutable_set()->mutable_binding() = target(14 + revision);
    edits.push_back(send("tree/edit", request));
  }
  const auto sent = std::chrono::steady_clock::now();
  const auto stopped =
      ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop", {}, true);
  EXPECT_LT(std::chrono::steady_clock::now() - sent, 1s);   // in line it would wait 1.5 s
  EXPECT_EQ(stopped.header().code(), msg::RESULT_CODE_OK);  // and it had no header
  EXPECT_EQ(stopped.outcome(), msg::OUTCOME_APPLIED);
  msg::MissionChanged change = watch();
  while (change.cause() == msg::MISSION_CAUSE_EDITED) {  // the few edits that came first
    change = watch();
  }
  EXPECT_EQ(change.state(), msg::MISSION_STATE_STOPPED);
  EXPECT_LT(change.revision(), 16);
}

TEST_F(ApiTest, SaysHowManyMoreFaultsAnEditHasThanItsReplyHolds) {
  msg::EditOp insert;
  insert.mutable_insert()->set_parent("1");
  msg::NodeDefinition& many = *insert.mutable_insert()->mutable_node();
  many.set_type("Sequence");
  constexpr int kFaults = 5000;
  for (int node = 0; node < kFaults; ++node) {
    many.add_children()->set_type("Nowhere" + std::string(100, 'x'));
  }
  const auto refused = edit(library_id("route"), {insert}, 1);
  EXPECT_EQ(refused.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_LE(refused.ByteSizeLong(), 131072);
  const std::string& message = refused.header().message();
  const auto told = std::ranges::count(message, '\n') - 1;
  EXPECT_GT(told, 500);
  EXPECT_TRUE(message.ends_with(std::format("\nand {} more\n", kFaults - told)))
      << message.substr(message.size() - 200);
}

// A request larger than its operation takes is refused before it is read, whoever sends it, and the
// mission flies on. A Core that read one of 139 MB took longer than its watchdog waits.
TEST_F(ApiTest, RefusesALargeRequestWithoutReadingIt) {
  const std::uint32_t route = library_id("route");
  EXPECT_EQ(start(route).outcome(), msg::OUTCOME_APPLIED);
  msg::PortBinding binding = target(14);
  binding.set_key(std::string(1'048'576, 'k'));
  const auto refused = edit(route, {set("3", binding)}, 1);
  EXPECT_EQ(refused.header().code(), msg::RESULT_CODE_INVALID_ARGUMENT);
  EXPECT_TRUE(refused.header().message().ends_with(" bytes, and tree/edit takes at most 1048576"))
      << refused.header().message();
  binding.set_key(std::string(1'000'000, 'k'));  // under it: read, and refused by the compiler
  EXPECT_EQ(edit(route, {set("3", binding)}, 1).header().code(),
            msg::RESULT_CODE_VALIDATION_FAILED);
  // What the Core never looks at counts too, as it is held until the reply.
  for (const bool attached : {true, false}) {
    const std::string extra(300, 'x');
    zenoh::Session::GetOptions options;
    if (attached) {
      options.attachment = extra;
    }
    const auto replies =
        api.session().get(zenoh::KeyExpr{kPrefix + "catalog/nodes"}, attached ? "" : extra,
                          zenoh::channels::FifoChannel{1}, std::move(options));
    EXPECT_EQ(received<msg::ListNodesReply>(replies).header().message(),
              "the request is 300 bytes, and catalog/nodes takes at most 256");
  }
  EXPECT_FALSE(query<msg::EditTreeReply>(zenoh::KeyExpr{kPrefix + "tree/edit"},
                                         std::string(17'000'000, 'x')));  // Zenoh drops this one
  EXPECT_EQ(ask<msg::GetMissionStateReply>("execution/state").summary().state(),
            msg::MISSION_STATE_RUNNING);
}

// Enough threads that receive and that send, so that a few clients that stop reading do not hold up
// a stop.
TEST_F(ApiTest, ReceivesAndSendsOnSixteenThreadsEach) {
  std::map<std::string, int> threads;
  for (const auto& thread :
       std::filesystem::directory_iterator{std::format("/proc/{}/task", core.pid)}) {
    std::string name;
    std::getline(std::ifstream{thread.path() / "comm"} >> std::ws, name);
    ++threads[name.substr(0, 3)];
  }
  EXPECT_EQ(threads["rx-"], 16);
  EXPECT_EQ(threads["tx-"], 16);
}

// There is always a way to stop the robot: neither a payload that is no request nor one that is too
// large prevents it, nor a client that gives all its stops one request ID.
TEST_F(ApiTest, StopsWhateverTheRequestCarries) {
  const std::uint32_t route = library_id("route");
  msg::StopMissionRequest large;
  large.mutable_header()->set_principal(std::string(300, 'c'));
  msg::StopMissionRequest same;
  same.mutable_header()->set_principal(client);
  same.mutable_header()->set_request_id(std::string(16, 's'));
  for (const std::string& payload : {std::string{"\xff\xff\xff"}, large.SerializeAsString(),
                                     same.SerializeAsString(), same.SerializeAsString()}) {
    EXPECT_EQ(start(route).outcome(), msg::OUTCOME_APPLIED);
    const auto stopped =
        query<msg::StopMissionReply>(zenoh::KeyExpr{kPrefix + "execution/stop"}, payload);
    EXPECT_EQ(stopped.value_or(msg::StopMissionReply{}).outcome(), msg::OUTCOME_APPLIED);
  }
}

// A Core whose only plugin has an action that never returns from its tick, and one that never
// returns from its stop.
struct HungTest : ApiTest {
  explicit HungTest(const std::string& platform = "platform.yaml")
      : ApiTest{{.dir = HUNG_DIR, .plugins = HUNG_DIR "/plugins", .platform = platform}} {}
  // An edit of the slow mission that holds the API's thread this long, in milliseconds. 13: for
  // ever.
  msg::EditTreeRequest trap(std::int64_t value) {
    msg::EditTreeRequest request;
    request.mutable_header()->set_principal(client);
    request.mutable_header()->set_request_id(std::string(16, 'h'));
    request.set_library_id(library_id("slow"));
    request.set_base_revision(1);
    msg::PortBinding binding;
    binding.set_port("trap");
    binding.mutable_literal()->set_int_value(value);
    *request.add_ops() = set("1", binding);
    return request;
  }
  // The slow mission flies, and the API's thread hangs.
  void fly_and_hang() {
    EXPECT_EQ(start(library_id("slow")).outcome(), msg::OUTCOME_APPLIED);
    EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
    EXPECT_FALSE(query<msg::EditTreeReply>(zenoh::KeyExpr{kPrefix + "tree/edit"},
                                           trap(13).SerializeAsString()));
  }
};
// The lease of this site is three seconds.
struct BusyLeaseTest : HungTest {
  BusyLeaseTest() : HungTest{"brief.yaml"} {}
};
// A request for control goes ahead of all that waits, but the holder that sent one of those in time
// has been heard.
TEST_F(BusyLeaseTest, NobodyTakesControlFromAHolderWhoseRequestStillWaits) {
  const auto held = send("tree/edit", trap(4000));
  std::this_thread::sleep_for(2s);
  msg::ListNodesRequest read;
  read.mutable_header()->set_principal(kClient);
  read.mutable_header()->set_request_id(std::string(16, 'r'));
  const auto waits = send("catalog/nodes", read);
  std::this_thread::sleep_for(1500ms);  // longer than the lease since the edit
  client = kOther;
  EXPECT_EQ(control(kOther).header().code(), msg::RESULT_CODE_PERMISSION_DENIED);
  EXPECT_EQ(received<msg::ListNodesReply>(waits).header().code(), msg::RESULT_CODE_OK);
}

// A busy API thread is no reason to count a silent holder as heard: any client can keep it busy.
TEST_F(BusyLeaseTest, ASilentHolderLosesControlWhileTheApiThreadIsBusy) {
  const auto held = send("tree/edit", trap(4000));
  std::this_thread::sleep_for(3200ms);  // longer than the lease
  client = kOther;
  EXPECT_EQ(control(kOther).header().code(), msg::RESULT_CODE_OK);
}

struct SlowSaveTest : HungTest {
  SlowSaveTest() : HungTest{"keeps.yaml"} {}
};
struct SlowStartTest : HungTest {
  SlowStartTest() : HungTest{"slow_start.yaml"} {}
};

// A hung tick answers nobody, a stop included. The watchdog ends the process, so that the
// platform's command timeout and the container's restart policy can act.
// A start is answered once its first tick has ended, so this one never is.
TEST_F(HungTest, EndsTheCoreWhoseTickHangs) {
  msg::StartMissionRequest request;
  request.mutable_header()->set_principal(client);
  request.mutable_header()->set_request_id(std::string(16, 'h'));
  request.set_library_id(library_id("hang"));
  EXPECT_FALSE(query<msg::StartMissionReply>(zenoh::KeyExpr{kPrefix + "execution/start"},
                                             request.SerializeAsString()));
  const int status = core.ended();
  EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT) << status;
}

// This file takes 0.4 s to compile, four periods. The tick does not wait for it.
TEST_F(SlowSaveTest, KeepsTickingWhileASaveCompiles) {
  std::uint32_t faults = 0;
  std::uint32_t saves = 0;
  // A tick that waits overruns every time. On a busy machine one may overrun by itself.
  while (faults >= saves && saves < 5) {
    msg::SaveTreeRequest request;
    request.set_file(std::format(
        "poseidon: 1\ntree: late{}\nroot: {{ type: Slow, ports: {{ trap: 400 }} }}\n", ++saves));
    const auto began = std::chrono::steady_clock::now();
    const auto saved = ask<msg::SaveTreeReply>("library/save", request);
    EXPECT_GE(std::chrono::steady_clock::now() - began, 400ms);
    EXPECT_EQ(saved.header().code(), msg::RESULT_CODE_OK) << saved.header().message();
    std::this_thread::sleep_for(200ms);  // a tick later, a tick that overran is a fault
    faults = ask<msg::GetMissionStateReply>("execution/state").summary().fault_count();
  }
  EXPECT_LT(faults, saves);
}

// The mission flies, and the API's thread hangs in a plugin's check: a Core that ticks and cannot
// be told anything but to stop. The same watchdog ends it.
TEST_F(HungTest, EndsTheCoreWhoseApiHangs) {
  fly_and_hang();
  // The stop as every client sends it, once it has found the Core. Nobody is left to answer it.
  const auto asked_at = std::chrono::steady_clock::now();
  EXPECT_EQ(api.cores().size(), 1);
  EXPECT_LT(std::chrono::steady_clock::now() - asked_at, 1s);
  EXPECT_FALSE(query<msg::StopMissionReply>(zenoh::KeyExpr{kPrefix + "execution/stop"}, ""));
  EXPECT_TRUE(refused_as.empty());  // and that is no error of the Core's
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_STOPPED);
  const int status = core.ended();
  EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT) << status;
}

// The same, and the Core is told to end. The mission stops first, whatever becomes of the API.
TEST_F(HungTest, StopsTheMissionBeforeItWaitsForTheApi) {
  std::filesystem::remove("stopped");
  fly_and_hang();
  kill(core.pid, SIGTERM);
  const int status = core.ended();  // and a Core that never finishes closing is ended
  EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT) << status;
  EXPECT_TRUE(std::filesystem::exists("stopped"));
}

// While the API's thread is busy, a start arrives and then a stop. The start never flies, not even
// when it is sent again. Of the reads one too many is refused.
TEST_F(HungTest, KeepsTheOrderOfWhatArrivesWhileTheApiIsBusy) {
  msg::StartMissionRequest wanted;
  wanted.mutable_header()->set_principal(client);
  wanted.mutable_header()->set_request_id(std::string(16, 'w'));
  wanted.set_library_id(library_id("slow"));
  msg::ListNodesRequest read;
  *read.mutable_header() = wanted.header();
  const auto held = send("tree/edit", trap(1000));
  const auto overtaken = send("execution/start", wanted);
  const auto stopped = send("execution/stop", msg::StopMissionRequest{});
  std::vector<zenoh::channels::FifoHandler<zenoh::Reply>> reads;
  reads.reserve(17);
  for (int count = 0; count < 17; ++count) {
    reads.push_back(send("catalog/nodes", read));
  }
  EXPECT_EQ(received<msg::StartMissionReply>(overtaken).header().code(), msg::RESULT_CODE_STOPPED);
  EXPECT_EQ(received<msg::StopMissionReply>(stopped).outcome(), msg::OUTCOME_NO_EFFECT);
  EXPECT_EQ(received<msg::StartMissionReply>(send("execution/start", wanted)).header().code(),
            msg::RESULT_CODE_STOPPED);
  EXPECT_EQ(received<msg::ListNodesReply>(reads.back()).header().code(), msg::RESULT_CODE_BUSY);
  EXPECT_GT(received<msg::ListNodesReply>(reads.front()).nodes_size(), 0);
}

// Every tick of this mission takes 350 ms. A read is answered from the last one's snapshot.
TEST_F(HungTest, AnswersReadsWhileATickIsSlow) {
  EXPECT_EQ(start(library_id("slow")).outcome(), msg::OUTCOME_APPLIED);
  const auto asked_at = std::chrono::steady_clock::now();
  for (int reads = 0; reads < 20; ++reads) {
    EXPECT_EQ(ask<msg::GetMissionStateReply>("execution/state").summary().state(),
              msg::MISSION_STATE_RUNNING);
  }
  EXPECT_LT(std::chrono::steady_clock::now() - asked_at, 2s);  // one a tick would take 7 s
  const auto stopped = ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_EQ(stopped.outcome(), msg::OUTCOME_APPLIED);
}

// A client whose link is up and which reads nothing: megabytes of replies to it wait, and the
// thread that sends them. Zenoh must close that link before the watchdog ends the Core.
TEST_F(HungTest, OutlivesAClientThatStopsReading) {
  msg::EditTreeRequest request;
  request.mutable_header()->set_principal(kOther);
  request.set_library_id(library_id("slow"));
  request.set_base_revision(1);
  msg::PortBinding nowhere;
  nowhere.set_port(std::string(1'000'000, 'p'));  // the refusal repeats it
  nowhere.set_key("key");
  *request.add_ops() = set("1", nowhere);
  static std::latch over{1};  // for a callback that holds nothing, on one of Zenoh's threads
  const Client stalled;
  for (int sent = 0; sent < 30; ++sent) {
    request.mutable_header()->set_request_id(std::format("{:016}", sent));
    zenoh::Session::GetOptions options;
    options.payload = request.SerializeAsString();
    stalled.session().get(
        zenoh::KeyExpr{kPrefix + "tree/edit"}, "",
        [](const zenoh::Reply& /*reply*/) { over.wait(); }, zenoh::closures::none,
        std::move(options));
    std::this_thread::sleep_for(100ms);
  }
  for (int reads = 0; reads < 40; ++reads) {  // for four seconds, twice what the watchdog waits
    ask<msg::GetIdentityReply>("catalog/identity");
    std::this_thread::sleep_for(100ms);
  }
  over.count_down();
}

// SIGTERM ends the tick loop, and the engine then stops the mission's nodes. A stop that blocks
// there is a hang like any other.
TEST_F(HungTest, EndsTheCoreWhoseNodeHangsAsTheCoreShutsDown) {
  EXPECT_EQ(start(library_id("linger")).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  kill(core.pid, SIGTERM);
  const int status = core.ended();
  EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT) << status;
}

// A tick that runs past its period is a fault, not a hang: the Core reports it, skips the ticks
// it ran over, and goes on serving.
TEST_F(HungTest, ReportsATickThatOverrunsAndFliesOn) {
  EXPECT_EQ(start(library_id("slow")).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  std::string fault;
  while (fault.empty()) {
    const auto published = next<msg::ChangeEventBatch>(events);
    ASSERT_GT(published.events_size(), 0);
    for (const msg::ChangeEvent& event : published.events()) {
      fault = event.has_fault() ? event.fault().description() : fault;
    }
  }
  // A tick of 350 ms runs over three periods. Catching up would skip none.
  const std::string_view said = "the tick overran its period: ";
  ASSERT_TRUE(fault.starts_with(said)) << fault;
  EXPECT_GE(std::stoi(fault.substr(said.size())), 3) << fault;
  const auto stopped = ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_EQ(stopped.outcome(), msg::OUTCOME_APPLIED);
}

TEST_F(SlowStartTest, IsNoFault) {
  ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  const auto after_a_later_tick = ask<msg::GetMissionStateReply>("execution/state").summary();
  EXPECT_EQ(after_a_later_tick.state(), msg::MISSION_STATE_IDLE);
  EXPECT_EQ(after_a_later_tick.fault_count(), 0);
}

// A node that cannot be made is a tree that cannot start: the client is told why, and the Core
// serves on.
TEST_F(HungTest, RefusesAMissionWithANodeThatIsNotWhatItsManifestSays) {
  const auto refused = start(library_id("sneak"));
  EXPECT_EQ(refused.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_EQ(refused.header().message(),
            "node type 'Mislabelled': its manifest lists other ports than its class declares\n");
  EXPECT_EQ(start(library_id("slow")).outcome(), msg::OUTCOME_APPLIED);
  const auto stopped = ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_EQ(stopped.outcome(), msg::OUTCOME_APPLIED);
}

// The compiler takes the edit, and the running mission does not. Then the draft must not have it
// either, or the client reads a tree that nobody flies.
TEST_F(HungTest, LeavesTheDraftAsItWasWhenTheRunningMissionRefusesAnEdit) {
  const std::uint32_t crawl = library_id("crawl");
  ASSERT_EQ(start(crawl).outcome(), msg::OUTCOME_APPLIED);
  const auto before = tree(crawl);
  msg::EditOp change;
  change.mutable_insert()->set_parent("1");
  change.mutable_insert()->mutable_node()->set_type("Mislabelled");
  EXPECT_EQ(edit(crawl, {change}, 1).header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_EQ(tree(crawl), before);
  const auto stopped = ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_EQ(stopped.outcome(), msg::OUTCOME_APPLIED);
}

struct LateTest : ApiTest {
  explicit LateTest(const std::string& platform = "late.yaml")
      : ApiTest{{.dir = interrupted(), .plugins = HUNG_DIR "/plugins", .platform = platform}} {}
  static std::string interrupted() {
    std::filesystem::remove(kAwake);
    std::filesystem::remove(kTuned);
    std::ofstream{HUNG_DIR "/kept/interrupted"} << "0 route\n";
    return HUNG_DIR;
  }
  std::string note() { return ask<msg::GetMissionStateReply>("execution/state").restart_note(); }
  static constexpr const char* kAwake = "awake";
  static constexpr const char* kTuned = "tuned";
};
struct LateForTwoTest : LateTest {
  LateForTwoTest() : LateTest{"late_for_two.yaml"} {}
};

TEST_F(LateForTwoTest, NamesTheTelemetryThatIsMissingNowAndReportsOneFault) {
  const auto waits_for = [this](const std::string& names) {
    const std::string wanted = "waits for " + names + ", 10s";
    state_where([&](const msg::Summary&) { return note().contains(wanted); });
    EXPECT_TRUE(note().contains(wanted)) << note();
  };
  waits_for("'example.awake', 'example.tuned'");
  std::ofstream{kAwake} << "now";
  waits_for("'example.tuned'");
  std::filesystem::remove(kAwake);
  std::this_thread::sleep_for(1200ms);
  std::ofstream{kTuned} << "now";
  waits_for("'example.awake'");
  EXPECT_EQ(state_where([](const msg::Summary&) { return true; }).fault_count(), 1);
}

TEST_F(LateTest, TheFallbackTreeWaitsForTheTelemetryItReadsAndForNoOther) {
  EXPECT_EQ(note(),
            "a restart of the Core interrupted mission 'route': the fallback tree waits for "
            "'example.awake', 10s at most, and then flies by itself. A stop or a mission ends the "
            "wait");
  std::ofstream{kAwake} << "now";
  const auto flies = [](const msg::Summary& last) { return last.fallback_active(); };
  EXPECT_TRUE(state_where(flies).fallback_active());
  std::this_thread::sleep_for(500ms);
  EXPECT_TRUE(state_where(flies).fallback_active());
  EXPECT_EQ(note(),
            "a restart of the Core interrupted mission 'route': the fallback tree took over");
  EXPECT_EQ(state_where(flies).fault_count(), 2);
}

TEST_F(LateTest, TheFallbackTreeFliesWithoutTelemetryAtTheEndOfTheWait) {
  const auto begin = std::chrono::steady_clock::now();
  const msg::Summary after =
      state_where([](const msg::Summary& last) { return last.fault_count() > 2; });
  EXPECT_GT(std::chrono::steady_clock::now() - begin, 5s);
  EXPECT_FALSE(after.fallback_active());
  EXPECT_TRUE(note().ends_with("the fallback tree took over")) << note();
}

TEST_F(LateTest, AStopEndsTheWaitForTelemetry) {
  const auto stopped = ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_EQ(stopped.outcome(), msg::OUTCOME_APPLIED);
  std::ofstream{kAwake} << "now";
  std::this_thread::sleep_for(500ms);
  EXPECT_FALSE(state_where([](const msg::Summary&) { return true; }).fallback_active());
  EXPECT_TRUE(note().ends_with("a stop called off the fallback tree")) << note();
}

// A Core without a `state` folder has nowhere to keep a tree.
TEST_F(ApiTest, RefusesToSaveWithoutAFolder) {
  const auto refused = ask<msg::SaveTreeReply, msg::SaveTreeRequest>("library/save");
  EXPECT_EQ(refused.header().code(), msg::RESULT_CODE_NOT_WRITABLE);
}

// A Core that keeps a record of the mission it flies, and is killed and started again.
const std::string kRecord = API_DIR "/state/interrupted";
struct RestartTest : ApiTest {
  explicit RestartTest(const std::string& platform = "restart.yaml")
      : ApiTest{fresh(platform)}, site{.dir = API_DIR, .plugins = PLUGINS, .platform = platform} {}
  // The site with nothing on record from the test before.
  static Site fresh(const std::string& platform) {
    std::filesystem::remove(kRecord);
    std::filesystem::remove_all(API_DIR "/state/names");
    std::filesystem::remove_all(API_DIR "/state/revisions");
    return {.dir = API_DIR, .plugins = PLUGINS, .platform = platform};
  }
  // Ends the Core, by default as a crash or the watchdog does, and starts it again. Returns its
  // summary once it has reported the fault, or the last one if it never does.
  msg::Summary restart(Core& running, int signal = SIGKILL) {
    kill(running.pid, signal);
    running.ended();
    next_core = std::make_unique<Core>(site);
    const auto back = state_where([](const msg::Summary& last) { return last.fault_count() > 0; });
    EXPECT_EQ(back.holder(), "");  // nobody holds control after a restart, so the station takes it
    EXPECT_EQ(control(client).header().code(), msg::RESULT_CODE_OK);
    return back;
  }
  std::string note() { return ask<msg::GetMissionStateReply>("execution/state").restart_note(); }
  static std::string recorded() {
    std::string line;
    std::getline(std::ifstream{kRecord}, line);
    return line;
  }
  std::string newest(const std::string& name) {
    const auto listed = ask<msg::ListSavedTreesReply>("library/list");
    const auto found = std::ranges::find_if(listed.trees(), [&name](const msg::SavedTree& tree) {
      return tree.name() == name && tree.newest();
    });
    std::string key = name + "@";
    for (const char byte : found == listed.trees().end() ? "" : found->hash()) {
      key += std::format("{:02x}", static_cast<unsigned char>(byte));
    }
    return key;
  }
  void fly() {
    EXPECT_EQ(start(library_id("route")).outcome(), msg::OUTCOME_APPLIED);
    EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  }
  Site site;
  std::unique_ptr<Core> next_core;
};
struct IdleRestartTest : RestartTest {
  IdleRestartTest() : RestartTest{"idle.yaml"} {}
};

// The Core does not say where the tree was. It knows from its record that a mission was
// flying, says so, and flies the fallback tree. A stop ends that, and nothing is left on record.
TEST_F(RestartTest, FliesTheFallbackTreeAfterARestartInterruptsAMission) {
  fly();
  const msg::Summary back = restart(core);
  EXPECT_EQ(back.fault_count(), 1);
  EXPECT_TRUE(back.fallback_active());
  EXPECT_EQ(back.state(), msg::MISSION_STATE_FAILED);
  EXPECT_EQ(
      ask<msg::CleanLibraryReply>("library/clean", msg::CleanLibraryRequest{}).header().code(),
      msg::RESULT_CODE_BUSY);

  const auto stopped = ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_EQ(stopped.outcome(), msg::OUTCOME_APPLIED);
  state_where([](const msg::Summary& last) { return !last.fallback_active(); });
  EXPECT_FALSE(std::filesystem::exists(kRecord));
}

TEST_F(RestartTest, CountsTheRestartsOfEachMissionByItself) {
  fly();
  EXPECT_TRUE(restart(core).fallback_active());
  EXPECT_EQ(recorded(), "1 " + newest("route"));
  EXPECT_EQ(start(library_id("demo")).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(recorded(), "0 " + newest("demo"));
  kill(next_core->pid, SIGTERM);
  EXPECT_EQ(next_core->ended(), 0);
  EXPECT_FALSE(std::filesystem::exists(kRecord));
}

// A disk that hangs: a pipe that nobody reads, in place of the file the record is written to first.
class HungDisk {
 public:
  HungDisk() {
    std::filesystem::remove(kPipe);
    mkfifo(kDraft.c_str(), S_IRUSR | S_IWUSR);
  }
  // The disk answers at last. The write that waits goes into the pipe, and this into its file.
  void answer(const std::string& record) {
    std::filesystem::rename(kDraft, kPipe);
    std::ofstream{kDraft} << record;
    freed_.open(kPipe);
  }

 private:
  inline static const std::string kDraft = API_DIR "/state/saving.new";
  inline static const std::string kPipe = API_DIR "/state/pipe";
  std::fstream freed_;
};

TEST_F(RestartTest, TheRecordNamesNoRevisionOnceTheMissionHasLiveEdits) {
  fly();
  EXPECT_EQ(recorded(), "0 " + newest("route"));
  EXPECT_TRUE(edit(library_id("route"), {set("3", target(14))}, 1).live());
  EXPECT_EQ(recorded(), "0 route");
}

TEST_F(RestartTest, ALiveEditIsAnsweredOnceItIsOnRecord) {
  fly();
  HungDisk disk;
  const auto asked = std::chrono::steady_clock::now();
  EXPECT_TRUE(edit(library_id("route"), {set("3", target(14))}, 1).live());
  EXPECT_GT(std::chrono::steady_clock::now() - asked, 500ms);
  disk.answer("0 route\n");
}

// The count of restarts is on the disk before the fallback tree flies, however long that takes. If
// not, one that ends the Core before the write does would be flown at every start.
TEST_F(RestartTest, FliesTheFallbackTreeOnceASlowDiskHasTheCount) {
  fly();
  HungDisk disk;
  const msg::Summary waiting = restart(core);
  EXPECT_FALSE(waiting.fallback_active());
  EXPECT_EQ(waiting.state(), msg::MISSION_STATE_IDLE);
  EXPECT_TRUE(note().contains("and then flies by itself")) << note();
  disk.answer("1 route\n");
  EXPECT_TRUE(state_where([](const msg::Summary& last) {
                return last.fallback_active();
              }).fallback_active());
  EXPECT_EQ(note(),
            "a restart of the Core interrupted mission 'route': the fallback tree took over");
}

// Whoever stops a Core that waits for its disk does not see it fly once the disk answers.
TEST_F(RestartTest, AStopEndsTheWaitForASlowDisk) {
  fly();
  HungDisk disk;
  EXPECT_FALSE(restart(core).fallback_active());
  const auto asked = std::chrono::steady_clock::now();
  const auto stopped = ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_EQ(stopped.outcome(), msg::OUTCOME_APPLIED);
  EXPECT_GT(std::chrono::steady_clock::now() - asked, 500ms);  // it waited for the record
  EXPECT_EQ(
      note(),
      "a restart of the Core interrupted mission 'route': a stop called off the fallback tree");
  disk.answer("1 route\n");
  const msg::Summary after =
      state_where([](const msg::Summary&) { return !std::filesystem::exists(kRecord); });
  EXPECT_FALSE(std::filesystem::exists(kRecord));
  EXPECT_FALSE(after.fallback_active());
}

// So does a mission.
TEST_F(RestartTest, AMissionEndsTheWaitForASlowDisk) {
  fly();
  HungDisk disk;
  EXPECT_FALSE(restart(core).fallback_active());
  EXPECT_EQ(start(library_id("demo")).outcome(), msg::OUTCOME_APPLIED);
  disk.answer("1 route\n");
  const std::string demo = "0 " + newest("demo");
  const msg::Summary after =
      state_where([&demo](const msg::Summary&) { return recorded() == demo; });
  EXPECT_FALSE(after.fallback_active());
  EXPECT_EQ(after.state(), msg::MISSION_STATE_RUNNING);
}

// A disk that refuses the count would let a fallback tree that ends the Core fly forever. A folder
// in place of the file it writes first is such a disk.
TEST_F(RestartTest, StaysIdleWhenItCannotCountTheRestart) {
  fly();
  const std::string draft = API_DIR "/state/saving.new";
  std::filesystem::create_directory(draft);
  const msg::Summary back = restart(core);
  std::filesystem::remove(draft);
  EXPECT_GE(back.fault_count(), 1);  // the serve loop may report the disk too
  EXPECT_FALSE(back.fallback_active());
  EXPECT_EQ(back.state(), msg::MISSION_STATE_IDLE);
  EXPECT_TRUE(note().contains("the restarts cannot be counted")) << note();
  // The disk is back, and the next start finds that the Core was idle, not a count to fly by.
  state_where([](const msg::Summary& /*any*/) { return recorded() == "idle"; });
  EXPECT_FALSE(restart(*next_core).fallback_active());
  EXPECT_TRUE(note().contains("the restarts cannot be counted")) << note();
}

// Asked from the moment the Core can be reached. A disk that hangs holds up its first tick, so that
// the client gets there before it.
TEST_F(RestartTest, SaysThatAMissionWasInterruptedInTheFirstStateItGives) {
  fly();
  HungDisk disk;
  kill(core.pid, SIGKILL);
  core.ended();
  next_core = std::make_unique<Core>(site);
  const Client early;
  const auto first = early.call<msg::GetMissionStateReply>(kPrefix + "execution/state",
                                                           msg::GetMissionStateRequest{}, 2s, true);
  EXPECT_GE(first.summary().fault_count(), 1);
  disk.answer("1 route\n");
}

TEST_F(RestartTest, StaysIdleForAMissionThatWantsNoFallbackTree) {
  EXPECT_EQ(start(library_id("route-alone")).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  EXPECT_FALSE(restart(core).fallback_active());
  const std::string why =
      "a restart of the Core interrupted mission 'route-alone': it wants no fallback tree. The "
      "Core stays idle. Start a mission to fly again";
  EXPECT_EQ(note(), why);
  EXPECT_FALSE(restart(*next_core).fallback_active());
  EXPECT_EQ(note(), why);
}

// A library that cannot be read or written does not keep the fallback tree from flying.
TEST_F(RestartTest, FliesTheFallbackTreeWithoutTheLibrary) {
  fly();
  std::filesystem::remove_all(API_DIR "/state/names");
  std::ofstream{API_DIR "/state/names"} << "no folder";
  EXPECT_TRUE(restart(core).fallback_active());
}

struct SaveTest : RestartTest {
  std::vector<msg::SavedTree> revisions(const std::string& name) {
    std::vector<msg::SavedTree> found;
    const auto listed = ask<msg::ListSavedTreesReply>("library/list");
    std::ranges::copy_if(listed.trees(), std::back_inserter(found),
                         [&name](const msg::SavedTree& tree) { return tree.name() == name; });
    return found;
  }
  msg::GetSavedTreeReply get(const std::string& hash) {
    msg::GetSavedTreeRequest request;
    request.set_hash(hash);
    return ask<msg::GetSavedTreeReply>("library/get", request);
  }
  msg::SaveTreeReply save(const std::string& file) {
    msg::SaveTreeRequest request;
    request.set_file(file);
    return ask<msg::SaveTreeReply>("library/save", request);
  }
};

// A saved mission is one more revision: the old one flies on. It is the newest after a restart too,
// though the hand-written file it came from is still there.
TEST_F(SaveTest, SavesAMissionAsTheNewestRevisionAndKeepsItOverARestart) {
  fly();
  const msg::SavedTree flying = revisions("route").at(0);
  std::string file = get(flying.hash()).file();
  EXPECT_EQ(save(file).tree().library_id(), flying.library_id());  // nothing new

  file.replace(file.find("500"), 3, "400");
  const auto saved = save(file);
  ASSERT_EQ(saved.header().code(), msg::RESULT_CODE_OK) << saved.header().message();
  EXPECT_NE(saved.tree().library_id(), flying.library_id());
  ASSERT_EQ(revisions("route").size(), 2);
  EXPECT_EQ(revisions("route")[0].hash(), saved.tree().hash());
  const auto state = ask<msg::GetMissionStateReply>("execution/state");
  EXPECT_EQ(state.summary().state(), msg::MISSION_STATE_RUNNING);
  EXPECT_EQ(state.summary().library_id(), flying.library_id());

  restart(core);
  ASSERT_EQ(revisions("route").size(), 2);
  EXPECT_EQ(revisions("route")[0].hash(), saved.tree().hash());
  EXPECT_EQ(get(saved.tree().hash()).file(), file);
}

TEST_F(SaveTest, FliesOnWhileTheDiskHangsInASaveAndWaitsForItWhenToldToEnd) {
  fly();
  const std::string draft = API_DIR "/state/revisions/saving.new";
  ASSERT_EQ(mkfifo(draft.c_str(), S_IRUSR | S_IWUSR), 0);
  std::string late = "poseidon: 1\ntree: late\nroot: { type: PlatformReady }\n";
  const std::string gate = API_DIR "/state/gate";
  std::filesystem::remove(gate);
  std::filesystem::create_hard_link(draft, gate);
  const auto refused = [&](std::chrono::milliseconds most) {
    const auto began = std::chrono::steady_clock::now();
    const msg::ReplyHeader header = save(late).header();
    EXPECT_LT(std::chrono::steady_clock::now() - began, most);
    EXPECT_EQ(header.code(), msg::RESULT_CODE_NOT_WRITABLE);
    return header.message();
  };
  EXPECT_TRUE(refused(1900ms).starts_with("not confirmed: the disk of the 'state' folder"));
  EXPECT_TRUE(refused(500ms).ends_with("Nothing changed: try again later"));
  EXPECT_EQ(get(std::string(32, 'x')).header().code(), msg::RESULT_CODE_NOT_WRITABLE);
  std::this_thread::sleep_for(4s);
  EXPECT_TRUE(revisions("late").empty());
  EXPECT_EQ(ask<msg::GetMissionStateReply>("execution/state").summary().state(),
            msg::MISSION_STATE_RUNNING);

  std::filesystem::remove(draft);
  std::ofstream{draft} << late;
  const std::fstream opened{gate};
  std::filesystem::remove(gate);
  for (int tries = 0; tries < 100 && revisions("late").empty(); ++tries) {
    std::this_thread::sleep_for(50ms);
  }
  EXPECT_EQ(revisions("late").size(), 1);

  ASSERT_EQ(mkfifo(draft.c_str(), S_IRUSR | S_IWUSR), 0);
  late = "poseidon: 1\ntree: later\nroot: { type: PlatformReady }\n";
  EXPECT_TRUE(refused(1900ms).starts_with("not confirmed"));
  kill(core.pid, SIGTERM);
  std::this_thread::sleep_for(4s);
  EXPECT_EQ(waitpid(core.pid, nullptr, WNOHANG), 0);
  const std::fstream freed{draft};
  EXPECT_EQ(core.ended(), 0);
  EXPECT_FALSE(std::filesystem::exists(kRecord));
  std::filesystem::remove(draft);
}

// The size of an edit is what its subtrees come to: here 40 nodes that each name a long key.
TEST_F(SaveTest, RefusesALiveEditThatIsTooLargeWrittenOutAndTheMissionFliesOn) {
  std::string wide =
      "poseidon: 1\ntree: Wide\ninterface: { inputs: { pace: float } }\n"
      "root:\n  type: Sequence\n  children:\n";
  for (int leg = 0; leg < 40; ++leg) {
    wide +=
        "    - { type: LocalMoveToWaypoint, ports: { target: {}, level: { depth: 0 }, speed: $pace "
        "} }\n";
  }
  const auto saved = save(wide);
  ASSERT_EQ(saved.header().code(), msg::RESULT_CODE_OK) << saved.header().message();
  fly();
  const std::uint32_t route = library_id("route");
  const auto before = tree(route);
  msg::EditOp insert;
  insert.mutable_insert()->set_parent("1");
  insert.mutable_insert()->mutable_node()->set_type("Wide");
  msg::PortBinding& pace = *insert.mutable_insert()->mutable_node()->add_ports();
  pace.set_port("pace");
  pace.set_key(std::string(60'000, 'k'));
  const auto refused = edit(route, {insert, insert}, 1);
  EXPECT_EQ(refused.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_EQ(refused.header().message(),
            "the keys, ports, paths and faults take more than 4 MiB with subtrees written out\n");
  EXPECT_FALSE(refused.live());
  EXPECT_EQ(refused.revision(), 1);
  EXPECT_EQ(tree(route), before);
  EXPECT_EQ(ask<msg::GetMissionStateReply>("execution/state").summary().state(),
            msg::MISSION_STATE_RUNNING);
}

TEST_F(SaveTest, KeepsNothingOfWhatItRefuses) {
  const std::string file = get(revisions("route").at(0).hash()).file();
  EXPECT_EQ(save("poseidon: 1\ntree: route\nroot: { type: Nowhere }\n").header().code(),
            msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_EQ(get("").header().code(), msg::RESULT_CODE_NOT_FOUND);
  EXPECT_EQ(get("no hash").header().code(), msg::RESULT_CODE_NOT_FOUND);
  std::filesystem::remove_all(API_DIR "/state/revisions");
  std::ofstream{API_DIR "/state/revisions"} << "no folder";
  EXPECT_EQ(save(file).header().code(), msg::RESULT_CODE_INTERNAL);
  EXPECT_EQ(revisions("route").size(), 1);
  client = kOther;
  EXPECT_EQ(save(file).header().code(), msg::RESULT_CODE_PERMISSION_DENIED);
}

// Its library ID is the same, but a start must fly what was saved.
TEST_F(SaveTest, DropsTheEditsOfTheRevisionItSavesUnlessTheyFly) {
  const msg::SavedTree route = revisions("route").at(0);
  const std::string file = get(route.hash()).file();
  const msg::EditOp slower = set("3", speed(0.5));
  EXPECT_EQ(edit(route.library_id(), {slower}, 1).revision(), 2);
  EXPECT_EQ(save(file).tree().revision(), 1);
  EXPECT_EQ(start(route.library_id()).revision(), 1);
  EXPECT_EQ(edit(route.library_id(), {slower}, 1).revision(), 3);  // 2 was the dropped one
  EXPECT_EQ(save(file).tree().revision(), 3);
  ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_EQ(save(file).tree().revision(), 1);
}

// A library ID holds until the Core restarts, also of a mission with no hash: an edit may have
// mended it, and it may be flying.
TEST_F(SaveTest, KeepsTheIdOfAMissionThatDidNotCompile) {
  const std::uint32_t broken = library_id("broken");
  const auto saved = save(
      "poseidon: 1\ntree: broken\nroot: { type: LocalMoveToWaypoint, ports: { target: { north: 5 "
      "}, "
      "level: { depth: 0 } } }\n");
  ASSERT_EQ(saved.header().code(), msg::RESULT_CODE_OK) << saved.header().message();
  ASSERT_EQ(revisions("broken").size(), 2);
  EXPECT_EQ(revisions("broken")[0].library_id(), saved.tree().library_id());
  EXPECT_EQ(revisions("broken")[1].library_id(), broken);
  EXPECT_EQ(start(broken).header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
}

// The typo is the first error of both files, and the second is still another file.
TEST_F(SaveTest, RefusesAFileThatChangedAndIsBrokenAsBefore) {
  const std::string path = API_DIR "/trees/slip.yaml";
  const auto write = [&path](std::string_view north) {
    std::ofstream{path} << "poseidon: 1\ntree: slip\nroots: { type: LocalMoveToWaypoint, ports: { "
                           "target: { north: "
                        << north << " }, level: { depth: 0 } } }\n";
  };
  const auto again = [this] {
    Core& running = next_core ? *next_core : core;
    kill(running.pid, SIGTERM);
    EXPECT_EQ(running.ended(), 0);
    next_core = std::make_unique<Core>(site);
    state_where([](const msg::Summary& /*any*/) { return true; });
    control(client);
  };
  write("5");
  again();
  EXPECT_EQ(start(library_id("slip")).header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  const auto saved = save(
      "poseidon: 1\ntree: slip\nroot: { type: LocalMoveToWaypoint, ports: { target: { north: 5 }, "
      "level: { depth: 0 } } }\n");
  EXPECT_EQ(saved.header().code(), msg::RESULT_CODE_OK) << saved.header().message();
  again();
  EXPECT_EQ(revisions("slip").at(0).hash(), saved.tree().hash());
  write("6");
  again();
  std::filesystem::remove(path);
  const auto refused = start(library_id("slip"));
  EXPECT_EQ(refused.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_TRUE(refused.header().message().contains("roots")) << refused.header().message();
}

TEST_F(SaveTest, DeletesAMissionUnlessItFliesOrHasAFile) {
  const auto erase = [this](const std::string& name) {
    msg::DeleteTreeRequest request;
    request.set_name(name);
    return ask<msg::DeleteTreeReply>("library/delete", request);
  };
  EXPECT_EQ(erase("route").header().code(), msg::RESULT_CODE_NOT_WRITABLE);
  std::string file = get(revisions("route").at(0).hash()).file();
  file.replace(file.find("route"), 5, "tour");
  const auto saved = save(file);
  ASSERT_EQ(saved.header().code(), msg::RESULT_CODE_OK) << saved.header().message();
  EXPECT_EQ(start(saved.tree().library_id()).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(erase("tour").header().code(), msg::RESULT_CODE_BUSY);
  ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  client = kLead;
  control(kLead);
  client = kClient;
  EXPECT_EQ(erase("tour").header().code(), msg::RESULT_CODE_PERMISSION_DENIED);
  client = kLead;
  const auto deleted = erase("tour");
  EXPECT_EQ(deleted.header().code(), msg::RESULT_CODE_OK) << deleted.header().message();
  EXPECT_EQ(deleted.deleted_size(), 1);
}

// A fallback tree that ends the Core every time is flown three times, not forever.
TEST_F(RestartTest, StaysIdleWhenTheCoreKeepsRestarting) {
  fly();
  EXPECT_TRUE(restart(core).fallback_active());
  EXPECT_TRUE(restart(*next_core).fallback_active());
  EXPECT_TRUE(restart(*next_core).fallback_active());
  const msg::Summary fourth = restart(*next_core);
  EXPECT_EQ(fourth.fault_count(), 1);
  EXPECT_FALSE(fourth.fallback_active());
  EXPECT_EQ(fourth.state(), msg::MISSION_STATE_IDLE);
  const std::string why =
      "a restart of the Core interrupted mission 'route': that is restart 4 in a row, with less "
      "than an hour up between them. The Core stays idle. Start a mission to fly again";
  EXPECT_EQ(note(), why);

  // One more restart finds an idle Core, and it is idle for the same reason. So does one that
  // was told to end.
  const msg::Summary fifth = restart(*next_core);
  EXPECT_EQ(fifth.fault_count(), 1);
  EXPECT_FALSE(fifth.fallback_active());
  EXPECT_EQ(fifth.state(), msg::MISSION_STATE_IDLE);
  EXPECT_EQ(note(), why);
  EXPECT_FALSE(restart(*next_core, SIGTERM).fallback_active());
  EXPECT_EQ(note(), why);
  EXPECT_EQ(start(library_id("route")).outcome(), msg::OUTCOME_APPLIED);  // which counts from 0
  EXPECT_EQ(note(), "");
  EXPECT_TRUE(restart(*next_core).fallback_active());
  EXPECT_EQ(note(),
            "a restart of the Core interrupted mission 'route': the fallback tree took over");
}

// With `restart: idle` the Core reports the interrupted mission and waits for a command.
TEST_F(IdleRestartTest, WaitsForACommandAfterARestartWhenToldTo) {
  fly();
  const msg::Summary back = restart(core);
  EXPECT_EQ(back.fault_count(), 1);
  EXPECT_FALSE(back.fallback_active());
  EXPECT_EQ(back.state(), msg::MISSION_STATE_IDLE);
  const std::string why = note();
  EXPECT_TRUE(why.contains("the core setting 'restart' is idle")) << why;

  // It was the first restart, and still the next one flies nothing, with the setting gone too.
  site.platform = "restart.yaml";
  const msg::Summary again = restart(*next_core);
  EXPECT_EQ(again.fault_count(), 1);
  EXPECT_FALSE(again.fallback_active());
  EXPECT_EQ(note(), why);
}
}  // namespace
