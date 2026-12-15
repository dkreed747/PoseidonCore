// poseidon: the command-line client of a Poseidon Core. Every command is one row of kCommands.
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <exception>
#include <format>
#include <iostream>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "poseidon/triton/client.hpp"

namespace {
namespace msg = poseidon::triton::v1;
using poseidon::triton::Client;
using poseidon::triton::kCommand;
using poseidon::triton::kEdit;
using Args = std::span<const std::string>;

// An enum value in words: its name without the enum's own. RESULT_CODE_NOT_FOUND is "not found".
template <class Enum>
std::string word(Enum value) {
  const auto* type = google::protobuf::GetEnumDescriptor<Enum>();
  const auto* named = type->FindValueByNumber(value);
  if (named == nullptr) {
    return std::to_string(value);  // a value from a newer Core
  }
  // MissionState is MISSION_STATE_: a letter each, and a '_' after each word.
  const auto words = std::ranges::count_if(
      type->name(), [](unsigned char letter) { return std::isupper(letter) != 0; });
  std::string text{named->name().substr(type->name().size() + static_cast<std::size_t>(words))};
  std::ranges::transform(text, text.begin(), [](unsigned char letter) {
    return letter == '_' ? ' ' : static_cast<char>(std::tolower(letter));
  });
  return text;
}

std::string type_text(const msg::TypeRef& type) {
  return type.kind() == msg::TYPE_KIND_LIST ? std::format("list<{}>", word(type.element().kind()))
                                            : word(type.kind());
}

// What a command works with: the session, and the Core that --core chose.
struct Cli {
  // The key prefix of the Core the commands go to: the one --core names, by name or by ID, or
  // the only one that answers.
  const std::string& core() {
    if (!prefix.empty()) {
      return prefix;
    }
    std::string names;
    for (const msg::GetIdentityReply& found : client.cores()) {
      const std::string name = found.participant_name();
      const std::string uuid = poseidon::triton::uuid_text(found.participant_id());
      names += std::format(" {} ({})", name, uuid);
      if (wanted.empty() ? prefix.empty() : (wanted == name || wanted == uuid)) {
        prefix = poseidon::triton::key_prefix(found);
      } else if (wanted.empty()) {
        throw std::runtime_error("several Cores answer. Choose one with --core:" + names);
      }
    }
    if (prefix.empty()) {
      throw std::runtime_error(names.empty() ? "no Core answers"
                                             : "no Core is '" + wanted + "'. There is" + names);
    }
    return prefix;
  }

  // One operation on that Core. Throws what the Core refuses.
  template <class Reply, class Request>
  Reply call(const std::string& operation, const Request& request = {},
             std::chrono::milliseconds timeout = kEdit) {
    auto reply = client.call<Reply>(core() + operation, request, timeout);
    if (reply.header().code() != msg::RESULT_CODE_OK) {
      throw std::runtime_error(
          std::format("refused, {}: {}", word(reply.header().code()), reply.header().message()));
    }
    return reply;
  }
  std::vector<msg::SavedTree> trees() {
    const auto reply = call<msg::ListSavedTreesReply, msg::ListSavedTreesRequest>("library/list");
    return {reply.trees().begin(), reply.trees().end()};
  }
  // The saved trees' names, by library ID.
  std::map<std::uint32_t, std::string> names() {
    std::map<std::uint32_t, std::string> names;
    for (const msg::SavedTree& tree : trees()) {
      names[tree.library_id()] = tree.name();
    }
    return names;
  }

  Client client;
  std::string wanted;  // --core
  std::string prefix;
};

// The state of the mission in one line.
std::string line(const msg::Summary& summary, const std::map<std::uint32_t, std::string>& names) {
  std::string text = "idle";
  if (summary.state() != msg::MISSION_STATE_IDLE) {
    const auto name = names.find(summary.library_id());
    text = std::format("{} {}", name != names.end() ? name->second : "?", word(summary.state()));
  }
  if (summary.fallback_active()) {
    text += ", the fallback tree is flying";
  }
  if (summary.active_node() != 0) {
    text += std::format(", behavior is node {}", summary.active_node());
  }
  return std::format("{}, {} faults", text, summary.fault_count());
}

// Prints a batch of change events. Returns the state a mission ended in, if one did.
std::optional<msg::MissionState> print(const msg::ChangeEventBatch& batch,
                                       const std::map<std::uint32_t, std::string>& names) {
  std::optional<msg::MissionState> ended;
  for (const msg::ChangeEvent& event : batch.events()) {
    if (event.has_node_status()) {
      std::cout << std::format("node {} {}\n", event.node_status().node(),
                               word(event.node_status().status()));
    } else if (event.has_fault()) {
      std::cout << std::format("fault at node {}: {}\n", event.fault().node(),
                               event.fault().description());
    } else if (event.has_mission()) {
      const msg::MissionChanged& mission = event.mission();
      const auto name = names.find(mission.library_id());
      std::cout << std::format("mission {} {} ({})\n", name != names.end() ? name->second : "?",
                               word(mission.state()), word(mission.cause()));
      if (mission.state() != msg::MISSION_STATE_RUNNING) {
        ended = mission.state();
      }
    }
  }
  return ended;
}

// Prints what the feed brings: a line per change event, and a line per summary that says
// something new. Forever, or `to_the_end` of the mission: then 0 if it succeeded.
int follow(Cli& cli, const Client::Feed& feed, bool to_the_end) {
  const std::map<std::uint32_t, std::string> names = cli.names();
  std::string last;            // the summary printed last, without its sequence number
  std::uint64_t sequence = 0;  // of the last event received
  for (;;) {
    const auto got = feed.handler().recv();
    if (!std::holds_alternative<zenoh::Sample>(got)) {
      throw std::runtime_error("the subscription ended");
    }
    const auto& sample = std::get<zenoh::Sample>(got);
    const std::string payload = sample.get_payload().as_string();
    msg::Summary summary;
    msg::ChangeEventBatch batch;
    if (!sample.get_keyexpr().as_string_view().ends_with("summary")) {
      batch.ParseFromString(payload);
      if (sequence != 0 && batch.first_sequence() != sequence + 1) {
        std::cout << "events were missed: node statuses are unknown until they change\n";
      }
      sequence = batch.first_sequence() + static_cast<std::uint64_t>(batch.events_size()) - 1;
    } else if (summary.ParseFromString(payload)) {
      summary.clear_latest_sequence();
      if (summary.SerializeAsString() != last) {
        std::cout << "summary: " << line(summary, names) << '\n';
        last = summary.SerializeAsString();
      }
    }
    const std::optional<msg::MissionState> ended = print(batch, names);
    std::cout << std::flush;
    if (to_the_end && ended) {
      return ended == msg::MISSION_STATE_SUCCEEDED ? 0 : 1;
    }
  }
}

int cores(Cli& cli, Args /*args*/) {
  const auto found = cli.client.cores();
  for (const msg::GetIdentityReply& core : found) {
    std::cout << std::format("{}  {}  core {}\n", core.participant_name(),
                             poseidon::triton::uuid_text(core.participant_id()),
                             core.core_version());
  }
  return found.empty() ? 1 : 0;
}

int nodes(Cli& cli, Args /*args*/) {
  const auto reply = cli.call<msg::ListNodesReply, msg::ListNodesRequest>("catalog/nodes");
  for (const msg::NodeManifest& node : reply.nodes()) {
    std::cout << std::format("{} {}  {}\n", word(node.kind()), node.type(), node.description());
    for (const msg::PortSpec& port : node.ports()) {
      std::cout << std::format("  {} {} {}  {}\n", word(port.direction()), port.name(),
                               type_text(port.type()), port.description());
    }
  }
  return 0;
}

int trees(Cli& cli, Args /*args*/) {
  for (const msg::SavedTree& tree : cli.trees()) {
    std::cout << std::format("{}  {}  {}\n", tree.library_id(), word(tree.kind()), tree.name());
  }
  return 0;
}

int start(Cli& cli, Args args) {
  if (args.size() == 2 && args[1] != "--watch") {
    throw std::runtime_error("start does not know '" + args[1] + "'");
  }
  msg::StartMissionRequest request;
  for (const msg::SavedTree& tree : cli.trees()) {
    if (tree.name() == args[0] || std::to_string(tree.library_id()) == args[0]) {
      request.set_library_id(tree.library_id());
    }
  }
  if (request.library_id() == 0) {
    throw std::runtime_error("no saved tree is '" + args[0] + "'. `poseidon trees` lists them");
  }
  // Subscribed before the start, so that not one event of the mission is missed.
  const Client::Feed feed = cli.client.subscribe(cli.core() + "status/events");
  const auto reply = cli.call<msg::StartMissionReply, msg::StartMissionRequest>("execution/start",
                                                                                request, kCommand);
  std::cout << args[0]
            << (reply.outcome() == msg::OUTCOME_NO_EFFECT ? " is already running\n" : " started\n")
            << std::flush;
  return args.size() == 2 ? follow(cli, feed, true) : 0;
}

int stop(Cli& cli, Args /*args*/) {
  const auto reply =
      cli.call<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop", {}, kCommand);
  std::cout << (reply.outcome() == msg::OUTCOME_APPLIED ? "stopped\n" : "nothing was running\n");
  return 0;
}

int state(Cli& cli, Args /*args*/) {
  const std::map<std::uint32_t, std::string> names = cli.names();
  const auto reply = cli.call<msg::GetMissionStateReply, msg::GetMissionStateRequest>(
      "execution/state", {}, kCommand);
  std::cout << line(reply.summary(), names) << '\n';
  return 0;
}

int watch(Cli& cli, Args args) {
  const Client::Feed feed = cli.client.subscribe(cli.core() + "status/*");
  state(cli, args);
  return follow(cli, feed, false);
}

// A command. Its usage line holds its name, and how many arguments it takes: every <one>, and
// perhaps each [one].
struct Command {
  constexpr Command(std::string_view usage, int (*run)(Cli&, Args), std::string_view does)
      : usage{usage},
        name{usage.substr(0, usage.find(' '))},
        least{static_cast<std::size_t>(std::ranges::count(usage, '<'))},
        most{least + static_cast<std::size_t>(std::ranges::count(usage, '['))},
        run{run},
        does{does} {}
  std::string_view usage;
  std::string_view name;
  std::size_t least;
  std::size_t most;
  int (*run)(Cli&, Args);
  std::string_view does;
};
constexpr std::array kCommands{
    Command{"cores", cores, "lists every Core that answers: name, ID, version"},
    Command{"nodes", nodes, "lists the node types a tree can use, with their ports"},
    Command{"trees", trees, "lists the saved trees: library ID, kind, name"},
    Command{"start <tree> [--watch]", start,
            "starts a saved mission, by name or library ID. --watch follows it to its end"},
    Command{"stop", stop, "stops the mission, or the fallback tree. The operator's stop"},
    Command{"state", state, "prints the state of the mission"},
    Command{"watch", watch, "follows the summary and the change events until killed"},
};

}  // namespace

// poseidon [--core <name|id>] <command> [<argument>...]
// Zenoh is configured by the file $ZENOH_CONFIG names. Exits 0 when the command was done, 1 when
// it was not, 2 when it was not a command.
int main(int argc, char** argv) {
  const std::span<char*> words = std::span{argv, static_cast<std::size_t>(argc)}.subspan(1);
  std::vector<std::string> args{words.begin(), words.end()};
  std::string wanted;
  if (args.size() >= 2 && args[0] == "--core") {
    wanted = args[1];
    args.erase(args.begin(), args.begin() + 2);
  }
  const auto* command =
      args.empty() ? kCommands.end() : std::ranges::find(kCommands, args[0], &Command::name);
  if (command == kCommands.end() || args.size() - 1 < command->least ||
      args.size() - 1 > command->most) {
    std::cerr << "usage: poseidon [--core <name|id>] <command>\n";
    for (const Command& known : kCommands) {
      std::cerr << std::format("  {:<24}{}\n", known.usage, known.does);
    }
    return 2;
  }
  try {
    Cli cli;
    cli.wanted = wanted;
    return command->run(cli, std::span{args}.subspan(1));
  } catch (const std::exception& error) {
    std::cerr << "poseidon: " << error.what() << '\n';
    return 1;
  }
}
