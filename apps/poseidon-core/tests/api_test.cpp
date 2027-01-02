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
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/core/engine/tree.hpp"
#include "poseidon/core/sighting.hpp"
#include "poseidon/triton/client.hpp"
#include "poseidon/triton/proof.hpp"

namespace {
namespace msg = poseidon::triton::v1;
using poseidon::Sighting;
using poseidon::triton::Client;
using namespace std::chrono_literals;

const std::string kPrefix = "poseidon/0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41/v1/";
const std::string kClient = "station-1";
const std::string kOther = "station-2";
const std::string kThird = "station-3";
const std::string kLead = "lead";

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
    setenv("ZENOH_CONFIG", API_DIR "/client.json5", 1);
  }
  Core(const Core&) = delete;
  Core& operator=(const Core&) = delete;
  Core(Core&&) = delete;
  Core& operator=(Core&&) = delete;
  ~Core() {
    if (pid > 0) {
      kill(pid, SIGTERM);
      EXPECT_EQ(ended(), 0);
    }
  }
  void freeze() const {
    int status = 0;
    kill(pid, SIGSTOP);
    waitpid(pid, &status, WUNTRACED);
    EXPECT_TRUE(WIFSTOPPED(status));
  }
  int ended() {
    int status = -1;
    waitpid(std::exchange(pid, 0), &status, 0);
    return status;
  }
  pid_t pid = 0;
};

struct ApiTest : testing::Test {
  explicit ApiTest(const Site& site = {}, bool holds = true) : core{site} {
    state_where([](const msg::Summary& /*any*/) { return true; });
    if (holds) {
      EXPECT_EQ(control(client).header().code(), msg::RESULT_CODE_OK);
    }
  }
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
  msg::EditTreeReply edit(std::uint32_t library_id, const std::vector<msg::EditOp>& ops,
                          std::uint32_t base) {
    msg::EditTreeRequest request;
    request.set_library_id(library_id);
    request.set_base_revision(base);
    request.mutable_ops()->Assign(ops.begin(), ops.end());
    return ask<msg::EditTreeReply>("tree/edit", request);
  }
  msg::SetControlReply control(const std::string& holder) {
    msg::SetControlRequest request;
    request.set_holder(holder);
    return ask<msg::SetControlReply>("authority/control", request);
  }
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
  Client api;
  Feed events = subscribe("status/events");
  Feed summaries = subscribe("status/summary");
  std::string client = kClient;
  int asked = 0;
  std::string replied_on;
  std::string refused_as;
  msg::ChangeEventBatch batch;
  int at = 0;
  std::uint64_t sequence = 0;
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
  EXPECT_EQ(nodes["LoiterFor"].kind(), msg::NODE_KIND_SUBTREE);
  EXPECT_EQ(nodes["LoiterFor"].ports_size(), 4);
  ASSERT_TRUE(nodes.contains("demo"));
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
  const auto bare = ask<msg::GetIdentityReply>("catalog/identity", {}, true);
  EXPECT_EQ(bare.header().code(), msg::RESULT_CODE_INVALID_ARGUMENT);
  EXPECT_TRUE(bare.participant_name().empty());
  EXPECT_FALSE(
      query<msg::GetIdentityReply>(zenoh::KeyExpr{kPrefix + "catalog/identity"}, "\xff\xff\xff"));
  EXPECT_EQ(refused_as, "text/plain");
  EXPECT_TRUE(query<msg::GetIdentityReply>(zenoh::KeyExpr{"poseidon/*/v1/catalog/identity"}, ""));
  EXPECT_EQ(replied_on, kPrefix + "catalog/identity");
  ASSERT_EQ(api.cores().size(), 1);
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
  const auto idle = state_where([](const msg::Summary& now) { return now.latest_sequence() > 0; });
  EXPECT_EQ(idle.state(), msg::MISSION_STATE_IDLE);
  EXPECT_EQ(idle.latest_sequence(), 1);
}

TEST_F(ApiTest, StartsAMissionAndWatchesItToItsEnd) {
  const std::uint32_t hop = library_id("hop");
  for (int flight = 0; flight < 2; ++flight) {
    const auto started = start(hop);
    EXPECT_EQ(started.header().code(), msg::RESULT_CODE_OK);
    EXPECT_EQ(started.outcome(), msg::OUTCOME_APPLIED);
    const msg::MissionChanged running = watch();
    EXPECT_EQ(running.state(), msg::MISSION_STATE_RUNNING);
    EXPECT_EQ(running.library_id(), hop);
    EXPECT_EQ(running.cause(), msg::MISSION_CAUSE_COMMAND);
    EXPECT_EQ(running.principal(), kClient);
    EXPECT_TRUE(statuses.empty());

    const msg::MissionChanged ended = watch();
    EXPECT_EQ(ended.state(), msg::MISSION_STATE_SUCCEEDED);
    EXPECT_EQ(ended.cause(), msg::MISSION_CAUSE_COMPLETED);
    ASSERT_GE(statuses.size(), 2);
    EXPECT_EQ(statuses.front().node(), "2");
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
  EXPECT_EQ(flying.active_node(), "5");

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
  EXPECT_EQ(state.summary().active_node(), "");
  EXPECT_EQ(start(library_id("hop")).outcome(), msg::OUTCOME_APPLIED);
}

TEST_F(ApiTest, ReportsAFailedMissionAndTheFallbackTree) {
  EXPECT_EQ(start(library_id("sink")).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  const msg::MissionChanged failed = watch();
  EXPECT_EQ(failed.state(), msg::MISSION_STATE_FAILED);
  EXPECT_EQ(failed.cause(), msg::MISSION_CAUSE_FAILED);
  EXPECT_EQ(failed.error().node(), "1");
  EXPECT_EQ(failed.error().type(), "PlatformReady");
  EXPECT_EQ(ask<msg::GetMissionStateReply>("execution/state").error().node(), "1");
  EXPECT_EQ(watch().cause(), msg::MISSION_CAUSE_FALLBACK);
  const msg::Summary recovering =
      summary_where([](const msg::Summary& last) { return last.fallback_active(); });
  EXPECT_EQ(recovering.state(), msg::MISSION_STATE_FAILED);
  const auto flying = ask<msg::GetMissionStateReply>("execution/state");
  EXPECT_EQ(flying.role(), "");
  msg::GetTreeRequest request;
  request.set_fallback(true);
  const msg::TreeDefinition away = ask<msg::GetTreeReply>("tree/get", request).tree();
  EXPECT_EQ(away.name(), "away");
  EXPECT_EQ(away.root().type(), "LocalMoveToWaypoint");
  EXPECT_TRUE(flying.nodes_of_fallback());
  ASSERT_EQ(flying.nodes_size(), 1);
  EXPECT_EQ(flying.nodes(0).node(), away.root().path());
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

TEST_F(ApiTest, ChangesAWaypointOfARunningMissionAndTheRestFliesOn) {
  const std::uint32_t route = library_id("route");
  EXPECT_EQ(tree(route), (std::pair{1U, std::vector<std::string>{"2", "3"}}));
  EXPECT_EQ(start(route).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  EXPECT_EQ(ask<msg::GetMissionStateReply>("execution/state").role(), "scout");

  msg::EditOp nearer;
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
  for (const msg::NodeStatusChanged& status : statuses) {
    EXPECT_EQ(status.status(), msg::NODE_STATUS_RUNNING) << status.node();
  }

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
  const auto replaced = edit(route, {remove, insert}, 1);
  EXPECT_EQ(replaced.header().code(), msg::RESULT_CODE_OK) << replaced.header().message();
  EXPECT_FALSE(replaced.live());
  EXPECT_EQ(std::vector(replaced.assigned().begin(), replaced.assigned().end()),
            (std::vector<std::string>{"4", "5"}));
  EXPECT_EQ(tree(route), (std::pair{2U, std::vector<std::string>{"4", "2"}}));
  const auto stale = edit(route, {insert}, 1);
  EXPECT_EQ(stale.header().code(), msg::RESULT_CODE_STALE_REVISION);
  EXPECT_EQ(stale.revision(), 2);
  EXPECT_EQ(stale.assigned_size(), 0);

  insert.mutable_insert()->mutable_node()->set_type("Nowhere");
  remove.mutable_remove()->set_node("2");
  const auto broken = edit(route, {remove, insert}, 2);
  EXPECT_EQ(broken.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_NE(broken.header().message().find("Nowhere"), std::string::npos);
  EXPECT_EQ(broken.assigned_size(), 0);
  remove.mutable_remove()->set_node("1");
  EXPECT_EQ(edit(route, {remove}, 2).header().code(), msg::RESULT_CODE_INVALID_ARGUMENT);
  msg::EditOp lost;
  lost.mutable_set()->set_node("3");
  *lost.mutable_set()->mutable_binding() = target(1);
  EXPECT_EQ(edit(route, {lost}, 2).header().code(), msg::RESULT_CODE_INVALID_ARGUMENT);
  lost.mutable_set()->set_node("2");
  lost.mutable_set()->mutable_binding()->mutable_literal()->set_string_value("north");
  EXPECT_EQ(edit(route, {lost}, 2).header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_EQ(edit(route, std::vector<msg::EditOp>(257), 2).header().code(),
            msg::RESULT_CODE_INVALID_ARGUMENT);
  std::vector<msg::EditOp> deeper(2);
  for (msg::EditOp& chain : deeper) {
    chain.mutable_insert()->set_parent("1");
    msg::NodeDefinition* node = chain.mutable_insert()->mutable_node();
    for (int level = 0; level < 60; ++level) {
      node->set_type("Sequence");
      node = node->add_children();
    }
  }
  deeper[1].mutable_insert()->set_parent("65");
  const auto deep = edit(route, deeper, 2);
  EXPECT_EQ(deep.header().code(), msg::RESULT_CODE_INVALID_ARGUMENT);
  EXPECT_NE(deep.header().message().find("100 levels"), std::string::npos);
  EXPECT_EQ(edit(route, {}, 2).revision(), 2);
  EXPECT_EQ(edit(99, {}, 1).header().code(), msg::RESULT_CODE_NOT_FOUND);
  EXPECT_EQ(tree(route), (std::pair{2U, std::vector<std::string>{"4", "2"}}));

  EXPECT_EQ(start(route).revision(), 2);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  EXPECT_EQ(summary_where([](const msg::Summary& last) {
              return !last.active_node().empty();
            }).active_node(),
            "5");
}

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
  ASSERT_EQ(kept->literal().struct_value().items_size(), 2);
  EXPECT_EQ(kept->literal().struct_value().items(0).float_value(), -2);
  EXPECT_EQ(kept->literal().struct_value().items(1).float_value(), 0);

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
  sent.set_port("bend");
  refused = edit(route, {insert}, 2);
  EXPECT_NE(refused.header().message().find("(Within): no port 'bend'"), std::string::npos)
      << refused.header().message();
}

TEST_F(ApiTest, AClientWithoutANameFollowsTheVehicleByItsKeys) {
  start(library_id("demo"));
  client.clear();
  msg::ReadKeysRequest request;
  request.add_keys("nav.position");
  request.add_keys("nav.depth");
  const auto first = ask<msg::ReadKeysReply>("blackboard/read", request);
  ASSERT_EQ(first.values_size(), 2);
  EXPECT_EQ(first.boot(), ask<msg::GetIdentityReply>("catalog/identity").boot());
  auto later = first;
  for (int tries = 0; tries < 100 && later.values(0).value().SerializeAsString() ==
                                         first.values(0).value().SerializeAsString();
       ++tries) {
    std::this_thread::sleep_for(100ms);
    later = ask<msg::ReadKeysReply>("blackboard/read", request);
  }
  EXPECT_GT(later.tick(), first.tick());
  EXPECT_NE(later.values(0).value().SerializeAsString(),
            first.values(0).value().SerializeAsString());
  EXPECT_LT(later.values(0).age_ms(), 1000);

  const auto listed = ask<msg::ListKeysReply>("catalog/keys");
  EXPECT_EQ(ask<msg::ReadKeysReply>("blackboard/read").values_size(), listed.keys_size());
  request.add_keys("nav.dept");
  EXPECT_EQ(ask<msg::ReadKeysReply>("blackboard/read", request).header().code(),
            msg::RESULT_CODE_NOT_FOUND);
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

TEST_F(ApiTest, RefusesABadValueInALiveEditAndTheMissionFliesOn) {
  const std::uint32_t route = library_id("route");
  EXPECT_EQ(start(route).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);

  const std::vector<std::pair<msg::PortBinding, std::string>> bad{
      {speed(-3), "node 3 (LocalMoveToWaypoint): port 'speed' must be a number above zero"},
      {speed(std::numeric_limits<double>::infinity()), "port 'speed' must be a number above zero"},
      {depth(-1), "port 'level' must be a 'depth' of 0 or more"}};
  for (const auto& [binding, why] : bad) {
    const auto refused =
        edit(route, {set("3", target(14)), set("2", binding), set("3", binding)}, 1);
    EXPECT_EQ(refused.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
    EXPECT_NE(refused.header().message().find(why), std::string::npos)
        << refused.header().message();
    EXPECT_FALSE(refused.live());
    EXPECT_EQ(refused.revision(), 1);
  }
  EXPECT_EQ(edit(route, {set("3", target(14))}, 1).revision(), 2);
  EXPECT_EQ(watch().cause(), msg::MISSION_CAUSE_EDITED);
  for (const msg::NodeStatusChanged& status : statuses) {
    EXPECT_EQ(status.status(), msg::NODE_STATUS_RUNNING) << status.node();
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
  msg::EditOp insert;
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
  EXPECT_TRUE(edit(route, {remove, set("4", successes(1))}, 2).live());
  const msg::MissionChanged changed = watch();
  EXPECT_EQ(changed.cause(), msg::MISSION_CAUSE_EDITED);
  EXPECT_EQ(changed.revision(), 3);
  EXPECT_EQ(changed.state(), msg::MISSION_STATE_RUNNING);
}

msg::StartMissionRequest loiter(std::uint32_t loiter_for, std::chrono::seconds time) {
  msg::StartMissionRequest request;
  request.set_library_id(loiter_for);
  const auto give = [&request](const std::string& port, const msg::PortBinding& bound) {
    msg::PortValue& argument = *request.add_arguments();
    argument.set_port(port);
    *argument.mutable_value() = bound.literal();
  };
  give("center", ApiTest::target(0));
  give("level", ApiTest::depth(0));
  give("seconds", ApiTest::speed(static_cast<double>(time.count())));
  return request;
}

TEST_F(ApiTest, FliesAMissionWithTheArgumentsOfItsStart) {
  const auto request = loiter(library_id("LoiterFor"), 2s);
  const auto begun = ask<msg::StartMissionReply>("execution/start", request);
  EXPECT_EQ(begun.outcome(), msg::OUTCOME_APPLIED) << begun.header().message();
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  const auto flying = ask<msg::GetMissionStateReply>("execution/state");
  ASSERT_EQ(flying.arguments_size(), 3);
  EXPECT_EQ(flying.arguments(2).port(), "seconds");
  EXPECT_EQ(flying.arguments(2).value().float_value(), 2);

  msg::StartMissionRequest longer = request;
  longer.mutable_arguments(2)->mutable_value()->set_float_value(500);
  EXPECT_EQ(ask<msg::StartMissionReply>("execution/start", longer).header().code(),
            msg::RESULT_CODE_BUSY);
  msg::PortBinding radius = speed(5);
  radius.set_port("radius");
  const auto edited = edit(request.library_id(), {set("3", radius)}, 1);
  EXPECT_TRUE(edited.live()) << edited.header().message();
  EXPECT_EQ(watch().cause(), msg::MISSION_CAUSE_EDITED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_SUCCEEDED);
  EXPECT_EQ(ask<msg::GetMissionStateReply>("execution/state").arguments_size(), 3);
}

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
    asked = first;
    const auto inserted = edit(route, {insert}, 1);
    EXPECT_EQ(inserted.header().code(), msg::RESULT_CODE_OK)
        << again << inserted.header().message();
    EXPECT_TRUE(inserted.live());
    EXPECT_EQ(inserted.revision(), 2);
    EXPECT_EQ(std::vector(inserted.assigned().begin(), inserted.assigned().end()),
              (std::vector<std::string>{"4"}));
    EXPECT_EQ(tree(route), (std::pair{2U, std::vector<std::string>{"2", "3", "4"}}));
  }
  EXPECT_EQ(edit(route, {insert}, 1).header().code(), msg::RESULT_CODE_STALE_REVISION);
  EXPECT_EQ(watch().cause(), msg::MISSION_CAUSE_EDITED);
}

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

TEST_F(ApiTest, ChangesControlOnceForARequestSentTwice) {
  const int first = asked;
  EXPECT_EQ(control(kClient).holder(), kClient);
  client = kLead;
  EXPECT_EQ(control(kLead).holder(), kLead);
  client = kClient;
  asked = first;
  EXPECT_EQ(control(kClient).holder(), kClient);
  EXPECT_EQ(ask<msg::GetMissionStateReply>("execution/state").summary().holder(), kLead);
  client = kLead;
  for (const int last = asked; const bool again : {false, true}) {
    asked = last;
    EXPECT_EQ(control(kClient).header().code(), msg::RESULT_CODE_OK) << again;
  }
}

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
  msg::ResultCode hand(std::string_view name, const std::string& holder) {
    client = name;
    return control(holder).header().code();
  }
  msg::Summary now() { return ask<msg::GetMissionStateReply>("execution/state").summary(); }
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

  EXPECT_EQ(hand(kLead, kLead), msg::RESULT_CODE_OK);
  EXPECT_NE(denied(kClient), "");
  for (const std::string& name : {kClient, std::string{"stranger"}, std::string{}}) {
    client = kLead;
    EXPECT_EQ(start(route).header().code(), msg::RESULT_CODE_OK);
    client = name;
    const auto stopped = ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
    EXPECT_EQ(stopped.outcome(), msg::OUTCOME_APPLIED) << name;
  }
  EXPECT_EQ(now().holder(), kLead);

  EXPECT_EQ(hand(kLead, kOther), msg::RESULT_CODE_OK);
  EXPECT_EQ(hand(kOther, ""), msg::RESULT_CODE_OK);
  EXPECT_NE(denied(kOther), "");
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

struct UnlistedTest : AuthorityTest {
  UnlistedTest() : AuthorityTest{"unlisted.yaml"} {}
};
TEST_F(UnlistedTest, ACoreWithoutAnAuthorityFileTakesReadsAndStopsOnly) {
  EXPECT_EQ(hand(kLead, kLead), msg::RESULT_CODE_PERMISSION_DENIED);
  EXPECT_TRUE(denied(kLead).starts_with("this Core has no authority file"));
  EXPECT_EQ((ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop").header().code()),
            msg::RESULT_CODE_OK);
}

struct ProvenTest : AuthorityTest {
  static std::string site() {
    const auto line = [](const std::string& name, const std::string& secret,
                         const std::string& may) {
      return std::format("  - {{ name: {}, role: {}, key: '{}' }}\n", name, may,
                         poseidon::triton::key_text(poseidon::triton::public_key(secret)));
    };
    std::ofstream{API_DIR "/proven_authority.yaml"}
        << "lease_seconds: 3\nalone_after_seconds: 4\nprincipals:\n" +
               line(kClient, kSecret, "operator") + line(kOther, kOthers, "operator") +
               line("agent", kAgents, "observer, act_alone: [execution/start]");
    return "proven.yaml";
  }
  ProvenTest() : AuthorityTest{site()} {
    std::ignore = lead.call<msg::GetIdentityReply>(kPrefix + "catalog/identity",
                                                   msg::GetIdentityRequest{}, 2s);
  }
  msg::ReplyHeader send_bytes(const std::string& operation, const std::string& bytes) {
    return query<msg::StartMissionReply>(zenoh::KeyExpr{kPrefix + operation}, bytes)
        .value_or(msg::StartMissionReply{})
        .header();
  }
  msg::StartMissionRequest a_start() const {
    msg::StartMissionRequest request;
    request.set_library_id(route);
    return request;
  }
  void take() const {
    msg::SetControlRequest request;
    request.set_holder(kClient);
    EXPECT_EQ(
        lead.call<msg::SetControlReply>(kPrefix + "authority/control", request, 2s).header().code(),
        msg::RESULT_CODE_OK);
  }
  static inline const std::string kSecret = std::string(32, 's');
  static inline const std::string kOthers = std::string(32, 'o');
  static inline const std::string kAgents = std::string(32, 'a');
  static inline const std::string kStart = "execution/start";
  Client lead{kClient, kSecret};
};

TEST_F(ProvenTest, ANameWithAKeyCommandsOnlyWithItsSecret) {
  EXPECT_EQ(hand(kClient, kClient), msg::RESULT_CODE_UNPROVEN);
  const Client wrong{kClient, kOthers};
  msg::SetControlRequest request;
  request.set_holder(kClient);
  EXPECT_EQ(
      wrong.call<msg::SetControlReply>(kPrefix + "authority/control", request, 2s).header().code(),
      msg::RESULT_CODE_UNPROVEN);
  take();
  EXPECT_EQ(lead.call<msg::StartMissionReply>(kPrefix + kStart, a_start(), 2s).outcome(),
            msg::OUTCOME_APPLIED);
}

TEST_F(ProvenTest, AStopNeedsNoProofAndThenNamesNobody) {
  take();
  std::ignore = lead.call<msg::StartMissionReply>(kPrefix + kStart, a_start(), 2s);
  EXPECT_EQ(watch().principal(), kClient);
  client = kClient;
  EXPECT_EQ((ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop").outcome()),
            msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().principal(), "");
}

TEST_F(ProvenTest, AnUnprovenStopHoldsOffWhoActsAlone) {
  const Client agent{"agent", kAgents};
  const auto starts = [&] {
    return agent.call<msg::StartMissionReply>(kPrefix + kStart, a_start(), 2s).header().code();
  };
  std::this_thread::sleep_for(4200ms);
  client = "agent";
  EXPECT_EQ(start(route).header().code(), msg::RESULT_CODE_UNPROVEN);
  EXPECT_EQ(starts(), msg::RESULT_CODE_OK);
  client = kClient;
  EXPECT_EQ((ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop").outcome()),
            msg::OUTCOME_APPLIED);
  EXPECT_EQ(starts(), msg::RESULT_CODE_PERMISSION_DENIED);
  std::this_thread::sleep_for(4200ms);
  EXPECT_EQ(starts(), msg::RESULT_CODE_OK);
}

TEST_F(ProvenTest, ARefusalStaysTheSameForTheSameBytes) {
  const std::string early = lead.sealed(kPrefix + kStart, a_start());
  EXPECT_EQ(send_bytes(kStart, early).code(), msg::RESULT_CODE_PERMISSION_DENIED);
  take();
  EXPECT_EQ(send_bytes(kStart, early).code(), msg::RESULT_CODE_PERMISSION_DENIED);
  EXPECT_EQ(now().state(), msg::MISSION_STATE_IDLE);
}

TEST_F(ProvenTest, TheSameBytesWorkOnceAndForOneOperation) {
  take();
  msg::DeleteTreeRequest nothing;
  nothing.set_name("no-such");
  const std::string refused = lead.sealed(kPrefix + "library/delete", nothing);
  EXPECT_EQ(send_bytes("library/delete", refused).code(), msg::RESULT_CODE_NOT_FOUND);
  EXPECT_EQ(send_bytes("library/delete", refused).code(), msg::RESULT_CODE_NOT_FOUND);
  const std::string begun = lead.sealed(kPrefix + kStart, a_start());
  EXPECT_EQ(send_bytes("library/save", begun).code(), msg::RESULT_CODE_UNPROVEN);
  EXPECT_EQ(send_bytes(kStart, begun).code(), msg::RESULT_CODE_OK);
  EXPECT_EQ(send_bytes(kStart, begun).code(), msg::RESULT_CODE_OK) << "from memory";
}

TEST_F(ProvenTest, ASecondHeaderGivesNoOtherName) {
  take();
  msg::StartMissionRequest mine = a_start();
  mine.mutable_header()->set_principal(kOther);
  mine.mutable_header()->set_request_id(std::string(16, 'x'));
  client = kOther;
  mine.mutable_header()->set_challenge(
      ask<msg::GetIdentityReply>("catalog/identity").header().challenge());
  msg::StartMissionRequest theirs;
  theirs.mutable_header()->set_principal(kClient);
  const std::string bytes = mine.SerializeAsString();
  EXPECT_EQ(send_bytes(kStart, poseidon::triton::proven(kPrefix + kStart, bytes, kOthers)).code(),
            msg::RESULT_CODE_PERMISSION_DENIED);
  EXPECT_EQ(send_bytes(kStart, poseidon::triton::proven(
                                   kPrefix + kStart, bytes + theirs.SerializeAsString(), kOthers))
                .code(),
            msg::RESULT_CODE_UNPROVEN);
}

TEST_F(ProvenTest, CopiedBytesRenewNoLease) {
  take();
  const std::string renewal = lead.sealed(kPrefix + "authority/renew", msg::RenewControlRequest{});
  const std::string list = lead.sealed(kPrefix + "library/list", msg::ListSavedTreesRequest{});
  for (int copy = 0; copy < 9; ++copy) {
    EXPECT_EQ(send_bytes("authority/renew", renewal).code(), msg::RESULT_CODE_OK);
    EXPECT_EQ(send_bytes("library/list", list).code(), msg::RESULT_CODE_OK);
    std::this_thread::sleep_for(400ms);
  }
  EXPECT_EQ(now().lease(), msg::LEASE_LAPSED);
}

TEST_F(ProvenTest, NothingUnprovenRenewsALease) {
  take();
  client = kClient;
  for (int renewal = 0; renewal < 8; ++renewal) {
    std::this_thread::sleep_for(500ms);
    EXPECT_EQ(
        (ask<msg::RenewControlReply, msg::RenewControlRequest>("authority/renew").header().code()),
        msg::RESULT_CODE_UNPROVEN);
  }
  EXPECT_EQ(now().lease(), msg::LEASE_LAPSED);
}

struct LeaseTest : AuthorityTest {
  LeaseTest() : AuthorityTest{"brief.yaml", true} {}
};
TEST_F(LeaseTest, ASuccessorTakesOverFromAStationThatWentSilentAndTheMissionFliesOn) {
  EXPECT_EQ(handoff().lease(), msg::LEASE_HELD);
  EXPECT_EQ(denied(kClient), "");
  for (int renewal = 0; renewal < 5; ++renewal) {
    std::this_thread::sleep_for(800ms);
    const auto kept = ask<msg::RenewControlReply, msg::RenewControlRequest>("authority/renew");
    EXPECT_EQ(kept.header().code(), msg::RESULT_CODE_OK);
    EXPECT_EQ(kept.lease_ms(), 3000);
  }
  EXPECT_EQ(hand(kOther, kOther), msg::RESULT_CODE_PERMISSION_DENIED);

  const msg::ControlChanged lapsed = handoff();
  EXPECT_EQ(lapsed.lease(), msg::LEASE_LAPSED);
  EXPECT_EQ(lapsed.holder(), kClient);
  EXPECT_EQ(lapsed.principal(), "");
  EXPECT_EQ(summary_where([](const msg::Summary& last) {
              return last.lease() == msg::LEASE_LAPSED;
            }).state(),
            msg::MISSION_STATE_RUNNING);
  EXPECT_EQ(hand(kThird, kThird), msg::RESULT_CODE_PERMISSION_DENIED);
  EXPECT_TRUE(denied(kOther).ends_with("has gone silent: take it first"));
  EXPECT_EQ(hand(kOther, kOther), msg::RESULT_CODE_OK);
  client = kClient;
  const auto lost = ask<msg::RenewControlReply, msg::RenewControlRequest>("authority/renew");
  EXPECT_EQ(lost.header().code(), msg::RESULT_CODE_PERMISSION_DENIED);
  EXPECT_EQ(lost.holder(), kOther);
  EXPECT_EQ(now().state(), msg::MISSION_STATE_RUNNING);
}

TEST_F(LeaseTest, ALapseNamesNobodyWhoeverIsRefusedMeanwhile) {
  EXPECT_EQ(handoff().principal(), kClient);
  for (int tries = 0; tries < 80; ++tries) {
    hand("x\nauv1: stopped", kThird);
    std::this_thread::sleep_for(50ms);
  }
  const msg::ControlChanged lapsed = handoff();
  EXPECT_EQ(lapsed.lease(), msg::LEASE_LAPSED);
  EXPECT_EQ(lapsed.principal(), "");
}

TEST_F(LeaseTest, ACoreThatStoodStillTakesControlFromNobody) {
  EXPECT_EQ(handoff().lease(), msg::LEASE_HELD);
  core.freeze();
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

struct RightsTest : AuthorityTest {
  RightsTest() : AuthorityTest{"agent.yaml"} {}
};
TEST_F(RightsTest, ActsAloneOnlyOnceNobodyIsInControlAndAStopHoldsItOff) {
  EXPECT_EQ(now().lease(), msg::LEASE_UNHELD);
  EXPECT_NE(denied("agent"), "");
  EXPECT_EQ(hand(kClient, kClient), msg::RESULT_CODE_OK);
  EXPECT_EQ(handoff().lease(), msg::LEASE_HELD);
  EXPECT_NE(denied("agent"), "");
  EXPECT_EQ(handoff().lease(), msg::LEASE_LAPSED);
  EXPECT_NE(denied("agent"), "");
  std::this_thread::sleep_for(1500ms);
  EXPECT_EQ(denied("agent"), "");
  EXPECT_EQ(now().state(), msg::MISSION_STATE_RUNNING);
  EXPECT_EQ(now().holder(), kClient);

  client = "stranger";
  ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_NE(denied("agent"), "");
  core.freeze();
  std::this_thread::sleep_for(4200ms);
  kill(core.pid, SIGCONT);
  EXPECT_NE(denied("agent"), "");
  std::this_thread::sleep_for(4200ms);
  EXPECT_EQ(denied("agent"), "");
  EXPECT_EQ(hand(kClient, kClient), msg::RESULT_CODE_OK);
  EXPECT_NE(denied("agent"), "");
}

TEST_F(ApiTest, StopsAtOnceBehindAQueueOfLiveEditsAndWithoutAHeader) {
  const std::uint32_t route = library_id("route");
  EXPECT_EQ(start(route).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  msg::EditTreeRequest request;
  request.mutable_header()->set_principal(kClient);
  request.set_library_id(route);
  request.add_ops()->mutable_set()->set_node("3");
  std::vector<zenoh::channels::FifoHandler<zenoh::Reply>> edits;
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
  EXPECT_LT(std::chrono::steady_clock::now() - sent, 1s);
  EXPECT_EQ(stopped.header().code(), msg::RESULT_CODE_OK);
  EXPECT_EQ(stopped.outcome(), msg::OUTCOME_APPLIED);
  msg::MissionChanged change = watch();
  while (change.cause() == msg::MISSION_CAUSE_EDITED) {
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

TEST_F(ApiTest, RefusesALargeRequestWithoutReadingIt) {
  const std::uint32_t route = library_id("route");
  EXPECT_EQ(start(route).outcome(), msg::OUTCOME_APPLIED);
  msg::PortBinding binding = target(14);
  binding.set_key(std::string(1'048'576, 'k'));
  const auto refused = edit(route, {set("3", binding)}, 1);
  EXPECT_EQ(refused.header().code(), msg::RESULT_CODE_INVALID_ARGUMENT);
  EXPECT_TRUE(refused.header().message().ends_with(" bytes, and tree/edit takes at most 1048576"))
      << refused.header().message();
  binding.set_key(std::string(1'000'000, 'k'));
  EXPECT_EQ(edit(route, {set("3", binding)}, 1).header().code(),
            msg::RESULT_CODE_VALIDATION_FAILED);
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
                                         std::string(17'000'000, 'x')));
  EXPECT_EQ(ask<msg::GetMissionStateReply>("execution/state").summary().state(),
            msg::MISSION_STATE_RUNNING);
}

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

struct HungTest : ApiTest {
  explicit HungTest(const std::string& platform = "platform.yaml")
      : ApiTest{{.dir = HUNG_DIR, .plugins = HUNG_DIR "/plugins", .platform = platform}} {}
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
  void fly_and_hang() {
    EXPECT_EQ(start(library_id("slow")).outcome(), msg::OUTCOME_APPLIED);
    EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
    EXPECT_FALSE(query<msg::EditTreeReply>(zenoh::KeyExpr{kPrefix + "tree/edit"},
                                           trap(13).SerializeAsString()));
  }
};
struct BusyLeaseTest : HungTest {
  BusyLeaseTest() : HungTest{"brief.yaml"} {}
};
TEST_F(BusyLeaseTest, NobodyTakesControlFromAHolderWhoseRequestStillWaits) {
  const auto held = send("tree/edit", trap(4000));
  std::this_thread::sleep_for(2s);
  msg::ListNodesRequest read;
  read.mutable_header()->set_principal(kClient);
  read.mutable_header()->set_request_id(std::string(16, 'r'));
  const auto waits = send("catalog/nodes", read);
  std::this_thread::sleep_for(1500ms);
  client = kOther;
  EXPECT_EQ(control(kOther).header().code(), msg::RESULT_CODE_PERMISSION_DENIED);
  EXPECT_EQ(received<msg::ListNodesReply>(waits).header().code(), msg::RESULT_CODE_OK);
}

TEST_F(BusyLeaseTest, ASilentHolderLosesControlWhileTheApiThreadIsBusy) {
  const auto held = send("tree/edit", trap(4000));
  std::this_thread::sleep_for(3200ms);
  client = kOther;
  EXPECT_EQ(control(kOther).header().code(), msg::RESULT_CODE_OK);
}

struct SlowSaveTest : HungTest {
  SlowSaveTest() : HungTest{"keeps.yaml"} {}
};
struct SlowStartTest : HungTest {
  SlowStartTest() : HungTest{"slow_start.yaml"} {}
};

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

TEST_F(SlowSaveTest, KeepsTickingWhileASaveCompiles) {
  std::uint32_t faults = 0;
  std::uint32_t saves = 0;
  while (faults >= saves && saves < 5) {
    msg::SaveTreeRequest request;
    request.set_file(std::format(
        "poseidon: 1\ntree: late{}\nroot: {{ type: Slow, ports: {{ trap: 400 }} }}\n", ++saves));
    const auto began = std::chrono::steady_clock::now();
    const auto saved = ask<msg::SaveTreeReply>("library/save", request);
    EXPECT_GE(std::chrono::steady_clock::now() - began, 400ms);
    EXPECT_EQ(saved.header().code(), msg::RESULT_CODE_OK) << saved.header().message();
    std::this_thread::sleep_for(200ms);
    faults = ask<msg::GetMissionStateReply>("execution/state").summary().fault_count();
  }
  EXPECT_LT(faults, saves);
}

TEST_F(HungTest, EndsTheCoreWhoseApiHangs) {
  fly_and_hang();
  const auto asked_at = std::chrono::steady_clock::now();
  EXPECT_EQ(api.cores().size(), 1);
  EXPECT_LT(std::chrono::steady_clock::now() - asked_at, 1s);
  EXPECT_FALSE(query<msg::StopMissionReply>(zenoh::KeyExpr{kPrefix + "execution/stop"}, ""));
  EXPECT_TRUE(refused_as.empty());
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_STOPPED);
  const int status = core.ended();
  EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT) << status;
}

TEST_F(HungTest, StopsTheMissionBeforeItWaitsForTheApi) {
  std::filesystem::remove("stopped");
  fly_and_hang();
  kill(core.pid, SIGTERM);
  const int status = core.ended();
  EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT) << status;
  EXPECT_TRUE(std::filesystem::exists("stopped"));
}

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

TEST_F(HungTest, AnswersReadsWhileATickIsSlow) {
  EXPECT_EQ(start(library_id("slow")).outcome(), msg::OUTCOME_APPLIED);
  const auto asked_at = std::chrono::steady_clock::now();
  for (int reads = 0; reads < 20; ++reads) {
    EXPECT_EQ(ask<msg::GetMissionStateReply>("execution/state").summary().state(),
              msg::MISSION_STATE_RUNNING);
  }
  EXPECT_LT(std::chrono::steady_clock::now() - asked_at, 2s);
  const auto stopped = ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_EQ(stopped.outcome(), msg::OUTCOME_APPLIED);
}

TEST_F(HungTest, OutlivesAClientThatStopsReading) {
  msg::EditTreeRequest request;
  request.mutable_header()->set_principal(kOther);
  request.set_library_id(library_id("slow"));
  request.set_base_revision(1);
  msg::PortBinding nowhere;
  nowhere.set_port(std::string(1'000'000, 'p'));
  nowhere.set_key("key");
  *request.add_ops() = set("1", nowhere);
  static std::latch over{1};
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
  for (int reads = 0; reads < 40; ++reads) {
    ask<msg::GetIdentityReply>("catalog/identity");
    std::this_thread::sleep_for(100ms);
  }
  over.count_down();
}

TEST_F(HungTest, EndsTheCoreWhoseNodeHangsAsTheCoreShutsDown) {
  EXPECT_EQ(start(library_id("linger")).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  kill(core.pid, SIGTERM);
  const int status = core.ended();
  EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT) << status;
}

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

TEST_F(HungTest, RefusesAMissionWithANodeThatIsNotWhatItsManifestSays) {
  const auto refused = start(library_id("sneak"));
  EXPECT_EQ(refused.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_EQ(refused.header().message(),
            "node type 'Mislabelled': its manifest lists other ports than its class declares\n");
  EXPECT_EQ(start(library_id("slow")).outcome(), msg::OUTCOME_APPLIED);
  const auto stopped = ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_EQ(stopped.outcome(), msg::OUTCOME_APPLIED);
}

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
    std::ofstream{HUNG_DIR "/kept/interrupted"} << "0 route fallback\n"
                                                << Sighting::now().text() << '\n';
    return HUNG_DIR;
  }
  std::string note() { return ask<msg::GetMissionStateReply>("execution/state").restart_note(); }
  static constexpr const char* kAwake = "awake";
  static constexpr const char* kTuned = "tuned";
};
struct LateForTwoTest : LateTest {
  LateForTwoTest() : LateTest{"late_for_two.yaml"} {}
};

TEST_F(LateForTwoTest, NamesAllTheTelemetryThatIsMissing) {
  EXPECT_TRUE(note().ends_with("held at first for 'example.awake', 'example.tuned', 10 s at most"))
      << note();
}

TEST_F(LateTest, TheFallbackTreeWaitsForTheTelemetryItReadsAndForNoOther) {
  EXPECT_EQ(note(),
            "a restart of the Core interrupted mission 'route': the fallback tree took over, held "
            "at first for 'example.awake', 10 s at most");
  std::this_thread::sleep_for(500ms);
  const auto last = [](const msg::Summary&) { return true; };
  EXPECT_TRUE(state_where(last).fallback_active());
  EXPECT_EQ(state_where(last).active_node(), "");
  std::ofstream{kAwake} << "now";
  const auto runs = [](const msg::Summary& now) { return !now.active_node().empty(); };
  EXPECT_NE(state_where(runs).active_node(), "");
  std::this_thread::sleep_for(500ms);
  EXPECT_TRUE(state_where(last).fallback_active());
}

TEST_F(LateTest, TheFallbackTreeFliesWithoutTelemetryAtTheEndOfTheWait) {
  const auto begin = std::chrono::steady_clock::now();
  const msg::Summary after =
      state_where([](const msg::Summary& last) { return last.fault_count() > 2; });
  EXPECT_GT(std::chrono::steady_clock::now() - begin, 5s);
  EXPECT_FALSE(after.fallback_active());
}

TEST_F(LateTest, AStopEndsTheWaitForTelemetry) {
  const auto stopped = ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_EQ(stopped.outcome(), msg::OUTCOME_APPLIED);
  std::ofstream{kAwake} << "now";
  std::this_thread::sleep_for(500ms);
  EXPECT_FALSE(state_where([](const msg::Summary&) { return true; }).fallback_active());
}

TEST_F(ApiTest, ChecksAFileForAClientThatMayOnlyReadThoughNoneCanBeSaved) {
  client = "nobody";
  msg::CheckTreeRequest request;
  request.set_file(
      "poseidon: 1\ntree: draft\n"
      "root:\n  type: LocalMoveToWaypoint\n"
      "  ports: { target: { north: 5, east: 0 }, level: { depth: 0 } }\n");
  EXPECT_EQ(ask<msg::CheckTreeReply>("library/check", request).header().code(),
            msg::RESULT_CODE_OK);
  request.set_file("poseidon: 1\ntree: draft\nroot: { type: Nowhere, id: 4 }\n");
  const auto refused = ask<msg::CheckTreeReply>("library/check", request);
  EXPECT_EQ(refused.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_TRUE(refused.header().message().contains("node 4 (Nowhere)"))
      << refused.header().message();
  EXPECT_EQ(library_id("draft"), 0);
}

TEST_F(ApiTest, RefusesToSaveWithoutAFolder) {
  const auto refused = ask<msg::SaveTreeReply, msg::SaveTreeRequest>("library/save");
  EXPECT_EQ(refused.header().code(), msg::RESULT_CODE_NOT_WRITABLE);
}

const std::string kRecord = API_DIR "/state/interrupted";
const std::string kDraft = API_DIR "/state/saving.new";
struct RestartTest : ApiTest {
  explicit RestartTest(const std::string& platform = "restart.yaml")
      : ApiTest{fresh(platform)}, site{.dir = API_DIR, .plugins = PLUGINS, .platform = platform} {}
  static Site fresh(const std::string& platform) {
    std::filesystem::remove(kRecord);
    std::filesystem::remove(kDraft);
    std::filesystem::remove_all(API_DIR "/state/names");
    std::filesystem::remove_all(API_DIR "/state/revisions");
    return {.dir = API_DIR, .plugins = PLUGINS, .platform = platform};
  }
  msg::Summary restart(Core& running, int signal = SIGKILL) {
    kill(running.pid, signal);
    running.ended();
    next_core = std::make_unique<Core>(site);
    const auto back = state_where([](const msg::Summary& last) { return last.fault_count() > 0; });
    EXPECT_EQ(back.holder(), "");
    EXPECT_EQ(control(client).header().code(), msg::RESULT_CODE_OK);
    return back;
  }
  std::string note() { return ask<msg::GetMissionStateReply>("execution/state").restart_note(); }
  std::string reason() {
    return ask<msg::GetMissionStateReply>("execution/state").error().message();
  }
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
  static std::string record() {
    std::ifstream file{kRecord};
    return {std::istreambuf_iterator<char>{file}, {}};
  }
  msg::Summary restart_having_last_flown(Core& running, const Sighting& seen) {
    kill(running.pid, SIGKILL);
    running.ended();
    std::istringstream left{record()};
    std::string first;
    std::string last_seen;
    std::getline(std::getline(left, first), last_seen);
    EXPECT_TRUE(Sighting::from_text(last_seen)) << last_seen;
    std::ofstream{kRecord} << first << '\n' << seen.text() << '\n' << left.rdbuf();
    next_core = std::make_unique<Core>(site);
    return state_where([](const msg::Summary& last) { return last.fault_count() > 0; });
  }
  static Sighting seconds_ago(int seconds) {
    Sighting seen = Sighting::now();
    seen.wall_seconds -= seconds;
    seen.seconds_since_boot -= seconds;
    return seen;
  }
  static bool goes_on(const msg::Summary& last) {
    return last.state() == msg::MISSION_STATE_RUNNING;
  }
  static constexpr const char* kGoesOn =
      "a restart of the Core interrupted mission 'route': it went on where it was";
  static constexpr const char* kUncounted =
      "a restart of the Core interrupted mission 'route': what is on record may be old, and the "
      "fallback tree took over. This restart could not be counted: check the disk of the 'state' "
      "folder";
  static constexpr const char* kStillIdle =
      "a restart of the Core interrupted mission 'route': an earlier start left it idle, and its "
      "log says why. The Core stays idle. Start a mission to fly again";
  Site site;
  std::unique_ptr<Core> next_core;
};
struct IdleRestartTest : RestartTest {
  IdleRestartTest() : RestartTest{"idle.yaml"} {}
};

TEST_F(RestartTest, GoesOnWithTheMissionAtTheLegItWasOn) {
  const auto first_leg = [this] {
    const auto nodes = ask<msg::GetMissionStateReply>("execution/state").nodes();
    const auto leg = std::ranges::find(nodes, "2", &msg::NodeStatusChanged::node);
    return leg == nodes.end() ? msg::NODE_STATUS_UNSPECIFIED : leg->status();
  };
  fly();
  const std::uint32_t route = library_id("route");
  EXPECT_TRUE(state_where([](const msg::Summary& last) {
                return last.active_node() == "3";
              }).active_node() == "3");
  const auto saved = [] { return record().contains("success"); };
  state_where([&saved](const msg::Summary&) { return saved(); });
  ASSERT_TRUE(saved()) << record();

  const msg::Summary back = restart(core);
  EXPECT_EQ(back.fault_count(), 1);
  EXPECT_EQ(back.state(), msg::MISSION_STATE_RUNNING);
  EXPECT_FALSE(back.fallback_active());
  EXPECT_EQ(back.library_id(), route);
  EXPECT_EQ(note(), kGoesOn);
  EXPECT_EQ(state_where([](const msg::Summary& last) {
              return !last.active_node().empty();
            }).active_node(),
            "3");
  EXPECT_EQ(first_leg(), msg::NODE_STATUS_SUCCESS);
  EXPECT_EQ(recorded(), "1 " + newest("route"));
  EXPECT_EQ(
      ask<msg::CleanLibraryReply>("library/clean", msg::CleanLibraryRequest{}).header().code(),
      msg::RESULT_CODE_BUSY);
  EXPECT_TRUE(edit(route, {set("3", target(14))}, 1).live());

  const auto stopped = ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_EQ(stopped.outcome(), msg::OUTCOME_APPLIED);
  EXPECT_FALSE(std::filesystem::exists(kRecord));
}

TEST_F(RestartTest, GoesOnWithAMissionAsItWasEditedInFlight) {
  fly();
  const int listed = ask<msg::ListSavedTreesReply>("library/list").trees_size();
  const std::uint32_t route = library_id("route");
  msg::EditOp more;
  more.mutable_insert()->set_parent("1");
  more.mutable_insert()->set_position(2);
  *more.mutable_insert()->mutable_node() = leg(600);
  const auto edited = edit(route, {set("3", target(400)), more}, 1);
  ASSERT_TRUE(edited.live()) << edited.header().message();
  const auto flying = tree(route);
  EXPECT_EQ(flying, (std::pair{2U, std::vector<std::string>{"2", "3", "4"}}));
  const std::string on_record = recorded();
  EXPECT_TRUE(on_record.ends_with(" edited " + newest("route").substr(6))) << on_record;
  state_where([](const msg::Summary& last) { return last.active_node() == "3"; });
  state_where([](const msg::Summary&) { return record().contains("success"); });
  ASSERT_TRUE(record().contains("success")) << record();

  const msg::Summary back = restart(core);
  EXPECT_EQ(back.fault_count(), 1);
  EXPECT_EQ(back.state(), msg::MISSION_STATE_RUNNING);
  EXPECT_FALSE(back.fallback_active());
  EXPECT_EQ(back.library_id(), route);
  EXPECT_EQ(back.revision(), 2);
  EXPECT_EQ(note(),
            "a restart of the Core interrupted mission 'route', edited since its save: it went on "
            "where it was");
  EXPECT_EQ(tree(route), flying);
  EXPECT_EQ(state_where([](const msg::Summary& last) {
              return !last.active_node().empty();
            }).active_node(),
            "3");
  EXPECT_EQ(recorded(), "1" + on_record.substr(1));
  EXPECT_EQ(ask<msg::ListSavedTreesReply>("library/list").trees_size(), listed);

  EXPECT_TRUE(edit(route, {set("4", target(700))}, 2).live());
  EXPECT_NE(recorded().substr(1), on_record.substr(1));
  EXPECT_TRUE(goes_on(restart(*next_core)));
  EXPECT_EQ(tree(route).second, flying.second);
}

TEST_F(RestartTest, GoesOnWithAMissionThatWasEditedBeforeItsStart) {
  const std::uint32_t route = library_id("route");
  EXPECT_FALSE(edit(route, {set("3", target(14))}, 1).live());
  fly();
  EXPECT_TRUE(recorded().contains(" edited "));
  const msg::Summary back = restart(core);
  EXPECT_TRUE(goes_on(back));
  EXPECT_EQ(back.revision(), 2);
}

TEST_F(RestartTest, FliesTheFallbackTreeWhenTheEditsCouldNotBeSaved) {
  const std::filesystem::path revisions = API_DIR "/state/revisions";
  fly();
  std::filesystem::remove_all(revisions);
  std::ofstream{revisions} << "no folder";
  EXPECT_TRUE(edit(library_id("route"), {set("3", target(14))}, 1).live());
  EXPECT_EQ(recorded(), "0 route edited " + newest("route").substr(6));
  EXPECT_GT(
      state_where([](const msg::Summary& last) { return last.fault_count() > 0; }).fault_count(),
      0);
  EXPECT_TRUE(restart(core).fallback_active());
  EXPECT_EQ(note(),
            "a restart of the Core interrupted mission 'route', edited since its save: its edits "
            "could not be saved, and the fallback tree took over. A start flies it without its "
            "edits");
  EXPECT_EQ(reason(), "a restart of the Core interrupted it");
  EXPECT_EQ(recorded(), "0 route edited " + newest("route").substr(6) + " fallback");
  EXPECT_TRUE(restart(*next_core).fallback_active());
  EXPECT_EQ(note(),
            "a restart of the Core interrupted mission 'route', edited since its save: the "
            "fallback tree took over. A start flies it without its edits");
  EXPECT_EQ(reason(),
            "it failed before the last restart of the Core, and why is not known any more");
  EXPECT_EQ(recorded(), "1 route edited " + newest("route").substr(6) + " fallback");
}

TEST_F(RestartTest, EditsThatASaveDroppedStayGoneAfterTheNextRestart) {
  const std::uint32_t route = library_id("route");
  fly();
  EXPECT_TRUE(edit(route, {set("3", target(400))}, 1).live());
  restart_having_last_flown(core, seconds_ago(47 * 60));
  EXPECT_EQ(tree(route).first, 2);
  EXPECT_EQ(control(client).header().code(), msg::RESULT_CODE_OK);
  EXPECT_FALSE(edit(route, {set("3", target(300))}, 2).live());
  EXPECT_EQ(tree(route).first, 3);
  msg::GetSavedTreeRequest file;
  file.set_hash(poseidon::from_hex(newest("route").substr(6)));
  msg::SaveTreeRequest same;
  same.set_file(ask<msg::GetSavedTreeReply>("library/get", file).file());
  EXPECT_EQ(ask<msg::SaveTreeReply>("library/save", same).header().code(), msg::RESULT_CODE_OK);
  EXPECT_EQ(tree(route).first, 1);
  state_where([](const msg::Summary&) { return !recorded().contains("edited"); });
  EXPECT_EQ(recorded(), "4 " + newest("route"));
  restart(*next_core);
  EXPECT_EQ(note(), kStillIdle);
  EXPECT_EQ(tree(route).first, 1);
}

TEST_F(RestartTest, SaysWhileItWaitsIfAStartFliesTheEdits) {
  const std::uint32_t route = library_id("route");
  fly();
  EXPECT_TRUE(edit(route, {set("3", target(400))}, 1).live());
  const auto flying = tree(route);
  restart_having_last_flown(core, seconds_ago(47 * 60));
  const std::string with_edits =
      std::format(". `poseidon start {}` flies it with its edits", route);
  EXPECT_TRUE(note().ends_with(with_edits)) << note();
  restart(*next_core);
  EXPECT_TRUE(note().ends_with(with_edits)) << note();
  EXPECT_EQ(tree(route), flying);

  std::filesystem::remove(API_DIR "/state/revisions/" + recorded().substr(8, 64) + ".yaml");
  restart(*next_core);
  EXPECT_TRUE(note().ends_with(". A start flies it without its edits")) << note();
  EXPECT_EQ(tree(route).first, 1);
}

TEST_F(RestartTest, FliesTheFallbackTreeWhenTheProgressOnRecordIsDamaged) {
  fly();
  const std::string damaged =
      "0 " + newest("route") + "\n" + Sighting::now().text() + "\n{ arguments: {";
  kill(core.pid, SIGKILL);
  core.ended();
  std::ofstream{kRecord} << damaged;
  next_core = std::make_unique<Core>(site);
  EXPECT_TRUE(state_where([](const msg::Summary& last) {
                return last.fault_count() > 0;
              }).fallback_active());
  EXPECT_TRUE(note().contains("the progress on record cannot be read")) << note();
}

TEST_F(RestartTest, GoesOnWithAMissionThatLastFlewAShortTimeAgo) {
  fly();
  EXPECT_TRUE(goes_on(restart_having_last_flown(core, seconds_ago(240))));
  EXPECT_EQ(note(), kGoesOn);
}

TEST_F(RestartTest, WaitsWithAMissionThatLastFlewLongAgo) {
  fly();
  const msg::Summary back = restart_having_last_flown(core, seconds_ago(47 * 60));
  EXPECT_EQ(back.state(), msg::MISSION_STATE_IDLE);
  EXPECT_FALSE(back.fallback_active());
  EXPECT_EQ(note(),
            "a restart of the Core interrupted mission 'route': it was last seen flying over 47 "
            "min ago, and "
            "after 5 min nothing flies by itself. The Core stays idle. Start a mission to fly "
            "again");
  EXPECT_FALSE(goes_on(restart(*next_core)));
  EXPECT_EQ(note(), kStillIdle);
  EXPECT_EQ(start(library_id("route")).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_TRUE(goes_on(restart(*next_core)));
}

TEST_F(RestartTest, SaysInHoursOrDaysThatAMissionLastFlewVeryLongAgo) {
  for (const auto& [hours, words] : {std::pair{3, "over 3 h ago"}, {49, "over 2 days ago"}}) {
    std::ofstream{kRecord} << "0 route\n" << seconds_ago(hours * 3600).text() << '\n';
    restart(next_core ? *next_core : core);
    EXPECT_TRUE(note().contains(words)) << note();
  }
}

TEST_F(RestartTest, WaitsWithAFallbackTreeThatLastFlewLongAgo) {
  EXPECT_EQ(start(library_id("sink")).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_TRUE(state_where([](const msg::Summary& last) {
                return last.fallback_active();
              }).fallback_active());
  const msg::Summary back = restart_having_last_flown(core, seconds_ago(301));
  EXPECT_FALSE(back.fallback_active());
  EXPECT_EQ(back.state(), msg::MISSION_STATE_IDLE);
  EXPECT_TRUE(note().contains("it was last seen flying over 5 min ago")) << note();
}

TEST_F(RestartTest, WaitsWhenTheClockWentBackWhileTheComputerWasOff) {
  fly();
  Sighting ahead = seconds_ago(-3600);
  ahead.boot_id = "another";
  const msg::Summary back = restart_having_last_flown(core, ahead);
  EXPECT_EQ(back.state(), msg::MISSION_STATE_IDLE);
  EXPECT_FALSE(back.fallback_active());
  EXPECT_EQ(note(),
            "a restart of the Core interrupted mission 'route': how long ago cannot be known, as "
            "by its clock this computer was off for less than 10 s, as if the clock had stood "
            "still. The Core stays idle. Start a mission to fly again");
}

TEST_F(RestartTest, CountsTheRestartsOfEachMissionByItself) {
  fly();
  EXPECT_TRUE(goes_on(restart(core)));
  EXPECT_EQ(recorded(), "1 " + newest("route"));
  ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_EQ(start(library_id("demo")).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(recorded(), "0 " + newest("demo"));
  kill(next_core->pid, SIGTERM);
  EXPECT_EQ(next_core->ended(), 0);
  EXPECT_FALSE(std::filesystem::exists(kRecord));
}

class HungDisk {
 public:
  HungDisk() {
    std::filesystem::remove(kPipe);
    std::filesystem::remove(kDraft);
    mkfifo(kDraft.c_str(), S_IRUSR | S_IWUSR);
  }
  void wait_for_a_write() { reader_.open(kDraft); }
  void answer(const std::string& record) {
    std::filesystem::rename(kDraft, kPipe);
    std::ofstream{kDraft} << record;
    freed_.open(kPipe);
  }

 private:
  inline static const std::string kPipe = API_DIR "/state/pipe";
  std::ifstream reader_;
  std::fstream freed_;
};

TEST_F(RestartTest, ALiveEditIsAnsweredOnceItIsOnRecord) {
  fly();
  HungDisk disk;
  const auto asked = std::chrono::steady_clock::now();
  EXPECT_TRUE(edit(library_id("route"), {set("3", target(14))}, 1).live());
  EXPECT_GT(std::chrono::steady_clock::now() - asked, 500ms);
  disk.answer("0 route\n");
}

TEST_F(RestartTest, FliesTheFallbackTreeWhileTheDiskHangs) {
  fly();
  const std::string counted = "0 " + newest("route") + " fallback";
  HungDisk disk;
  EXPECT_TRUE(restart(core).fallback_active());
  EXPECT_EQ(note(), kUncounted);
  EXPECT_NE(recorded(), counted);
  disk.answer(counted + "\n");
}

TEST_F(RestartTest, FliesTheFallbackTreeAtEachRestartWhileTheDiskRefusesTheCount) {
  fly();
  std::filesystem::create_directory(kDraft);
  EXPECT_TRUE(restart(core).fallback_active());
  EXPECT_EQ(note(), kUncounted);
  EXPECT_TRUE(restart(*next_core).fallback_active());
  EXPECT_EQ(recorded(), "0 " + newest("route"));
  std::filesystem::remove(kDraft);
  const std::string counted = "0 " + newest("route") + " fallback";
  state_where([&counted](const msg::Summary&) { return recorded() == counted; });
  EXPECT_EQ(recorded(), counted);
}

TEST_F(RestartTest, ACoreToldToEndWhileItStartsForgetsTheMission) {
  fly();
  HungDisk disk;
  kill(core.pid, SIGKILL);
  core.ended();
  next_core = std::make_unique<Core>(site);
  disk.wait_for_a_write();
  kill(next_core->pid, SIGTERM);
  disk.answer("");
  EXPECT_EQ(next_core->ended(), 0);
  EXPECT_FALSE(std::filesystem::exists(kRecord));
}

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

TEST_F(RestartTest, GoesOnWithAMissionThatWantsNoFallbackTreeAndStaysIdleWhereItCannot) {
  EXPECT_EQ(start(library_id("route-alone")).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(watch().state(), msg::MISSION_STATE_RUNNING);
  EXPECT_TRUE(goes_on(restart(core)));
  EXPECT_TRUE(goes_on(restart(*next_core)));
  EXPECT_TRUE(goes_on(restart(*next_core)));
  EXPECT_EQ(restart(*next_core).state(), msg::MISSION_STATE_IDLE);
  EXPECT_EQ(note(),
            "a restart of the Core interrupted mission 'route-alone': that is restart 4 in a row, "
            "with less than an hour up between them, and it wants no fallback tree. The Core stays "
            "idle. Start a mission to fly again");
}

TEST_F(RestartTest, GoesOnWithAHandWrittenMissionWithoutTheLibrary) {
  fly();
  std::filesystem::remove_all(API_DIR "/state/names");
  std::ofstream{API_DIR "/state/names"} << "no folder";
  EXPECT_TRUE(goes_on(restart(core)));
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

TEST_F(SaveTest, SavesAMissionAsTheNewestRevisionAndKeepsItOverARestart) {
  fly();
  const msg::SavedTree flying = revisions("route").at(0);
  std::string file = get(flying.hash()).file();
  EXPECT_EQ(save(file).tree().library_id(), flying.library_id());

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

TEST_F(SaveTest, GoesOnWithWhatTheStartGaveTheRevisionThatFlew) {
  const auto request = loiter(library_id("LoiterFor"), 500s);
  ASSERT_EQ(ask<msg::StartMissionReply>("execution/start", request).outcome(),
            msg::OUTCOME_APPLIED);
  const auto before = ask<msg::GetMissionStateReply>("execution/state");
  EXPECT_TRUE(goes_on(restart(core)));
  const auto after = ask<msg::GetMissionStateReply>("execution/state");
  ASSERT_EQ(after.arguments_size(), 3);
  for (int given = 0; given < 3; ++given) {
    EXPECT_EQ(after.arguments(given).SerializeAsString(),
              before.arguments(given).SerializeAsString());
  }
  msg::PortBinding radius = speed(5);
  radius.set_port("radius");
  const auto edited = edit(after.summary().library_id(), {set("3", radius)}, 1);
  EXPECT_TRUE(edited.live()) << edited.header().message();
  EXPECT_EQ(ask<msg::StartMissionReply>("execution/start", request).outcome(),
            msg::OUTCOME_NO_EFFECT);
}

TEST_F(SaveTest, GivesTheOutputsAlsoAfterARestartAndALiveEdit) {
  const auto saved = save(
      "poseidon: 1\ntree: gives\ninterface: { outputs: { margin: float } }\n"
      "root: { type: Sequence, children: [{ type: Within, ports: { value: 3, band: { low: 2, "
      "high: 20 }, margin: $margin } }, { type: LocalMoveToWaypoint, ports: { target: { north: "
      "500, east: 0 }, level: { depth: 0 } } }] }\n");
  ASSERT_EQ(saved.header().code(), msg::RESULT_CODE_OK) << saved.header().message();
  EXPECT_EQ(start(saved.tree().library_id()).outcome(), msg::OUTCOME_APPLIED);
  state_where([](const msg::Summary& last) { return last.active_node() == "3"; });
  EXPECT_TRUE(goes_on(restart(core)));
  const auto flying = ask<msg::GetMissionStateReply>("execution/state");
  EXPECT_EQ(flying.outputs_size(), 0);
  EXPECT_TRUE(edit(flying.summary().library_id(), {set("3", target(1))}, 1).live());
  state_where([](const msg::Summary& last) { return !goes_on(last); });
  const auto ended = ask<msg::GetMissionStateReply>("execution/state");
  EXPECT_EQ(ended.summary().state(), msg::MISSION_STATE_SUCCEEDED);
  ASSERT_EQ(ended.outputs_size(), 1);
  EXPECT_EQ(ended.outputs(0).port(), "margin");
  EXPECT_EQ(ended.outputs(0).value().float_value(), 1);
}

TEST_F(SaveTest, FliesTheFallbackTreeWhenTheRevisionThatFlewIsGone) {
  std::string file = get(revisions("route").at(0).hash()).file();
  file.replace(file.find("500"), 3, "400");
  const auto saved = save(file);
  ASSERT_EQ(saved.header().code(), msg::RESULT_CODE_OK) << saved.header().message();
  EXPECT_EQ(start(saved.tree().library_id()).outcome(), msg::OUTCOME_APPLIED);
  std::filesystem::remove_all(API_DIR "/state/names");
  std::filesystem::remove_all(API_DIR "/state/revisions");
  EXPECT_TRUE(restart(core).fallback_active());
  EXPECT_TRUE(note().contains("the revision that flew is not saved any more")) << note();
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

TEST_F(SaveTest, RefusesAFileWithACommaBehindItsLastBraceAndTheMissionFliesOn) {
  fly();
  const auto refused = save("{ poseidon: 1, tree: slip, root: { type: Sequence } },");
  EXPECT_EQ(refused.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_TRUE(refused.header().message().contains("line 1, column 54: a stray character"))
      << refused.header().message();
  EXPECT_TRUE(revisions("slip").empty());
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

TEST_F(SaveTest, DropsTheEditsOfTheRevisionItSavesUnlessTheyFly) {
  const msg::SavedTree route = revisions("route").at(0);
  const std::string file = get(route.hash()).file();
  const msg::EditOp slower = set("3", speed(0.5));
  EXPECT_EQ(edit(route.library_id(), {slower}, 1).revision(), 2);
  client = "saver";
  EXPECT_EQ(save(file).header().code(), msg::RESULT_CODE_PERMISSION_DENIED);
  EXPECT_EQ(save(file + "\n# another\n").header().code(), msg::RESULT_CODE_PERMISSION_DENIED);
  client = kClient;
  EXPECT_EQ(revisions("route").at(0).revision(), 2);
  EXPECT_EQ(save(file).tree().revision(), 1);
  EXPECT_EQ(start(route.library_id()).revision(), 1);
  EXPECT_EQ(edit(route.library_id(), {slower}, 1).revision(), 3);
  EXPECT_EQ(save(file).tree().revision(), 3);
  ask<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop");
  EXPECT_EQ(save(file).tree().revision(), 1);
}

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

TEST_F(RestartTest, StaysIdleWhenTheCoreKeepsRestarting) {
  fly();
  EXPECT_TRUE(goes_on(restart(core)));
  EXPECT_TRUE(goes_on(restart(*next_core)));
  EXPECT_TRUE(goes_on(restart(*next_core)));
  EXPECT_TRUE(restart(*next_core).fallback_active());
  EXPECT_EQ(note(),
            "a restart of the Core interrupted mission 'route': that is restart 4 in a row, with "
            "less than an hour up between them, and the fallback tree took over");
  EXPECT_TRUE(restart(*next_core).fallback_active());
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

  const msg::Summary fifth = restart(*next_core);
  EXPECT_EQ(fifth.fault_count(), 1);
  EXPECT_FALSE(fifth.fallback_active());
  EXPECT_EQ(fifth.state(), msg::MISSION_STATE_IDLE);
  EXPECT_EQ(note(), kStillIdle);
  EXPECT_FALSE(restart(*next_core, SIGTERM).fallback_active());
  EXPECT_EQ(note(), kStillIdle);
  EXPECT_EQ(start(library_id("route")).outcome(), msg::OUTCOME_APPLIED);
  EXPECT_EQ(note(), "");
  EXPECT_TRUE(goes_on(restart(*next_core)));
  EXPECT_EQ(note(), kGoesOn);
}

struct UnwritableTest : ApiTest {
  UnwritableTest() : ApiTest{unwritable()} {}
  static Site unwritable() {
    Site site = RestartTest::fresh("restart.yaml");
    std::filesystem::create_directory(kDraft);
    return site;
  }
  void TearDown() override { std::filesystem::remove(kDraft); }
};

TEST_F(UnwritableTest, ACoreThatCannotWriteItsStateFolderSaysSoAtTheStart) {
  const auto seen = state_where([](const msg::Summary& last) { return last.fault_count() > 0; });
  EXPECT_EQ(seen.fault_count(), 1);
  EXPECT_EQ(seen.state(), msg::MISSION_STATE_IDLE);
  EXPECT_EQ(start(library_id("route")).outcome(), msg::OUTCOME_APPLIED);
}

TEST_F(IdleRestartTest, WaitsForACommandAfterARestartWhenToldTo) {
  fly();
  const msg::Summary back = restart(core);
  EXPECT_EQ(back.fault_count(), 1);
  EXPECT_FALSE(back.fallback_active());
  EXPECT_EQ(back.state(), msg::MISSION_STATE_IDLE);
  const std::string why = note();
  EXPECT_TRUE(why.contains("the core setting 'restart' is idle")) << why;

  site.platform = "restart.yaml";
  const msg::Summary again = restart(*next_core);
  EXPECT_EQ(again.fault_count(), 1);
  EXPECT_FALSE(again.fallback_active());
  EXPECT_EQ(note(), kStillIdle);
}
}  // namespace
