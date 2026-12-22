// A first client of a Poseidon Core: lists missions, flies one, or stops it.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>
#include <zenoh.hxx>

#include "poseidon/triton/v1/triton.pb.h"

namespace triton = poseidon::triton::v1;
using namespace std::chrono_literals;
using Feed = zenoh::Subscriber<zenoh::channels::FifoHandler<zenoh::Sample>>;

// Opens a Zenoh session to the Core that deploy/compose.yaml serves.
zenoh::Session connect() {
  zenoh::Config config = zenoh::Config::create_default();
  config.insert_json5("mode", R"("client")");
  config.insert_json5("scouting/multicast/enabled", "false");
  config.insert_json5("connect/endpoints", R"(["tcp/poseidon-core:7447"])");
  try {
    return zenoh::Session::open(std::move(config));
  } catch (const zenoh::ZException& error) {
    throw std::runtime_error(std::format("no Core at poseidon-core:7447: {}", error.what()));
  }
}

// 16 random bytes, which is what a UUID is on the wire.
std::string new_id() {
  std::random_device random;
  std::string bytes(16, '\0');
  std::ranges::generate(bytes, [&random] { return static_cast<char>(random()); });
  return bytes;
}

// This client's ID, made on the first run and kept in a file.
std::string client_id() {
  std::string bytes(16, '\0');
  if (!std::ifstream{"client-id", std::ios::binary}.read(bytes.data(), 16)) {
    bytes = new_id();
    std::ofstream{"client-id", std::ios::binary} << bytes;
  }
  return bytes;
}

// The message that a payload holds.
template <class Message>
Message read_as(const zenoh::Bytes& payload) {
  Message message;
  if (!message.ParseFromString(payload.as_string())) {
    throw std::runtime_error("the Core sent no " + std::string{Message::descriptor()->name()});
  }
  return message;
}

// Sends a request to a Core and returns its reply.
template <class Reply, class Request>
Reply ask(const zenoh::Session& session, const std::string& core, Request request) {
  const std::string& operation =
      Request::descriptor()->options().GetExtension(triton::operation).key();
  request.mutable_header()->set_client_id(client_id());
  request.mutable_header()->set_request_id(new_id());
  for (const auto timeout : {2s, 4s, 8s}) {  // every try sends the same request ID
    zenoh::Session::GetOptions options;
    options.payload = request.SerializeAsString();
    options.timeout_ms = std::chrono::milliseconds{timeout}.count();
    const auto answers = session.get(std::format("poseidon/{}/v1/{}", core, operation), "",
                                     zenoh::channels::FifoChannel{16}, std::move(options));
    for (auto got = answers.recv(); std::holds_alternative<zenoh::Reply>(got);
         got = answers.recv()) {
      const auto& answer = std::get<zenoh::Reply>(got);
      if (!answer.is_ok()) {
        continue;
      }
      const auto reply = read_as<Reply>(answer.get_ok().get_payload());
      if (reply.header().code() != triton::RESULT_CODE_OK) {
        throw std::runtime_error(std::format("{}: {}: {}", operation,
                                             triton::ResultCode_Name(reply.header().code()),
                                             reply.header().message()));
      }
      return reply;
    }
  }
  throw std::runtime_error(operation + ": no answer");
}

// The ID of the Core that answers, as text: 8-4-4-4-12 hexadecimal digits.
std::string find_core(const zenoh::Session& session) {
  const auto core = ask<triton::GetIdentityReply>(session, "*", triton::GetIdentityRequest{});
  std::cout << std::format("Core {}, version {}\n", core.participant_name(), core.core_version());
  std::string text;
  for (const char byte : core.participant_id()) {
    text += std::format("{:02x}", static_cast<unsigned char>(byte));
    if (text.size() == 8 || text.size() == 13 || text.size() == 18 || text.size() == 23) {
      text += '-';
    }
  }
  return text;
}

// The saved missions, the newest revision of a name first.
std::vector<triton::SavedTree> missions(const zenoh::Session& session, const std::string& core) {
  const auto reply =
      ask<triton::ListSavedTreesReply>(session, core, triton::ListSavedTreesRequest{});
  std::vector<triton::SavedTree> found;
  std::ranges::copy_if(reply.trees(), std::back_inserter(found),
                       [](const auto& tree) { return tree.kind() == triton::TREE_KIND_MISSION; });
  return found;
}

// Prints the last status of every node, and returns the summary.
triton::Summary catch_up(const zenoh::Session& session, const std::string& core) {
  const auto reply =
      ask<triton::GetMissionStateReply>(session, core, triton::GetMissionStateRequest{});
  for (const auto& node : reply.nodes()) {
    std::cout << node.ShortDebugString() << '\n';
  }
  return reply.summary();
}

// The next message that the Core publishes. It sends a summary every second. Zenoh's own recv()
// waits without a limit, so this asks again and again.
zenoh::Sample next(const Feed& feed) {
  const auto silent = std::chrono::steady_clock::now() + 5s;
  while (std::chrono::steady_clock::now() < silent) {
    if (auto got = feed.handler().try_recv(); std::holds_alternative<zenoh::Sample>(got)) {
      return std::get<zenoh::Sample>(std::move(got));
    }
    std::this_thread::sleep_for(20ms);
  }
  throw std::runtime_error("the Core went silent");
}

// Prints the events of a mission until it ends. Returns the state it ended in.
triton::MissionState follow(const zenoh::Session& session, const std::string& core,
                            const Feed& feed, std::uint32_t library_id) {
  triton::Summary now = catch_up(session, core);
  std::uint64_t read = 0;  // the number of the last event that the feed brought
  while (now.library_id() == library_id) {
    if (now.state() != triton::MISSION_STATE_RUNNING && read >= now.latest_sequence()) {
      return now.state();
    }
    const zenoh::Sample sample = next(feed);
    triton::ChangeEventBatch batch;
    if (sample.get_keyexpr().as_string_view().ends_with("/summary")) {
      // Taken as a batch without events.
      const auto summary = read_as<triton::Summary>(sample.get_payload());
      batch.set_boot(summary.boot());
      batch.set_first_sequence(summary.latest_sequence() + 1);
    } else {
      batch = read_as<triton::ChangeEventBatch>(sample.get_payload());
    }
    if (batch.boot() != now.boot()) {
      throw std::runtime_error("the Core restarted");
    }
    if (batch.first_sequence() > std::max(read, now.latest_sequence()) + 1) {
      std::cout << "events were lost\n";
      now = catch_up(session, core);
    }
    read = batch.first_sequence() - 1;
    for (const triton::ChangeEvent& event : batch.events()) {
      const bool is_new = ++read > now.latest_sequence();
      if (is_new || !event.has_node_status()) {
        std::cout << read << ' ' << event.ShortDebugString() << '\n' << std::flush;
      }
      if (is_new && event.has_mission()) {
        now.set_state(event.mission().state());
      }
    }
  }
  throw std::runtime_error("another mission was started");
}

// Starts a mission and follows it to its end. Returns the state it ended in.
triton::MissionState start(const zenoh::Session& session, const std::string& core,
                           const std::string& name) {
  const auto saved = missions(session, core);
  const auto found = std::ranges::find(saved, name, &triton::SavedTree::name);
  if (found == saved.end()) {
    throw std::runtime_error("no saved mission is '" + name + "'");
  }
  // What the Core publishes, from before the start.
  const Feed feed = session.declare_subscriber("poseidon/" + core + "/v1/status/*",
                                               zenoh::channels::FifoChannel{1024});
  triton::StartMissionRequest request;
  request.set_library_id(found->library_id());
  const auto reply = ask<triton::StartMissionReply>(session, core, request);
  std::cout << triton::Outcome_Name(reply.outcome()) << '\n';
  return follow(session, core, feed, request.library_id());
}

// Stops whatever flies.
void stop(const zenoh::Session& session, const std::string& core) {
  const auto reply = ask<triton::StopMissionReply>(session, core, triton::StopMissionRequest{});
  std::cout << triton::Outcome_Name(reply.outcome()) << '\n';
}

int main(int argc, char** argv) try {
  const std::vector<std::string> args(argv + 1, argv + argc);
  if (args == std::vector<std::string>{"missions"}) {
    const zenoh::Session session = connect();
    for (const auto& mission : missions(session, find_core(session))) {
      std::cout << mission.name() << '\n';
    }
  } else if (args.size() == 2 && args[0] == "start") {
    const zenoh::Session session = connect();
    const triton::MissionState ended = start(session, find_core(session), args[1]);
    std::cout << triton::MissionState_Name(ended) << '\n';
    return ended == triton::MISSION_STATE_SUCCEEDED ? 0 : 1;
  } else if (args == std::vector<std::string>{"stop"}) {
    const zenoh::Session session = connect();
    stop(session, find_core(session));
  } else {
    std::cerr << "usage: client missions | start <name> | stop\n";
    return 1;
  }
  return 0;
} catch (const std::exception& error) {
  std::cerr << error.what() << '\n';
  return 1;
}
