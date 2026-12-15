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
#include <zenoh.hxx>

#include "poseidon/triton/v1/triton.pb.h"

namespace {
namespace msg = poseidon::triton::v1;
using namespace std::chrono_literals;

const std::string kPrefix = "poseidon/0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41/v1/";
const std::string kClient(16, 'c');
const std::string kOther(16, 'd');  // a second station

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
  // A session with the Core, once it listens and answers.
  static zenoh::Session connect() {
    for (int tries = 0;; ++tries) {
      try {
        return zenoh::Session::open(zenoh::Config::from_file(API_DIR "/client.json5"));
      } catch (const zenoh::ZException&) {
        if (tries == 100) {
          throw;
        }
        std::this_thread::sleep_for(100ms);
      }
    }
  }
  ApiTest() {
    const zenoh::KeyExpr last{kPrefix + "execution/state"};  // the last operation it declares
    for (int tries = 0; tries < 50 && !query<msg::GetMissionStateReply>(last, ""); ++tries) {
      std::this_thread::sleep_for(100ms);
    }
  }
  using Feed = zenoh::Subscriber<zenoh::channels::FifoHandler<zenoh::Sample>>;
  [[nodiscard]] Feed subscribe(const std::string& suffix) const {
    return session.declare_subscriber(zenoh::KeyExpr{kPrefix + suffix},
                                      zenoh::channels::FifoChannel{4096});
  }

  // The Core's reply to one request. `bare` leaves the header empty.
  template <class Reply, class Request = msg::GetIdentityRequest>
  Reply ask(const std::string& operation, Request request = {}, bool bare = false) {
    if (!bare) {
      request.mutable_header()->set_client_id(client);
      request.mutable_header()->set_request_id(std::string(16, 'r'));
    }
    const auto reply =
        query<Reply>(zenoh::KeyExpr{kPrefix + operation}, request.SerializeAsString());
    EXPECT_TRUE(reply) << "no reply to " << operation;
    return reply.value_or(Reply{});
  }
  // The reply to a payload, or nothing if the Core sent none or an error.
  template <class Reply>
  std::optional<Reply> query(const zenoh::KeyExpr& operation, std::string payload) {
    zenoh::Session::GetOptions options;
    options.payload = std::move(payload);
    options.timeout_ms = 2000;
    const auto replies =
        session.get(operation, "", zenoh::channels::FifoChannel{1}, std::move(options));
    const auto got = replies.recv();
    const auto* answer = std::get_if<zenoh::Reply>(&got);
    Reply reply;
    if (answer != nullptr && !answer->is_ok()) {
      refused_as = answer->get_err().get_encoding().as_string();
    }
    if (answer == nullptr || !answer->is_ok() ||
        !reply.ParseFromString(answer->get_ok().get_payload().as_string())) {
      return std::nullopt;
    }
    replied_on = answer->get_ok().get_keyexpr().as_string_view();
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

  // A MoveToWaypoint to a point this far north, as an edit sends it.
  static msg::NodeDefinition leg(double north) {
    msg::NodeDefinition node;
    node.set_type("MoveToWaypoint");
    *node.add_ports() = target(north);
    return node;
  }
  static msg::PortBinding target(double north) {
    msg::PortBinding binding;
    binding.set_port("target");
    for (const double item : {north, 0.0, 0.0}) {
      binding.mutable_literal()->mutable_list_value()->add_items()->set_float_value(item);
    }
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
  // The mission as the Core has it: its revision, and the IDs of the root's children in order.
  std::pair<std::uint32_t, std::vector<std::uint32_t>> tree(std::uint32_t library_id) {
    msg::GetTreeRequest request;
    request.set_library_id(library_id);
    const auto reply = ask<msg::GetTreeReply>("tree/get", request);
    EXPECT_EQ(reply.tree().library_id(), library_id);
    std::vector<std::uint32_t> children;
    for (const msg::NodeDefinition& child : reply.tree().root().children()) {
      children.push_back(child.id());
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
  zenoh::Session session = connect();
  Feed events = subscribe("status/events");
  Feed summaries = subscribe("status/summary");
  std::string client = kClient;  // the station that asks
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
  ASSERT_EQ(listed.trees_size(), 7);  // in name order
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
      query<msg::StopMissionReply>(zenoh::KeyExpr{kPrefix + "execution/stop"}, "\xff\xff\xff"));
  EXPECT_EQ(refused_as, "text/plain");
  // A query for every Core is answered on this Core's own key, not on the wildcard.
  EXPECT_TRUE(query<msg::GetIdentityReply>(zenoh::KeyExpr{"poseidon/*/v1/catalog/identity"}, ""));
  EXPECT_EQ(replied_on, kPrefix + "catalog/identity");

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
    EXPECT_EQ(running.client_id(), kClient);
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
  EXPECT_EQ(ended.client_id(), kClient);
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

// The mission `route` is a Sequence, node 1, of two legs, nodes 2 and 3. The second is 500 m long.
TEST_F(ApiTest, ChangesAWaypointOfARunningMissionAndTheRestFliesOn) {
  const std::uint32_t route = library_id("route");
  EXPECT_EQ(tree(route), (std::pair{1U, std::vector<std::uint32_t>{2, 3}}));
  EXPECT_EQ(start(route).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);

  msg::EditOp nearer;  // the leg ahead, while the first one is flown
  nearer.mutable_set()->set_node(3);
  *nearer.mutable_set()->mutable_binding() = target(14);
  const auto edited = edit(route, {nearer}, 1);
  EXPECT_EQ(edited.header().code(), msg::RESULT_CODE_OK) << edited.header().message();
  EXPECT_TRUE(edited.live());
  EXPECT_EQ(edited.revision(), 2);
  const msg::MissionChanged changed = watch();
  EXPECT_EQ(changed.state(), msg::MISSION_STATE_RUNNING);
  EXPECT_EQ(changed.cause(), msg::MISSION_CAUSE_EDITED);
  EXPECT_EQ(changed.revision(), 2);
  EXPECT_EQ(changed.client_id(), kClient);
  for (const msg::NodeStatusChanged& status : statuses) {  // nothing was stopped for the edit
    EXPECT_EQ(status.status(), msg::NODE_STATUS_RUNNING) << status.node();
  }

  // The first leg and the Sequence kept their state: each ends once, and the second leg is short.
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_SUCCEEDED);
  std::vector<std::pair<std::uint32_t, msg::NodeStatus>> flown;
  flown.reserve(statuses.size());
  for (const msg::NodeStatusChanged& status : statuses) {
    flown.emplace_back(status.node(), status.status());
  }
  EXPECT_EQ(flown, (std::vector<std::pair<std::uint32_t, msg::NodeStatus>>{
                       {2, msg::NODE_STATUS_SUCCESS},
                       {3, msg::NODE_STATUS_RUNNING},
                       {3, msg::NODE_STATUS_SUCCESS},
                       {1, msg::NODE_STATUS_SUCCESS}}));
  EXPECT_EQ(ask<msg::GetMissionStateReply>("execution/state").summary().revision(), 2);
}

TEST_F(ApiTest, EditsAMissionInSmallStepsAndRefusesWhatDoesNotCompile) {
  const std::uint32_t route = library_id("route");
  msg::EditOp remove;
  remove.mutable_remove()->set_node(3);
  msg::EditOp insert;
  insert.mutable_insert()->set_parent(1);
  insert.mutable_insert()->set_position(0);
  msg::NodeDefinition& detour = *insert.mutable_insert()->mutable_node();
  detour.set_type("Sequence");
  *detour.add_children() = leg(5);
  // To replace a node is to remove it and insert another, in one request.
  const auto replaced = edit(route, {remove, insert}, 1);
  EXPECT_EQ(replaced.header().code(), msg::RESULT_CODE_OK) << replaced.header().message();
  EXPECT_FALSE(replaced.live());
  EXPECT_EQ(std::vector(replaced.assigned().begin(), replaced.assigned().end()),
            (std::vector<std::uint32_t>{4, 5}));  // new IDs. The old ones are as they were
  EXPECT_EQ(tree(route), (std::pair{2U, std::vector<std::uint32_t>{4, 2}}));
  // The same edit again, as a retry after a lost reply or from a client that read revision 1:
  // it is not applied twice, and the reply names the revision to read.
  const auto stale = edit(route, {insert}, 1);
  EXPECT_EQ(stale.header().code(), msg::RESULT_CODE_STALE_REVISION);
  EXPECT_EQ(stale.revision(), 2);
  EXPECT_EQ(stale.assigned_size(), 0);

  // All or nothing: a good op beside one that does not compile changes nothing.
  insert.mutable_insert()->mutable_node()->set_type("Nowhere");
  remove.mutable_remove()->set_node(2);
  const auto broken = edit(route, {remove, insert}, 2);
  EXPECT_EQ(broken.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_NE(broken.header().message().find("Nowhere"), std::string::npos);
  EXPECT_EQ(broken.assigned_size(), 0);
  remove.mutable_remove()->set_node(1);  // the root stays
  EXPECT_EQ(edit(route, {remove}, 2).header().code(), msg::RESULT_CODE_INVALID_ARGUMENT);
  msg::EditOp lost;
  lost.mutable_set()->set_node(3);  // removed above
  *lost.mutable_set()->mutable_binding() = target(1);
  EXPECT_EQ(edit(route, {lost}, 2).header().code(), msg::RESULT_CODE_INVALID_ARGUMENT);
  lost.mutable_set()->set_node(2);
  lost.mutable_set()->mutable_binding()->mutable_literal()->set_string_value("north");
  EXPECT_EQ(edit(route, {lost}, 2).header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  // Too many ops, and a tree too deep, are refused before they can hold up the tick.
  EXPECT_EQ(edit(route, std::vector<msg::EditOp>(257), 2).header().code(),
            msg::RESULT_CODE_INVALID_ARGUMENT);
  std::vector<msg::EditOp> deeper(2);  // the first chain's nodes would be 6 to 66
  for (msg::EditOp& chain : deeper) {
    chain.mutable_insert()->set_parent(1);
    msg::NodeDefinition* node = chain.mutable_insert()->mutable_node();
    for (int level = 0; level < 60; ++level) {
      node->set_type("Sequence");
      node = node->add_children();
    }
  }
  deeper[1].mutable_insert()->set_parent(65);  // its deepest Sequence
  const auto deep = edit(route, deeper, 2);
  EXPECT_EQ(deep.header().code(), msg::RESULT_CODE_INVALID_ARGUMENT);
  EXPECT_NE(deep.header().message().find("too deep"), std::string::npos);
  EXPECT_EQ(edit(route, {}, 2).revision(), 2);  // nothing to do is no new revision
  EXPECT_EQ(edit(99, {}, 1).header().code(), msg::RESULT_CODE_NOT_FOUND);
  EXPECT_EQ(edit(library_id("LoiterFor"), {}, 1).header().code(), msg::RESULT_CODE_WRONG_KIND);
  EXPECT_EQ(tree(route), (std::pair{2U, std::vector<std::uint32_t>{4, 2}}));

  // The edited mission is what a start flies: 5 m north, then the first leg.
  EXPECT_EQ(start(route).revision(), 2);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  EXPECT_EQ(
      summary_where([](const msg::Summary& last) { return last.active_node() != 0; }).active_node(),
      5);
}

// Two stations, each with a client ID of its own, and one Core.
TEST_F(ApiTest, HandsControlToASecondStationWhichThenCommandsAloneButAnyoneStops) {
  const std::uint32_t route = library_id("route");
  const std::uint32_t hop = library_id("hop");
  msg::EditOp nearer;
  nearer.mutable_set()->set_node(3);
  *nearer.mutable_set()->mutable_binding() = target(14);
  const auto denied = [this, route, hop, &nearer] {  // what the Core says to this station
    EXPECT_EQ(start(hop).header().code(), msg::RESULT_CODE_PERMISSION_DENIED);
    EXPECT_EQ(start(route).outcome(), msg::OUTCOME_UNSPECIFIED);
    return edit(route, {nearer}, 1).header().code() == msg::RESULT_CODE_PERMISSION_DENIED;
  };

  // Station A takes control and starts a mission. Station B can watch, and no more.
  EXPECT_EQ(control(kClient).holder(), kClient);
  EXPECT_EQ(start(route).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  client = kOther;
  EXPECT_TRUE(denied());
  EXPECT_EQ(ask<msg::GetMissionStateReply>("execution/state").controller(), kClient);
  const auto grabbed = control("");  // nor can it give away what it does not hold
  EXPECT_EQ(grabbed.header().code(), msg::RESULT_CODE_PERMISSION_DENIED);
  EXPECT_EQ(grabbed.holder(), kClient);
  EXPECT_EQ(control("station").header().code(), msg::RESULT_CODE_INVALID_ARGUMENT);

  // B takes control, without A's leave: A may be out of reach. Now A is the one refused.
  const auto taken = control(kOther);
  EXPECT_EQ(taken.header().code(), msg::RESULT_CODE_OK);
  EXPECT_EQ(taken.holder(), kOther);
  client = kClient;
  EXPECT_TRUE(denied());
  client = kOther;
  EXPECT_TRUE(edit(route, {nearer}, 1).live());  // the running mission is B's to edit
  const msg::MissionChanged edited = watch();
  EXPECT_EQ(edited.cause(), msg::MISSION_CAUSE_EDITED);
  EXPECT_EQ(edited.client_id(), kOther);
  ASSERT_EQ(handoffs.size(), 2);  // every watcher saw control change hands
  EXPECT_EQ(handoffs[0].holder(), kClient);
  EXPECT_EQ(handoffs[1].holder(), kOther);
  EXPECT_EQ(handoffs[1].client_id(), kOther);

  // A stop is never refused: A, without control, stops the vehicle.
  client = kClient;
  const auto stopped = ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_EQ(stopped.header().code(), msg::RESULT_CODE_OK);
  EXPECT_EQ(stopped.outcome(), msg::OUTCOME_APPLIED);
  const msg::MissionChanged ended = watch();
  EXPECT_EQ(ended.state(), msg::MISSION_STATE_STOPPED);
  EXPECT_EQ(ended.client_id(), kClient);
  EXPECT_TRUE(denied());  // and that gave it nothing back

  // B passes control to A, and A gives it up: then any station commands, as after boot.
  client = kOther;
  EXPECT_EQ(control(kClient).holder(), kClient);
  EXPECT_TRUE(denied());
  client = kClient;
  EXPECT_EQ(control("").holder(), "");
  client = kOther;
  EXPECT_EQ(start(hop).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  ASSERT_EQ(handoffs.size(), 4);
  EXPECT_EQ(handoffs[2].holder(), kClient);  // passed
  EXPECT_EQ(handoffs[2].client_id(), kOther);
  EXPECT_EQ(handoffs[3].holder(), "");  // given up
  EXPECT_EQ(handoffs[3].client_id(), kClient);
}

// A live edit holds the requests behind it for a tick, a tenth of a second. A stop is not behind.
TEST_F(ApiTest, StopsAtOnceBehindAQueueOfLiveEditsAndWithoutAHeader) {
  const std::uint32_t route = library_id("route");
  EXPECT_EQ(start(route).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  msg::EditTreeRequest request;
  request.mutable_header()->set_client_id(kClient);
  request.mutable_header()->set_request_id(std::string(16, 'r'));
  request.set_library_id(route);
  request.add_ops()->mutable_set()->set_node(3);
  std::vector<zenoh::channels::FifoHandler<zenoh::Reply>> edits;  // sent, their replies not awaited
  edits.reserve(15);
  for (std::uint32_t revision = 1; revision <= 15; ++revision) {
    request.set_base_revision(revision);
    *request.mutable_ops(0)->mutable_set()->mutable_binding() = target(14 + revision);
    zenoh::Session::GetOptions options;
    options.payload = request.SerializeAsString();
    edits.push_back(session.get(zenoh::KeyExpr{kPrefix + "tree/edit"}, "",
                                zenoh::channels::FifoChannel{1}, std::move(options)));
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
}  // namespace
