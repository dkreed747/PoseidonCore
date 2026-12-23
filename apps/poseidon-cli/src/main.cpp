// poseidon: the command-line client of a Poseidon Core. Every command is one row of kCommands.
#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <regex>
#include <span>
#include <stdexcept>
#include <stop_token>
#include <streambuf>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/core/engine/tree.hpp"
#include "poseidon/core/yaml.hpp"
#include "poseidon/triton/client.hpp"
#include "poseidon/triton/principal.hpp"
#include "poseidon/triton/values.hpp"

namespace {
namespace msg = poseidon::triton::v1;
using poseidon::Type;
using poseidon::Value;
using poseidon::triton::Client;
using poseidon::triton::kCommand;
using poseidon::triton::kEdit;
using poseidon::triton::uuid_text;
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

// The whole of a text as a number, or nothing.
template <class Number>
std::optional<Number> number(std::string_view text) {
  Number value{};
  const char* last = std::to_address(text.end());
  const auto [end, error] = std::from_chars(std::to_address(text.begin()), last, value);
  return error == std::errc{} && end == last ? std::optional{value} : std::nullopt;
}

// A saved tree as a node names it, by its whole hash, or by its name alone if it has none.
std::string key(const msg::SavedTree& tree) {
  return poseidon::Revision{.name = tree.name(), .hash = tree.hash()}.key();
}
// A key, or a node's type, for a person: six digits of the hash.
std::string shown(const std::string& key) {
  return key.substr(0, poseidon::tree_name(key).size() + 7);
}
std::string shown(const msg::SavedTree& tree) { return shown(key(tree)); }

// How many endpoints the client's Zenoh file lists, one for each Core. Nothing if they are in any
// form but a plain list.
std::optional<std::size_t> listed() {
  if (std::getenv("ZENOH_CONFIG") == nullptr) {
    return 0;
  }
  const auto read = poseidon::binding_from_yaml(zenoh::Config::from_env().get("connect/endpoints"));
  const auto* value = read ? std::get_if<poseidon::Value>(&*read) : nullptr;
  const auto* list = value != nullptr ? std::get_if<poseidon::List>(value) : nullptr;
  return list != nullptr ? std::optional{list->size()} : std::nullopt;
}

// What a command works with: the session, and the Core that --core chose.
struct Cli {
  // The key prefix of the Core the commands go to: the one --core names, by name or by ID, or
  // the only one there is. One that answers alone among several listed is not that: the others
  // may be out of reach, and a stop meant for one of them must not stop this one.
  const std::string& core() {
    if (!prefix.empty()) {
      return prefix;
    }
    std::string names;
    msg::GetIdentityReply chosen;
    int matches = 0;
    for (const msg::GetIdentityReply& found : client.cores(wanted)) {
      const std::string& called = found.participant_name();
      const std::string uuid = uuid_text(found.participant_id());
      names += std::format(" {} ({})", called, uuid);
      if (wanted.empty() || wanted == called || wanted == uuid) {
        chosen = found;
        ++matches;
      }
    }
    if (names.empty()) {
      throw std::runtime_error(poseidon::triton::no_core_answers());
    }
    if (matches == 0) {
      throw std::runtime_error("no Core is '" + wanted + "'. There is" + names);
    }
    if (matches > 1) {
      throw std::runtime_error(
          "several Cores answer. Choose one with --core, by ID if two share a name:" + names);
    }
    if (wanted.empty() && listed().value_or(2) > 1) {
      throw std::runtime_error("$ZENOH_CONFIG lists several Cores. Choose one with --core. Only" +
                               names + " answers");
    }
    name = chosen.participant_name();
    prefix = poseidon::triton::key_prefix(chosen);
    return prefix;
  }

  // Where a command says what it did, after the name of the Core it did it to.
  [[nodiscard]] std::ostream& say() const { return std::cout << name << ": "; }

  // One operation on that Core. Throws what the Core refuses.
  template <class Reply, class Request>
  Reply call(const std::string& operation, const Request& request = {},
             std::chrono::milliseconds timeout = kEdit, bool hold_on = false) {
    auto reply = client.call<Reply>(core() + operation, request, timeout, hold_on);
    if (reply.header().code() != msg::RESULT_CODE_OK && reply.header().code() != allowed) {
      throw std::runtime_error(
          std::format("refused, {}: {}", word(reply.header().code()), reply.header().message()));
    }
    return reply;
  }
  // The saved trees in name order, the revisions of a name newest first.
  std::vector<msg::SavedTree> library() {
    const auto reply = call<msg::ListSavedTreesReply, msg::ListSavedTreesRequest>("library/list");
    return {reply.trees().begin(), reply.trees().end()};
  }
  // The saved trees' names, by library ID. A revision that is not its name's newest has its hash.
  std::map<std::uint32_t, std::string> names() {
    std::map<std::uint32_t, std::string> names;
    for (const msg::SavedTree& tree : library()) {
      names[tree.library_id()] = tree.newest() ? tree.name() : shown(tree);
    }
    return names;
  }

  // A saved tree, named by its name, which is the newest revision, by name@hash, of which the first
  // digits do, or by its library ID.
  msg::SavedTree saved(const std::string& tree) {
    const std::vector<msg::SavedTree> all = library();
    const bool exact = poseidon::tree_name(tree) != tree;
    const auto named = [&](const msg::SavedTree& one) {
      return (one.name() == tree && one.newest()) || std::to_string(one.library_id()) == tree ||
             (exact && key(one).starts_with(tree));
    };
    const auto found = std::ranges::find_if(all, named);
    if (found == all.end() && std::ranges::contains(all, tree, &msg::SavedTree::name)) {
      throw std::runtime_error(
          "the name '" + tree +
          "' is gone. `poseidon trees --all` lists its revisions: use name@hash");
    }
    if (found == all.end()) {
      throw std::runtime_error("no saved tree is '" + tree + "'. `poseidon trees` lists them");
    }
    if (const auto next = std::find_if(found + 1, all.end(), named); exact && next != all.end()) {
      throw std::runtime_error(
          std::format("several revisions are '{}': {}, {}", tree, key(*found), key(*next)));
    }
    return *found;
  }
  // Says that a stop is not confirmed yet, unless it is told to end first. Made before the client,
  // because connecting is part of the wait.
  std::jthread patience;
  Client client;                                  // under the name --as gave
  msg::ResultCode allowed = msg::RESULT_CODE_OK;  // a refusal `call` hands back to its caller
  std::string wanted;                             // --core
  std::string prefix;
  std::string name;  // of the Core with that prefix. Empty until one is chosen
};

// Who holds control, for a person.
std::string in_control(const std::string& holder, msg::Lease lease) {
  return "control is with " + (holder.empty() ? "nobody" : holder) +
         (lease == msg::LEASE_LAPSED ? ", who has gone silent" : "");
}

// An operator who stops a robot is told within the time of one send that nobody answered yet.
void say_unconfirmed(const std::stop_token& answered) {
  std::mutex mutex;
  std::unique_lock lock{mutex};
  std::condition_variable_any wait;
  wait.wait_for(lock, answered, kCommand, [] { return false; });
  if (!answered.stop_requested()) {
    std::cerr << "poseidon: the stop is not confirmed yet. Still trying. The platform's own stop "
                 "works without the Core\n";
  }
}

// The state of the mission in one line.
std::string line(const msg::Summary& summary, const std::map<std::uint32_t, std::string>& names) {
  const auto name = names.find(summary.library_id());
  return std::format(
      "{}{}{}{}, {} faults", name == names.end() ? "" : name->second + " ", word(summary.state()),
      summary.fallback_active() ? ", the fallback tree is flying" : "",
      !summary.active_node().empty() ? std::format(", behavior is node {}", summary.active_node())
                                     : "",
      summary.fault_count());
}

// How long a watcher goes on: for ever, or to the end of a mission yet to start, or of one flying.
enum class Until : std::uint8_t { Killed, Started, Ended };

// A mission of the Core with its nodes and every edit.
msg::TreeDefinition get(Cli& cli, std::uint32_t library_id) {
  msg::GetTreeRequest request;
  request.set_library_id(library_id);
  return cli.call<msg::GetTreeReply, msg::GetTreeRequest>("tree/get", request).tree();
}

// What a watcher calls the nodes of the mission it watches, by path: `8/3` is
// `LoiterFor/LocalLoiter`, the type of node 8 and that of node 3 in it.
using Types = std::map<std::string, std::string>;
void add_types(const msg::NodeDefinition& node, const std::string& inside, Types& types) {
  const std::string type = inside + std::string{poseidon::tree_name(node.type())};
  types.emplace(node.path(), type);
  for (const msg::NodeDefinition& child : node.children()) {
    // A child whose path goes on from its parent's is the root of the subtree the parent uses.
    add_types(child, child.path().starts_with(node.path() + "/") ? type + "/" : inside, types);
  }
}
// `8/3 LoiterFor/LocalLoiter`, or the path alone of a node of a tree that no client can read: the
// fallback tree.
std::string named(const std::string& path, const Types& types) {
  const auto type = types.find(path);
  return type == types.end() ? path : path + " " + type->second;
}
void print(const msg::NodeStatusChanged& node, const Types& types) {
  std::cout << std::format("node {} {}\n", named(node.node(), types), word(node.status()));
}
// The next sample. `to_the_end` waits five seconds at most: a Core alive sends a summary a second.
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

msg::GetMissionStateReply mission(Cli& cli) {
  return cli.call<msg::GetMissionStateReply, msg::GetMissionStateRequest>("execution/state", {},
                                                                          kCommand);
}

// Prints the state of the mission, what a restart interrupted, the role and who holds control.
msg::GetMissionStateReply report(Cli& cli, const std::map<std::uint32_t, std::string>& names) {
  auto reply = mission(cli);
  std::cout << line(reply.summary(), names) << '\n';
  if (!reply.restart_note().empty()) {
    std::cout << reply.restart_note() << '\n';
  }
  if (!reply.role().empty()) {
    std::cout << "its role is " << reply.role() << '\n';
  }
  if (const msg::Summary& now = reply.summary(); !now.holder().empty()) {
    std::cout << in_control(now.holder(), now.lease()) << '\n';
  }
  return reply;
}

// What a client knows of the mission, and prints of what the feed of status/* brings. Every message
// says which events came before it: when it is more than are known, this asks how the mission
// stands.
struct Watcher {
  // Prints how the mission stands now, and goes on from there.
  void catch_up() {
    try {
      names = cli->names();  // library IDs are new with every boot
      msg::GetMissionStateReply now = report(*cli, names);
      seen = now.summary();
      types.clear();
      if (now.nodes_size() > 0 && !now.nodes_of_fallback()) {
        learn(seen.library_id());
      }
      for (const msg::NodeStatusChanged& node : now.nodes()) {
        print(node, types);
      }
      if (until != Until::Killed && seen.state() != msg::MISSION_STATE_RUNNING) {
        ended = seen.state();
      } else if (until == Until::Started) {
        until = Until::Ended;
      }
      now.mutable_summary()->clear_latest_sequence();
      last = now.summary().SerializeAsString();
      behind = false;
    } catch (const std::runtime_error& error) {  // no reason to leave a mission that flies
      std::cout << "asking again how the mission stands: " << error.what() << '\n';
    }
  }

  // Asks if the message shows a new boot, or events up to `before` that were not seen.
  void check(const auto& message, std::uint64_t before) {
    if (seen.boot() != 0 && seen.boot() != message.boot()) {
      std::cout << "the Core restarted\n";
      seen.Clear();
      behind = true;
    } else if (!behind && before > seen.latest_sequence()) {
      std::cout << "events were missed\n";
      behind = true;
    }
    if (behind) {
      catch_up();
    }
  }

  // Reads what the nodes of the mission are. Without it their paths are printed alone.
  void learn(std::uint32_t mission) {
    types.clear();
    try {
      add_types(get(*cli, mission).root(), "", types);
    } catch (const std::runtime_error& error) {
      std::cout << "the types of the nodes are not known: " << error.what() << '\n';
    }
  }

  void tell(const msg::MissionChanged& mission) {
    const auto name = names.find(mission.library_id());
    std::cout << std::format("mission {} {} ({})\n", name != names.end() ? name->second : "?",
                             word(mission.state()), word(mission.cause()));
    if (mission.cause() == msg::MISSION_CAUSE_FALLBACK) {
      types.clear();
    } else if (mission.state() == msg::MISSION_STATE_RUNNING) {
      learn(mission.library_id());
    }
  }

  // Prints a batch of change events, but not the node statuses of an `old` one: newer ones are
  // known. Returns the state the awaited mission ended in, if it did.
  std::optional<msg::MissionState> print_all(const msg::ChangeEventBatch& batch, bool old) {
    std::optional<msg::MissionState> ended;
    for (const msg::ChangeEvent& event : batch.events()) {
      if (event.has_node_status()) {
        if (!old) {
          print(event.node_status(), types);
        }
      } else if (event.has_fault()) {
        const std::string& node = event.fault().node();
        std::cout << std::format("fault{}: {}\n",
                                 node.empty() ? "" : " at node " + named(node, types),
                                 event.fault().description());
      } else if (event.has_control()) {
        std::cout << in_control(event.control().holder(), event.control().lease()) << '\n';
      } else if (event.has_mission()) {
        const msg::MissionChanged& mission = event.mission();
        tell(mission);
        if (mission.state() == msg::MISSION_STATE_RUNNING && until == Until::Started) {
          until = Until::Ended;  // an end before this was of the mission before
        } else if (mission.state() != msg::MISSION_STATE_RUNNING && until == Until::Ended) {
          ended = mission.state();
        }
      }
    }
    return ended;
  }

  void take(const msg::ChangeEventBatch& batch) {
    const std::uint64_t before = batch.first_sequence() - 1;
    check(batch, before);
    const bool old = before < seen.latest_sequence();
    if (const auto end = print_all(batch, old); !ended) {
      ended = end;
    }
    seen.set_latest_sequence(std::max(seen.latest_sequence(), before + batch.events_size()));
  }

  void take(msg::Summary summary) {
    check(summary, summary.latest_sequence());
    summary.clear_latest_sequence();
    if (until == Until::Killed && summary.SerializeAsString() != last) {
      std::cout << "summary: " << line(summary, names) << '\n';
      last = summary.SerializeAsString();
    }
  }

  Cli* cli = nullptr;
  Until until = Until::Killed;
  std::map<std::uint32_t, std::string> names;  // of the saved trees
  Types types;                                 // of the flying mission's nodes
  msg::Summary seen;                           // as of the last event that counts as read
  bool behind = false;                         // on events that only the Core can make up for
  std::string last;  // the summary printed last, without its sequence number
  std::optional<msg::MissionState> ended;
};

// Prints what the feed brings, for ever or to the end of a mission. Then 0 if it succeeded.
int follow(const Client::Feed& feed, Watcher watcher) {
  while (!watcher.ended) {
    std::cout << std::flush;
    const zenoh::Sample sample = next(feed, watcher.until != Until::Killed);
    const std::string payload = sample.get_payload().as_string();
    msg::Summary summary;
    msg::ChangeEventBatch batch;
    if (!sample.get_keyexpr().as_string_view().ends_with("events")) {
      if (summary.ParseFromString(payload)) {
        watcher.take(std::move(summary));
      }
    } else if (batch.ParseFromString(payload) && batch.events_size() > 0) {
      watcher.take(batch);
    }
  }
  return watcher.ended == msg::MISSION_STATE_SUCCEEDED ? 0 : 1;
}

int cores(Cli& cli, Args /*args*/) {
  const auto found = cli.client.cores();
  for (const msg::GetIdentityReply& core : found) {
    std::cout << std::format("{}  {}  core {}\n", core.participant_name(),
                             uuid_text(core.participant_id()), core.core_version());
  }
  if (const auto all = listed(); all && found.size() < *all) {
    std::cerr << std::format(
        "poseidon: Cores that answered: {} of the {} $ZENOH_CONFIG lists. A command waits longer "
        "for the one that --core names\n",
        found.size(), *all);
  }
  return found.empty() ? 1 : 0;
}

// What the Core's catalog says: its structs and enums, and the type of every port of every node
// type. A value on the wire has no field names, so it is printed and written by its port's type.
struct Catalog {
  explicit Catalog(Cli& cli)
      : types{poseidon::triton::from_wire(
            cli.call<msg::ListTypesReply, msg::ListTypesRequest>("catalog/types").types())},
        nodes{cli.call<msg::ListNodesReply, msg::ListNodesRequest>("catalog/nodes")} {}

  // The type of a port of a node type, or why a value for it cannot be read or written. The
  // catalog has the newest revision of a subtree, whichever one `node` names.
  [[nodiscard]] std::expected<Type, std::string> type(const std::string& node,
                                                      const std::string& port) const {
    const auto made =
        std::ranges::find(nodes.nodes(), poseidon::tree_name(node), &msg::NodeManifest::type);
    if (made == nodes.nodes().end()) {
      return std::unexpected{"no node type '" + node + "'. `poseidon nodes` lists them"};
    }
    const auto found = std::ranges::find(made->ports(), port, &msg::PortSpec::name);
    if (found == made->ports().end()) {
      return std::unexpected{"'" + node + "' has no port '" + port +
                             "'. `poseidon nodes` lists them"};
    }
    const auto type = poseidon::triton::from_wire(found->type(), types);
    if (!type) {
      return std::unexpected{"port '" + port + "' is of a type `poseidon types` does not list"};
    }
    return *type;
  }

  poseidon::TypeTable types;
  msg::ListNodesReply nodes;
};

int nodes(Cli& cli, Args /*args*/) {
  const Catalog catalog{cli};
  for (const msg::NodeManifest& node : catalog.nodes.nodes()) {
    std::cout << std::format("{} {}  {}\n", word(node.kind()), node.type(), node.description());
    for (const msg::PortSpec& port : node.ports()) {
      std::cout << std::format("  {} {} {}  {}\n", word(port.direction()), port.name(),
                               poseidon::triton::from_wire(port.type(), catalog.types)
                                   .transform(poseidon::type_name)
                                   .value_or("?"),
                               port.description());
    }
  }
  return 0;
}

// A struct with each field's type and default, an enum with its symbols.
int types(Cli& cli, Args /*args*/) {
  const auto listed = cli.call<msg::ListTypesReply, msg::ListTypesRequest>("catalog/types");
  for (const auto& [name, type] : poseidon::triton::from_wire(listed.types())) {
    std::cout << (type.kind == Type::Enum ? "enum " : "struct ") << name << '\n';
    for (const std::string& symbol : type.symbols) {
      std::cout << "  " << symbol << '\n';
    }
    for (const poseidon::FieldSpec& field : type.fields) {
      const bool required = !coerce(poseidon::Record{}, Type::structure(name, {field}));
      std::cout << std::format("  {} {}{}\n", field.name, type_name(field.type),
                               required ? ", required" : " = " + to_text(field.fallback));
    }
  }
  return 0;
}

int trees(Cli& cli, Args args) {
  const bool all = !args.empty();
  const std::vector<msg::SavedTree> library = cli.library();
  std::ptrdiff_t nameless = std::ssize(library);
  for (const msg::SavedTree& tree : library) {
    const auto revisions = std::ranges::count(library, tree.name(), &msg::SavedTree::name);
    nameless -= tree.newest() ? revisions : 0;
    if (!all && !tree.newest()) {
      continue;
    }
    std::cout << std::format("{}  {}  {}", tree.library_id(), word(tree.kind()), shown(tree));
    if (all) {
      std::cout << (tree.newest() ? "  newest" : "")
                << (tree.by_hand() ? "  hand-written file" : "")
                << (tree.hash().empty() ? "  does not compile" : "")
                << (tree.revision() > 1 ? "  edited" : "");
    } else if (revisions > 1) {
      std::cout << std::format("  {} older", revisions - 1);
    }
    std::cout << '\n';
  }
  if (!all && nameless > 0) {
    std::cout << std::format(
        "{} more by hash only, as their names are gone: `poseidon trees --all`\n", nameless);
  }
  return 0;
}

int remove_tree(Cli& cli, Args args) {
  msg::DeleteTreeRequest request;
  request.set_name(args[0]);
  const auto reply =
      cli.call<msg::DeleteTreeReply, msg::DeleteTreeRequest>("library/delete", request);
  for (const msg::SavedTree& tree : reply.deleted()) {
    cli.say() << key(tree)
              << (tree.revision() > 1 ? " is deleted, with its edits\n" : " is deleted\n");
  }
  std::cerr
      << "poseidon: `poseidon get` still prints the file of each. Save one to bring it back\n";
  return 0;
}

int save(Cli& cli, Args args) {
  std::ifstream file{args[0]};
  if (!file || std::filesystem::is_directory(args[0])) {
    throw std::runtime_error("cannot read " + args[0]);
  }
  msg::SaveTreeRequest request;
  request.set_file(std::string{std::istreambuf_iterator<char>{file}, {}});
  const auto reply = cli.call<msg::SaveTreeReply, msg::SaveTreeRequest>("library/save", request);
  cli.say() << shown(reply.tree()) << " is saved\n";
  if (reply.tree().revision() > 1) {
    std::cerr << "poseidon: it is flying with edits, and a start flies them again. Once it has "
                 "ended, save the file again to drop them\n";
  }
  return 0;
}

int get_file(Cli& cli, Args args) {
  const std::string& wanted = args[0];
  static const std::regex kWhole{"[A-Za-z0-9_-]+@[0-9a-f]{64}"};
  msg::SavedTree tree;
  if (std::regex_match(wanted, kWhole) && !std::ranges::contains(cli.library(), wanted, key)) {
    tree.set_hash(poseidon::from_hex(wanted.substr(wanted.find('@') + 1)));
  } else {
    tree = cli.saved(wanted);
  }
  if (tree.hash().empty()) {
    throw std::runtime_error("the file of '" + args[0] +
                             "' does not compile, so it is not saved. " +
                             "If older revisions are, `poseidon trees --all` has their name@hash");
  }
  msg::GetSavedTreeRequest request;
  request.set_hash(tree.hash());
  std::cout
      << cli.call<msg::GetSavedTreeReply, msg::GetSavedTreeRequest>("library/get", request).file();
  if (tree.revision() > 1) {
    std::cerr << "poseidon: this file is without the edits made since the Core started. "
                 "`poseidon tree` prints them\n";
  }
  return 0;
}

int start(Cli& cli, Args args) {
  msg::StartMissionRequest request;
  const msg::SavedTree tree = cli.saved(args[0]);
  if (poseidon::tree_name(args[0]) != args[0] &&
      tree.revision() != 1) {  // a hash names what was saved, and no other
    throw std::runtime_error(shown(tree) + " was edited since. `start " +
                             std::to_string(tree.library_id()) + "` flies it with the edits");
  }
  request.set_library_id(tree.library_id());
  // Subscribed before the start, so that not one event of the mission is missed.
  const Client::Feed feed = cli.client.subscribe(cli.core() + "status/*");
  const bool watched = args.size() > 1;
  Watcher watcher;
  watcher.cli = &cli;
  if (watched) {
    watcher.names = cli.names();
    watcher.seen = mission(cli).summary();
  }
  const auto reply = cli.call<msg::StartMissionReply, msg::StartMissionRequest>("execution/start",
                                                                                request, kCommand);
  const bool flying = reply.outcome() == msg::OUTCOME_NO_EFFECT;
  cli.say() << args[0] << (flying ? " is already running\n" : " started\n") << std::flush;
  watcher.until = flying ? Until::Ended : Until::Started;
  return watched ? follow(feed, std::move(watcher)) : 0;
}

int stop(Cli& cli, Args /*args*/) {
  const auto reply = cli.call<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop", {},
                                                                              kCommand, true);
  cli.patience = {};  // so that it says nothing after this
  cli.say() << (reply.outcome() == msg::OUTCOME_APPLIED ? "stopped\n" : "nothing is running\n");
  return 0;
}

int state(Cli& cli, Args /*args*/) {
  report(cli, cli.names());
  return 0;
}

int watch(Cli& cli, Args /*args*/) {
  const Client::Feed feed = cli.client.subscribe(cli.core() + "status/*");
  Watcher watcher;
  watcher.cli = &cli;
  watcher.behind = true;
  watcher.catch_up();
  return follow(feed, std::move(watcher));
}

// What to write instead, for the slips a shell and YAML invite. Empty for any other mistake.
std::string hint(std::string_view text, const Type& type, std::string_view port) {
  if (text.starts_with('{') != text.ends_with('}') ||
      text.starts_with('[') != text.ends_with(']')) {
    return std::format(". Quote the whole of it for the shell: '{}={{x: 60}}'", port);
  }
  if (std::regex_search(text.begin(), text.end(), std::regex{"[A-Za-z_]:[^ ]"})) {
    return ". A space follows the colon: {x: 60}";
  }
  return type.kind == Type::String
             ? std::format(". Quote a string that reads as a number or a bool: {}='\"5\"'", port)
             : "";
}

// What a port of a node of the tree is bound to, in the form of the port's type, or why there is no
// such value.
std::expected<Value, std::string> value(const msg::PortBinding& bound, const Type& type) {
  if (bound.has_key()) {
    return std::unexpected{"is bound to $" + bound.key()};
  }
  if (!bound.has_literal()) {
    return std::unexpected{"is not set on this node"};
  }
  return poseidon::triton::from_wire(bound.literal(), type)
      .and_then([&](const Value& read) { return coerce(read, type); })
      .transform_error([](const std::string& why) { return "now " + why; });
}

// Whether a value that fits the type leaves out a field of a struct, at any depth. In a list it
// does not count: a list is written whole, and its items as in a file.
bool in_part(const Value& written, const Type& type) {
  if (type.kind == Type::Optional) {
    return in_part(written, type.item.front());
  }
  const auto* record = std::get_if<poseidon::Record>(&written);
  return record != nullptr && std::ranges::any_of(type.fields, [&](const auto& field) {
           const auto given = std::ranges::find(*record, field.name, &poseidon::Field::name);
           return given == record->end() || in_part(given->value, field.type);
         });
}

// `written` with every field it leaves out as it is in `now`.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): what is written, over what is there
Value merged(const Value& written, const Value& now) {
  const auto* fields = std::get_if<poseidon::Record>(&written);
  const auto* held = std::get_if<poseidon::Record>(&now);
  if (fields == nullptr || held == nullptr) {
    return written;
  }
  poseidon::Record whole = *fields;
  for (const poseidon::Field& field : *held) {
    const auto given = std::ranges::find(whole, field.name, &poseidon::Field::name);
    if (given == whole.end()) {
      whole.push_back(field);
    } else {
      given->value = merged(given->value, field.value);
    }
  }
  return whole;
}

// A struct written in part, with the other fields as the port `bound` has them. Throws if it has
// none.
Value completed(const Value& written, const msg::PortBinding& bound, const Type& type) {
  const auto held = value(bound, type);
  if (held) {
    return merged(written, *held);
  }
  const Type& whole = type.kind == Type::Optional ? type.item.front() : type;
  std::string fields;
  for (const poseidon::FieldSpec& field : whole.fields) {
    fields += (fields.empty() ? "" : ", ") + field.name;
  }
  throw std::runtime_error(
      std::format("port '{}' {}, so there are no other fields to keep. Write every field of {}: {}",
                  bound.port(), held.error(), whole.name, fields));
}

// port=value binds a port of a `node` type as a mission file would: to a literal, `{x: 10}`
// or `[1, 2.5]` or `90s`, which is also how `tree` prints it, to a blackboard key by `$key`,
// or, by `~` or the port alone, back to its default. `$$text` is the string `$text`.
// `now` is the node, if it is in the tree: the fields a struct leaves out stay as they are there,
// and its bindings to ports its type lacks can still be taken away. Throws why a literal is not one
// of the port's type, or that the node type has no such port.
msg::PortBinding binding(const Catalog& catalog, const std::string& node, std::string_view written,
                         const msg::NodeDefinition* now = nullptr) {
  msg::PortBinding binding;
  const std::size_t equals = written.find('=');
  binding.set_port(std::string{written.substr(0, equals)});
  const auto type = catalog.type(node, binding.port());
  msg::PortBinding bound = binding;  // to what it is now, if it is set
  bool set = false;
  if (now != nullptr) {
    const auto found = std::ranges::find(now->ports(), binding.port(), &msg::PortBinding::port);
    if (found != now->ports().end()) {
      bound = *found;
      set = true;
    }
  }
  if (equals == std::string_view::npos && (type || set)) {
    return binding;
  }
  if (!type) {
    throw std::runtime_error(type.error());
  }
  const std::string_view text = written.substr(equals + 1);
  const auto refusal = [&](const std::string& why) {
    return std::runtime_error(
        std::format("port '{}' {}{}", binding.port(), why, hint(text, *type, binding.port())));
  };
  const auto read = poseidon::binding_from_yaml(text);
  if (!read) {
    throw refusal(read.error());
  }
  if (const auto* key = std::get_if<poseidon::Ref>(&*read)) {
    binding.set_key(key->key);
  } else if (const auto* literal = std::get_if<Value>(&*read)) {
    const bool partial = now != nullptr && in_part(*literal, *type);
    const auto wanted = coerce(partial ? completed(*literal, bound, *type) : *literal, *type);
    if (!wanted) {
      throw refusal(wanted.error());
    }
    poseidon::triton::to_wire(*wanted, *type, *binding.mutable_literal());
  }
  return binding;
}
// The same for all that one command writes. Throws too if a port is given twice.
std::vector<msg::PortBinding> bindings(const Catalog& catalog, const std::string& node,
                                       Args written, const msg::NodeDefinition* now = nullptr) {
  std::vector<msg::PortBinding> all;
  for (const std::string& each : written) {
    msg::PortBinding next = binding(catalog, node, each, now);
    if (std::ranges::contains(all, next.port(), &msg::PortBinding::port)) {
      throw std::runtime_error("port '" + next.port() + "' is given twice");
    }
    all.push_back(std::move(next));
  }
  return all;
}

// A node on one line, with the ports it binds.
void print(const Catalog& catalog, const msg::NodeDefinition& node, int depth) {
  std::cout << std::format("{:{}}{} {}", "", depth * 2, node.path(), shown(node.type()));
  for (const msg::PortBinding& port : node.ports()) {
    std::string shown = "$" + port.key();
    if (!port.has_key()) {
      // What the catalog cannot read is a `?`: a port the node type lacks, in a file. A literal
      // that does not fit its port comes as the file's text, and is marked.
      const auto type = catalog.type(node.type(), port.port());
      const auto held = type.and_then([&](const Type& wanted) { return value(port, wanted); });
      shown =
          type && !held && port.literal().has_string_value()
              ? std::format("{} (does not fit {})", port.literal().string_value(), type_name(*type))
              : held.transform(poseidon::to_text).value_or("?");
    }
    std::cout << std::format(" {}={}", port.port(), shown);
  }
  std::cout << '\n';
}
// A node with everything below it.
void print_all(const Catalog& catalog, const msg::NodeDefinition& node, int depth = 0) {
  print(catalog, node, depth);
  for (const msg::NodeDefinition& child : node.children()) {
    print_all(catalog, child, depth + 1);
  }
}

int tree(Cli& cli, Args args) {
  const msg::TreeDefinition tree = get(cli, cli.saved(args[0]).library_id());
  std::cout << std::format("{} revision {}\n", tree.name(), tree.revision());
  print_all(Catalog{cli}, tree.root());
  return 0;
}

// The node with that path at or below `node`, or null.
const msg::NodeDefinition* find(const msg::NodeDefinition& node, const std::string& wanted) {
  const msg::NodeDefinition* found = node.path() == wanted ? &node : nullptr;
  for (int child = 0; found == nullptr && child < node.children_size(); ++child) {
    found = find(node.children(child), wanted);
  }
  return found;
}

// Sends the ops that `ops_for` a tree gives as one edit of a saved mission, made against the
// revision the Core has now. If another client's edit came in between, it reads the revision again,
// three times at most.
template <class OpsFor>
msg::EditTreeReply edit(Cli& cli, const std::string& name, const OpsFor& ops_for) {
  for (int tries = 3;; --tries) {
    const msg::TreeDefinition tree = get(cli, cli.saved(name).library_id());
    msg::EditTreeRequest request = ops_for(tree);
    request.set_library_id(tree.library_id());
    request.set_base_revision(tree.revision());
    cli.allowed = tries > 0 ? msg::RESULT_CODE_STALE_REVISION : msg::RESULT_CODE_OK;
    auto reply = cli.call<msg::EditTreeReply, msg::EditTreeRequest>("tree/edit", request);
    if (reply.header().code() != msg::RESULT_CODE_OK) {
      continue;
    }
    cli.say() << std::format("{} is at revision {}{}", tree.name(), reply.revision(),
                             reply.live() ? ", live" : "");
    for (const std::string& node : reply.assigned()) {
      std::cout << ", new node " << node;
    }
    std::cout << '\n' << std::flush;
    return reply;
  }
}

int set(Cli& cli, Args args) {
  const Catalog catalog{cli};
  const std::string& wanted = args[1];
  edit(cli, args[0], [&](const msg::TreeDefinition& tree) {
    const msg::NodeDefinition* node = find(tree.root(), wanted);
    if (node == nullptr) {
      throw std::runtime_error("'" + args[0] + "' has no node " + args[1] +
                               ". `poseidon tree` has them");
    }
    if (const std::string user = wanted.substr(0, wanted.find('/')); user != wanted) {
      throw std::runtime_error(std::format(
          "node {} is inside {}, which stays as it was saved. Set node {}, which uses it: "
          "`poseidon set {} {} <port=value>`",
          wanted, poseidon::tree_name(find(tree.root(), user)->type()), user, args[0], user));
    }
    msg::EditTreeRequest request;
    for (msg::PortBinding& port : bindings(catalog, node->type(), args.subspan(2), node)) {
      msg::SetPort& set = *request.add_ops()->mutable_set();
      set.set_node(wanted);
      *set.mutable_binding() = std::move(port);
    }
    return request;
  });
  // As the Core has it now. Another client may have removed the node since.
  const msg::TreeDefinition tree = get(cli, cli.saved(args[0]).library_id());
  if (const msg::NodeDefinition* node = find(tree.root(), wanted)) {
    print(catalog, *node, 0);
  }
  return 0;
}

int insert(Cli& cli, Args args) {
  msg::EditTreeRequest request;
  msg::InsertNode& insert = *request.add_ops()->mutable_insert();
  insert.set_parent(args[1]);
  const auto position = number<std::uint32_t>(args[2]);
  if (!position && args[2] != "end") {
    throw std::runtime_error("'" + args[2] + "' is not a position: a number from 0, or `end`");
  }
  insert.set_position(position.value_or(UINT32_MAX));
  insert.mutable_node()->set_type(args[3]);
  const Catalog catalog{cli};
  for (msg::PortBinding& port : bindings(catalog, args[3], args.subspan(4))) {
    *insert.mutable_node()->add_ports() = std::move(port);
  }
  const auto reply =
      edit(cli, args[0], [&](const msg::TreeDefinition& /*tree*/) { return request; });
  const msg::TreeDefinition tree = get(cli, cli.saved(args[0]).library_id());
  if (const msg::NodeDefinition* node = find(tree.root(), reply.assigned(0))) {
    print_all(catalog, *node);
  }
  return 0;
}

int remove(Cli& cli, Args args) {
  msg::EditTreeRequest request;
  request.add_ops()->mutable_remove()->set_node(args[1]);
  edit(cli, args[0], [&](const msg::TreeDefinition& /*tree*/) { return request; });
  return 0;
}

// Who asks, if no --as says so.
std::string from_environment() {
  const char* name = std::getenv("POSEIDON_AS");
  return name != nullptr ? name : "";
}

// Asks the Core to give control to a principal, or to nobody.
int control(Cli& cli, const std::string& holder) {
  msg::SetControlRequest request;
  request.set_holder(holder);
  const auto reply = cli.call<msg::SetControlReply, msg::SetControlRequest>("authority/control",
                                                                            request, kCommand);
  cli.say() << in_control(reply.holder(), msg::LEASE_HELD) << '\n';
  return 0;
}
int take(Cli& cli, Args /*args*/) {
  if (cli.client.principal().empty()) {
    throw std::runtime_error("take control as whom? Name yourself with --as or $POSEIDON_AS");
  }
  return control(cli, cli.client.principal());
}
int pass(Cli& cli, Args args) { return control(cli, args[0]); }
int release(Cli& cli, Args /*args*/) { return control(cli, {}); }

// A command. Its usage holds its name and what it takes: every <argument>, perhaps each [option],
// and with `...` any number more.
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
    Command{"types", types,
            "lists the structs and enums a port takes, with their fields and defaults"},
    Command{"trees [--all]", trees,
            "lists the newest revision of each saved tree: library ID, which holds until the\n"
            "                          Core restarts, kind, name@hash. --all lists every revision"},
    Command{"save <file>", save, "saves a mission file as the newest revision of its tree"},
    Command{"get <tree>", get_file, "prints the mission file of a saved tree, as `save` takes it"},
    Command{"delete <name>", remove_tree,
            "deletes the name of a saved tree. Trees that use a revision of it still start"},
    Command{"start <tree> [--watch]", start,
            "starts a saved mission, by name, name@hash or ID. --watch follows it to its end"},
    Command{"stop", stop, "stops the mission, or the fallback tree. The operator's stop"},
    Command{"state", state, "prints the state of the mission"},
    Command{"watch", watch, "follows the summary and the change events until killed"},
    Command{"tree <mission>", tree,
            "prints a saved mission: its revision, and each node by its path"},
    Command{
        "set <mission> <node> <port=value>...", set,
        "binds ports of a node, live if the mission runs. port=$key binds a\n"
        "                          key, port alone its default. A value is as in a mission file:\n"
        "                          speed=2 mode=Fast dwell=90s 'target={x: 60, y: 40}'\n"
        "                          A struct's fields left out stay as they are. Prints the node"},
    Command{"insert <mission> <parent> <position> <type> [port=value]...", insert,
            "adds a node among a parent's children, from 0, or at the end, and prints it.\n"
            "                          Ports as for set, but a struct's fields left out take the\n"
            "                          type's defaults, which `poseidon types` lists"},
    Command{"remove <mission> <node>", remove, "removes a node with everything below it"},
    Command{"take", take,
            "takes control, for whom --as names: nobody else then starts,\n"
            "                          edits, saves or deletes"},
    Command{"pass <name>", pass, "passes control on to another operator"},
    Command{"release", release, "gives control up: any operator may take it"},
};

// Runs a command, and prints why it was not done. Returns the exit code.
int run(const Command& command, std::string principal, const std::string& wanted, Args args) {
  if (!principal.empty() && !poseidon::triton::is_principal(principal)) {
    std::cerr << "poseidon: the name of --as or $POSEIDON_AS must be "
              << poseidon::triton::kPrincipalRule << '\n';
    if (command.run != stop) {
      return 1;
    }
    principal.clear();  // no name is a reason not to stop
  }
  std::optional<Cli> cli;
  try {
    // Before the client: the arguments of one call are made in any order.
    std::jthread patience = command.run == stop ? std::jthread{say_unconfirmed} : std::jthread{};
    cli.emplace(std::move(patience), Client{std::move(principal)}).wanted = wanted;
    return command.run(*cli, args);
  } catch (const std::exception& error) {
    if (cli) {
      cli->patience = {};
    }
    const bool chosen = cli && !cli->name.empty();
    std::cerr << "poseidon: " << (chosen ? cli->name + ": " : "") << error.what() << '\n';
    if (command.run == stop && !chosen) {
      std::cerr << "poseidon: no stop was sent. The robot may still be flying. If you cannot reach "
                   "it, stop it at its platform\n";
    } else if (command.run == stop) {  // a Core whose API hangs stops, and cannot say so
      std::cerr << std::format(
          "poseidon: the stop is not confirmed. The robot may still be flying: `poseidon --core {} "
          "watch` shows it. If that gets no answer, stop it at its platform\n",
          wanted.empty() ? cli->name : wanted);
    }
    return 1;
  }
}

std::string controls_escaped(std::string_view text) {
  std::string shown;
  for (const char each : text) {
    const auto byte = static_cast<unsigned char>(each);
    const bool ascii_control = (byte < 0x20 && each != '\n' && each != '\t') || byte == 0x7f;
    const bool latin_control = byte >= 0x80 && byte < 0xa0 && shown.ends_with('\xc2');
    if (latin_control) {
      shown.pop_back();
    }
    shown += ascii_control || latin_control ? std::format("\\x{:02x}", byte) : std::string{each};
  }
  return shown;
}

class ControlsEscaped : public std::streambuf {
 public:
  explicit ControlsEscaped(std::ostream& out) : out_{&out}, to_{out.rdbuf(this)} {}
  ~ControlsEscaped() override { out_->rdbuf(to_); }
  ControlsEscaped(const ControlsEscaped&) = delete;
  ControlsEscaped& operator=(const ControlsEscaped&) = delete;
  ControlsEscaped(ControlsEscaped&&) = delete;
  ControlsEscaped& operator=(ControlsEscaped&&) = delete;

 private:
  std::streamsize xsputn(const char* text, std::streamsize size) override {
    const std::string shown = controls_escaped({text, static_cast<std::size_t>(size)});
    const auto length = static_cast<std::streamsize>(shown.size());
    return to_->sputn(shown.data(), length) == length ? size : 0;
  }
  int_type overflow(int_type next) override {
    const char each = traits_type::to_char_type(next);
    return xsputn(&each, 1) == 1 ? next : traits_type::eof();
  }
  int sync() override { return to_->pubsync(); }

  std::ostream* out_;
  std::streambuf* to_;
};

}  // namespace

// poseidon [--core <name|id>] [--as <name>] <command> [<argument>...]
// --as is who asks, a name in the Core's authority file, or else $POSEIDON_AS is. Without either a
// command may read and stop.
// Zenoh is configured by the file $ZENOH_CONFIG names. Exits 0 when the command was done, 1 when
// it was not, 2 when it was not a command.
int main(int argc, char** argv) {
  const ControlsEscaped output{std::cout};
  const ControlsEscaped errors{std::cerr};
  const std::span<char*> words = std::span{argv, static_cast<std::size_t>(argc)}.subspan(1);
  std::vector<std::string> args{words.begin(), words.end()};
  std::string wanted;
  std::string principal = from_environment();
  while (args.size() >= 2 && (args[0] == "--core" || args[0] == "--as")) {
    (args[0] == "--core" ? wanted : principal) = args[1];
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
                            return command->usage.contains("...") ||
                                   command->usage.contains("[" + option + "]");
                          });
  if (!fits) {
    std::ostream& out = help ? std::cout : std::cerr;
    out << "usage: poseidon [--core <name|id>] [--as <name>] <command>\n"
           "--as says who commands, or else $POSEIDON_AS does\n";
    for (const Command& known : kCommands) {
      // A long usage has a line of its own.
      out << std::format(
          "  {:<24}{}{}\n", known.usage, known.usage.size() > 22 ? "\n" : "",
          known.usage.size() > 22 ? std::format("{:26}{}", "", known.does) : known.does);
    }
    return help ? 0 : 2;
  }
  return run(*command, principal, wanted, std::span{args}.subspan(1));
}
