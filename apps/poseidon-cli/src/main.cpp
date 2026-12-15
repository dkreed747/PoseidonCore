// poseidon: the command-line client of a Poseidon Core. Every command is one row of kCommands.
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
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
#include <thread>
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
    int matches = 0;
    for (const msg::GetIdentityReply& found : client.cores()) {
      const std::string name = found.participant_name();
      const std::string uuid = poseidon::triton::uuid_text(found.participant_id());
      names += std::format(" {} ({})", name, uuid);
      if (wanted.empty() || wanted == name || wanted == uuid) {
        prefix = poseidon::triton::key_prefix(found);
        ++matches;
      }
    }
    if (names.empty()) {
      throw std::runtime_error("no Core answers");
    }
    if (matches != 1) {
      throw std::runtime_error((matches == 0
                                    ? "no Core is '" + wanted + "'. There is"
                                    : "several Cores answer. Choose one by its ID with --core:") +
                               names);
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

// How long `follow` goes on: for ever, or to the end of the mission that has yet to start, or
// of the one that runs.
enum class Until : std::uint8_t { Killed, Started, Ended };

// Prints a batch of change events. Returns the state the awaited mission ended in, if it did.
std::optional<msg::MissionState> print(const msg::ChangeEventBatch& batch,
                                       const std::map<std::uint32_t, std::string>& names,
                                       Until& until) {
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
      if (mission.state() == msg::MISSION_STATE_RUNNING && until == Until::Started) {
        until = Until::Ended;  // an end before this was of the mission before
      } else if (mission.state() != msg::MISSION_STATE_RUNNING && until == Until::Ended) {
        ended = mission.state();
      }
    }
  }
  return ended;
}

// The next sample of the feed. To the end of a mission it waits five seconds at most: a Core
// that lives publishes its summary every second.
zenoh::Sample next(const Client::Feed& feed, bool to_the_end) {
  const auto silent = std::chrono::steady_clock::now() + std::chrono::seconds{5};
  for (;;) {
    auto got = feed.handler().try_recv();
    if (std::holds_alternative<zenoh::Sample>(got)) {
      return std::get<zenoh::Sample>(std::move(got));
    }
    if (to_the_end && std::chrono::steady_clock::now() > silent) {
      throw std::runtime_error("the Core went silent");
    }
    std::this_thread::sleep_for(std::chrono::milliseconds{20});
  }
}

// Prints what the feed of status/* brings. Forever: a line per change event, and a line per
// summary that says something new. Or to the end of a mission: the events, then 0 if it
// succeeded.
int follow(Cli& cli, const Client::Feed& feed, Until until) {
  const bool to_the_end = until != Until::Killed;
  std::map<std::uint32_t, std::string> names = cli.names();
  std::string last;            // the summary printed last, without its sequence number
  std::uint64_t sequence = 0;  // of the last event received
  std::uint32_t boot = 0;      // of the Core that sent it
  for (;;) {
    const zenoh::Sample sample = next(feed, to_the_end);
    const std::string payload = sample.get_payload().as_string();
    msg::Summary summary;
    msg::ChangeEventBatch batch;
    const bool events = sample.get_keyexpr().as_string_view().ends_with("events");
    if (events ? !batch.ParseFromString(payload) : !summary.ParseFromString(payload)) {
      continue;
    }
    if (boot != 0 && boot != batch.boot() + summary.boot()) {  // one of the two is empty
      std::cout << "the Core restarted\n";
      sequence = 0;
      names = cli.names();  // library IDs are new with every boot
    }
    boot = batch.boot() + summary.boot();
    if (events && sequence != 0 && batch.first_sequence() != sequence + 1) {
      std::cout << "events were missed: node statuses are unknown until they change\n";
    }
    if (events) {
      sequence = batch.first_sequence() + static_cast<std::uint64_t>(batch.events_size()) - 1;
    }
    summary.clear_latest_sequence();
    if (!events && !to_the_end && summary.SerializeAsString() != last) {
      std::cout << "summary: " << line(summary, names) << '\n';
      last = summary.SerializeAsString();
    }
    const std::optional<msg::MissionState> ended = print(batch, names, until);
    std::cout << std::flush;
    if (ended) {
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
  const Client::Feed feed = cli.client.subscribe(cli.core() + "status/*");
  const auto reply = cli.call<msg::StartMissionReply, msg::StartMissionRequest>("execution/start",
                                                                                request, kCommand);
  const bool flying = reply.outcome() == msg::OUTCOME_NO_EFFECT;
  std::cout << args[0] << (flying ? " is already running\n" : " started\n") << std::flush;
  return args.size() > 1 ? follow(cli, feed, flying ? Until::Ended : Until::Started) : 0;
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
  return follow(cli, feed, Until::Killed);
}

// A command. Its usage line holds its name and what it takes: every <argument>, and perhaps
// each [option].
struct Command {
  constexpr Command(std::string_view usage, int (*run)(Cli&, Args), std::string_view does)
      : usage{usage},
        name{usage.substr(0, usage.find(' '))},
        least{static_cast<std::size_t>(std::ranges::count(usage, '<'))},
        run{run},
        does{does} {}
  std::string_view usage;
  std::string_view name;
  std::size_t least;  // how many arguments it needs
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
  const bool help = args == std::vector<std::string>{"--help"};
  const auto* command =
      args.empty() ? kCommands.end() : std::ranges::find(kCommands, args[0], &Command::name);
  // An argument past the ones a command needs is one of its [options].
  const bool fits =
      command != kCommands.end() && args.size() > command->least &&
      std::ranges::all_of(args.begin() + 1 + static_cast<std::ptrdiff_t>(command->least),
                          args.end(), [command](const std::string& option) {
                            return command->usage.contains("[" + option + "]");
                          });
  if (!fits) {
    std::ostream& out = help ? std::cout : std::cerr;
    out << "usage: poseidon [--core <name|id>] <command>\n";
    for (const Command& known : kCommands) {
      out << std::format("  {:<24}{}\n", known.usage, known.does);
    }
    return help ? 0 : 2;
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
