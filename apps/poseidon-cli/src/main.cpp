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
#include <random>
#include <ranges>
#include <regex>
#include <set>
#include <span>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/core/engine/columns.hpp"
#include "poseidon/core/engine/terminal.hpp"
#include "poseidon/core/engine/tree.hpp"
#include "poseidon/core/yaml.hpp"
#include "poseidon/triton/client.hpp"
#include "poseidon/triton/principal.hpp"
#include "poseidon/triton/proof.hpp"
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

template <class Enum>
std::string word(Enum value) {
  const auto* type = google::protobuf::GetEnumDescriptor<Enum>();
  const auto* named = type->FindValueByNumber(value);
  if (named == nullptr) {
    return std::to_string(value);
  }
  const auto words = std::ranges::count_if(
      type->name(), [](unsigned char letter) { return std::isupper(letter) != 0; });
  std::string text{named->name().substr(type->name().size() + static_cast<std::size_t>(words))};
  std::ranges::transform(text, text.begin(), [](unsigned char letter) {
    return letter == '_' ? ' ' : static_cast<char>(std::tolower(letter));
  });
  return text;
}

template <class Number>
std::optional<Number> number(std::string_view text) {
  Number value{};
  const char* last = std::to_address(text.end());
  const auto [end, error] = std::from_chars(std::to_address(text.begin()), last, value);
  return error == std::errc{} && end == last ? std::optional{value} : std::nullopt;
}

std::string key(const msg::SavedTree& tree) {
  return poseidon::Revision{.name = tree.name(), .hash = tree.hash()}.key();
}
std::string shown(const std::string& key) {
  return key.substr(0, poseidon::tree_name(key).size() + 7);
}
std::string shown(const msg::SavedTree& tree) { return shown(key(tree)); }

std::optional<std::size_t> listed() {
  if (std::getenv("ZENOH_CONFIG") == nullptr) {
    return 0;
  }
  const auto read = poseidon::binding_from_yaml(zenoh::Config::from_env().get("connect/endpoints"));
  const auto* value = read ? std::get_if<poseidon::Value>(&*read) : nullptr;
  const auto* list = value != nullptr ? std::get_if<poseidon::List>(value) : nullptr;
  return list != nullptr ? std::optional{list->size()} : std::nullopt;
}

struct Cli {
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

  [[nodiscard]] std::ostream& say() const { return std::cout << name << ": "; }

  template <class Reply, class Request>
  Reply call(const std::string& operation, const Request& request = {},
             std::chrono::milliseconds timeout = kEdit, bool hold_on = false) {
    return accepted(client.call<Reply>(core() + operation, request, timeout, hold_on));
  }
  template <class Reply, class Request>
  Reply call_once(const std::string& operation, Request request) {
    const std::string key = core() + operation;
    const auto answers =
        client.get(key, client.sealed(key, std::move(request)), std::chrono::seconds{1});
    Reply reply;
    if (answers.empty() || !answers.front().ok || !reply.ParseFromString(answers.front().payload)) {
      throw std::runtime_error("no answer");
    }
    client.learn(key, reply.header());
    return accepted(std::move(reply));
  }
  template <class Reply>
  [[nodiscard]] Reply accepted(Reply reply) const {
    if (reply.header().code() != msg::RESULT_CODE_OK && reply.header().code() != allowed) {
      throw std::runtime_error(
          std::format("refused, {}: {}", word(reply.header().code()), reply.header().message()));
    }
    return reply;
  }
  std::vector<msg::SavedTree> library() {
    const auto reply = call<msg::ListSavedTreesReply, msg::ListSavedTreesRequest>("library/list");
    return {reply.trees().begin(), reply.trees().end()};
  }
  std::map<std::uint32_t, std::string> names() {
    std::map<std::uint32_t, std::string> names;
    for (const msg::SavedTree& tree : library()) {
      names[tree.library_id()] = tree.newest() ? tree.name() : shown(tree);
    }
    return names;
  }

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
  std::jthread patience;
  Client client;
  msg::ResultCode allowed = msg::RESULT_CODE_OK;
  std::string wanted;
  std::string prefix;
  std::string name;
};

std::string in_control(const std::string& holder, msg::Lease lease) {
  return "control is with " + (holder.empty() ? "nobody" : holder) +
         (lease == msg::LEASE_LAPSED ? ", who has gone silent" : "");
}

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

std::string line(const msg::Summary& summary, const std::map<std::uint32_t, std::string>& names) {
  const auto name = names.find(summary.library_id());
  return std::format(
      "{}{}{}{}, {} faults", name == names.end() ? "" : name->second + " ", word(summary.state()),
      summary.fallback_active() ? ", the fallback tree is flying" : "",
      !summary.active_node().empty() ? std::format(", behavior is node {}", summary.active_node())
                                     : "",
      summary.fault_count());
}

enum class Until : std::uint8_t { Killed, Started, Ended };

msg::TreeDefinition get(Cli& cli, const msg::GetTreeRequest& request) {
  return cli.call<msg::GetTreeReply, msg::GetTreeRequest>("tree/get", request).tree();
}
msg::GetTreeRequest mission_tree(std::uint32_t library_id) {
  msg::GetTreeRequest request;
  request.set_library_id(library_id);
  return request;
}
msg::GetTreeRequest fallback_tree() {
  msg::GetTreeRequest request;
  request.set_fallback(true);
  return request;
}
msg::TreeDefinition get(Cli& cli, std::uint32_t library_id) {
  return get(cli, mission_tree(library_id));
}

using Types = std::map<std::string, std::string>;
void add_types(const msg::NodeDefinition& node, const std::string& inside, Types& types) {
  const std::string type = inside + std::string{poseidon::tree_name(node.type())};
  types.emplace(node.path(), type);
  for (const msg::NodeDefinition& child : node.children()) {
    add_types(child, child.path().starts_with(node.path() + "/") ? type + "/" : inside, types);
  }
}
std::string named(const std::string& path, const Types& types) {
  const auto type = types.find(path);
  return type == types.end() ? path : path + " " + type->second;
}
void print(const msg::NodeStatusChanged& node, const Types& types) {
  std::cout << std::format("node {} {}\n", named(node.node(), types), word(node.status()));
}
std::string text(const msg::MissionError& error) {
  const std::string node =
      error.node().empty() ? "" : std::format(": node {} ({})", error.node(), error.type());
  return error.message().empty() ? node : node + ": " + error.message();
}
zenoh::Sample next(const Client::Feed& feed, bool to_the_end, const auto& between) {
  const auto silent = std::chrono::steady_clock::now() + std::chrono::seconds{5};
  for (;;) {
    between();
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

using PortValues = google::protobuf::RepeatedPtrField<msg::PortValue>;
void print(Cli& cli, const std::string& lead, const PortValues& values, std::uint32_t mission);

msg::GetMissionStateReply report(Cli& cli, const std::map<std::uint32_t, std::string>& names) {
  auto reply = mission(cli);
  std::cout << line(reply.summary(), names) << '\n';
  if (reply.has_error()) {
    std::cout << "the mission failed" << text(reply.error()) << '\n';
  }
  if (!reply.restart_note().empty()) {
    std::cout << reply.restart_note() << '\n';
  }
  if (!reply.role().empty()) {
    std::cout << "its role is " << reply.role() << '\n';
  }
  if (const msg::Summary& now = reply.summary(); !now.holder().empty()) {
    std::cout << in_control(now.holder(), now.lease()) << '\n';
  }
  print(cli, "started with", reply.arguments(), reply.summary().library_id());
  print(cli, "ended with", reply.outputs(), reply.summary().library_id());
  return reply;
}

void keep_control(const Cli& cli, const msg::Summary& now) {
  if (now.holder().empty() || now.holder() != cli.client.principal()) {
    return;
  }
  const std::string key = cli.prefix + "authority/renew";
  const auto answers = cli.client.get(key, cli.client.sealed(key, msg::RenewControlRequest{}),
                                      std::chrono::seconds{1});
  msg::RenewControlReply reply;
  if (!answers.empty() && answers.front().ok && reply.ParseFromString(answers.front().payload)) {
    cli.client.learn(key, reply.header());
  }
}

struct Sampling {
  explicit Sampling(Args args) {
    constexpr std::string_view kEvery = "--every=";
    for (const std::string& arg : args) {
      if (!arg.starts_with("--")) {
        keys.push_back(arg);
        continue;
      }
      const double seconds =
          arg.starts_with(kEvery) ? number<double>(arg.substr(kEvery.size())).value_or(0) : 0;
      const bool fits = seconds >= 0.1 && seconds <= 3600;
      if (!fits) {
        throw std::runtime_error("'" + arg +
                                 "' is not --every=<seconds>, with a number from 0.1 to 3600");
      }
      every = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>{seconds});
    }
  }
  using Clock = std::chrono::steady_clock;
  Clock::duration every = std::chrono::seconds{1};
  std::vector<std::string> keys;
};

std::string age(const msg::KeyValue& sent) {
  return std::format("{:.1f} s old", static_cast<double>(sent.age_ms()) / 1000);
}

std::expected<Value, std::string> value_of(const msg::KeyValue& sent, const Type& type) {
  return poseidon::triton::from_wire(sent.value(), type).and_then([&type](const Value& value) {
    return coerce(value, type);
  });
}

struct Values {
  Values(Cli& core, const std::vector<std::string>& names) : cli{&core} {
    request.mutable_keys()->Assign(names.begin(), names.end());
    learn();
  }
  void learn() {
    const auto known = poseidon::triton::from_wire(
        cli->call<msg::ListTypesReply, msg::ListTypesRequest>("catalog/types").types());
    listed = cli->call<msg::ListKeysReply, msg::ListKeysRequest>("catalog/keys");
    types.clear();
    for (const msg::KeySpec& key : listed.keys()) {
      if (auto type = poseidon::triton::from_wire(key.type(), known)) {
        types.emplace(key.name(), *std::move(type));
      }
    }
    for (const std::string& name : request.keys()) {
      std::ignore = type(name);
    }
  }
  [[nodiscard]] const Type& type(const std::string& key) const {
    const auto found = types.find(key);
    if (found == types.end()) {
      throw std::runtime_error("no key '" + key + "'. `poseidon keys` lists them");
    }
    return found->second;
  }
  msg::ReadKeysReply now() {
    auto reply = cli->call_once<msg::ReadKeysReply>("blackboard/read", request);
    if (boot != reply.boot()) {
      learn();
      boot = reply.boot();
    }
    return reply;
  }
  [[nodiscard]] std::optional<Value> value(const msg::KeyValue& sent) const {
    if (!sent.has_value()) {
      return std::nullopt;
    }
    auto read = value_of(sent, type(sent.key()));
    if (!read) {
      throw std::runtime_error("key '" + sent.key() + "' " + read.error());
    }
    return *std::move(read);
  }

  Cli* cli;
  msg::ReadKeysRequest request;
  msg::ListKeysReply listed;
  std::map<std::string, Type> types;
  std::uint32_t boot = 0;
};

struct Watcher {
  void look() {
    if (!values || Sampling::Clock::now() < next_look) {
      return;
    }
    std::string line = "values:";
    try {
      const msg::ReadKeysReply now = values->now();
      for (const msg::KeyValue& sent : now.values()) {
        const auto value = values->value(sent);
        line += std::format(" {}={}", sent.key(), value ? to_text(*value) : "?");
        if (sent.age_ms() > 1000) {
          line += std::format(" ({})", age(sent));
        }
      }
    } catch (const std::runtime_error& error) {
      line += std::format(" {}", error.what());
    }
    std::cout << line << '\n';
    next_look = Sampling::Clock::now() + every;
  }

  void catch_up() {
    try {
      names = cli->names();
      msg::GetMissionStateReply now = report(*cli, names);
      seen = now.summary();
      types.clear();
      if (now.nodes_size() > 0) {
        learn(now.nodes_of_fallback() ? fallback_tree() : mission_tree(seen.library_id()));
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
    } catch (const std::runtime_error& error) {
      std::cout << "asking again how the mission stands: " << error.what() << '\n';
    }
  }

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

  void learn(const msg::GetTreeRequest& tree) {
    types.clear();
    try {
      add_types(get(*cli, tree).root(), "", types);
    } catch (const std::runtime_error& error) {
      std::cout << "the types of the nodes are not known: " << error.what() << '\n';
    }
  }

  void tell(const msg::MissionChanged& mission) {
    const auto name = names.find(mission.library_id());
    std::cout << std::format("mission {} {} ({}){}\n", name != names.end() ? name->second : "?",
                             word(mission.state()), word(mission.cause()), text(mission.error()));
    print(*cli, "ended with", mission.outputs(), mission.library_id());
    if (mission.cause() == msg::MISSION_CAUSE_FALLBACK) {
      learn(fallback_tree());
    } else if (mission.state() == msg::MISSION_STATE_RUNNING) {
      learn(mission_tree(mission.library_id()));
    }
  }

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
          until = Until::Ended;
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
    keep_control(*cli, summary);
    check(summary, summary.latest_sequence());
    summary.clear_latest_sequence();
    if (until == Until::Killed && summary.SerializeAsString() != last) {
      std::cout << "summary: " << line(summary, names) << '\n';
      last = summary.SerializeAsString();
    }
  }

  Cli* cli = nullptr;
  Until until = Until::Killed;
  std::map<std::uint32_t, std::string> names;
  Types types;
  msg::Summary seen;
  bool behind = false;
  std::string last;
  std::optional<msg::MissionState> ended;
  std::optional<Values> values;
  Sampling::Clock::duration every{};
  Sampling::Clock::time_point next_look;
};

void give(const zenoh::Sample& sample, auto& follower) {
  const std::string payload = sample.get_payload().as_string();
  msg::Summary summary;
  msg::ChangeEventBatch batch;
  if (!sample.get_keyexpr().as_string_view().ends_with("events")) {
    if (summary.ParseFromString(payload)) {
      follower.take(std::move(summary));
    }
  } else if (batch.ParseFromString(payload) && batch.events_size() > 0) {
    follower.take(batch);
  }
}

int follow(const Client::Feed& feed, Watcher watcher) {
  while (!watcher.ended) {
    const zenoh::Sample sample =
        next(feed, watcher.until != Until::Killed, [&watcher] { watcher.look(); });
    give(sample, watcher);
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

struct Catalog {
  explicit Catalog(Cli& cli)
      : types{poseidon::triton::from_wire(
            cli.call<msg::ListTypesReply, msg::ListTypesRequest>("catalog/types").types())},
        nodes{cli.call<msg::ListNodesReply, msg::ListNodesRequest>("catalog/nodes")} {}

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

  [[nodiscard]] const msg::NodeManifest* node(const std::string& type) const {
    const auto made = std::ranges::find(nodes.nodes(), type, &msg::NodeManifest::type);
    return made == nodes.nodes().end() ? nullptr : &*made;
  }

  poseidon::TypeTable types;
  msg::ListNodesReply nodes;
};

void print(const google::protobuf::RepeatedPtrField<msg::PortSpec>& ports,
           const poseidon::TypeTable& types) {
  for (const msg::PortSpec& port : ports) {
    std::string description = port.description();
    std::ranges::replace(description, '\n', ' ');
    const auto type = poseidon::triton::from_wire(port.type(), types);
    std::string fallback = port.has_default_key() ? " = $" + port.default_key() : "";
    if (port.has_default_value()) {
      const auto value = type ? poseidon::triton::from_wire(port.default_value(), *type)
                              : std::unexpected{std::string{}};
      fallback = " = " + value.transform(poseidon::to_text).value_or("?");
    }
    std::cout << std::format("  {} {} {}{}  {}\n", word(port.direction()), port.name(),
                             type.transform(poseidon::type_name).value_or("?"), fallback,
                             description);
  }
}

int nodes(Cli& cli, Args /*args*/) {
  const Catalog catalog{cli};
  for (const msg::NodeManifest& node : catalog.nodes.nodes()) {
    std::cout << std::format("{} {}  {}\n", word(node.kind()), node.type(), node.description());
    print(node.ports(), catalog.types);
  }
  return 0;
}

int types(Cli& cli, Args /*args*/) {
  const auto listed = cli.call<msg::ListTypesReply, msg::ListTypesRequest>("catalog/types");
  for (const auto& [name, type] : poseidon::triton::from_wire(listed.types())) {
    std::cout << (type.kind == Type::Enum ? "enum " : "struct ") << name << '\n';
    for (const std::string& symbol : type.symbols) {
      std::cout << "  " << symbol << '\n';
    }
    for (const poseidon::FieldSpec& field : type.fields) {
      const bool required = !coerce(poseidon::Record{}, Type::structure(name, {field}));
      const std::string exact =
          field.decimals ? std::format(" to {} decimals", *field.decimals) : "";
      std::cout << std::format("  {} {}{}{}\n", field.name, type_name(field.type), exact,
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
                << (tree.hash().empty() ? "  cannot be used" : "")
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
    if (tree.hash().empty()) {
      cli.say() << tree.name() << " is deleted. What it meant could not be read, and its revisions "
                << "stay in the folder 'revisions' of the Core\n";
      return 0;
    }
    cli.say() << key(tree)
              << (tree.revision() > 1 ? " is deleted, with its edits\n" : " is deleted\n");
  }
  std::cerr
      << "poseidon: `poseidon get` prints the file of each until a clean-up. Save one to bring it "
         "back\n";
  return 0;
}

std::string kibibytes(std::uint64_t bytes) {
  return std::format("{:.1f} KiB", static_cast<double>(bytes) / 1024);
}

void print(const std::vector<msg::UnneededTree>& unneeded, const std::set<std::string>& names) {
  for (const msg::UnneededTree& tree : unneeded) {
    const std::string hash = poseidon::hex(tree.hash());
    std::cout << (tree.name().empty()
                      ? std::format("{}  {}  its file cannot be read\n", hash,
                                    kibibytes(tree.size()))
                      : std::format("{}@{}  {}  {}\n", tree.name(), hash, kibibytes(tree.size()),
                                    names.contains(tree.name()) ? "older" : "its name is deleted"));
  }
}

void erase(Cli& cli, const std::vector<msg::UnneededTree>& unneeded) {
  constexpr std::ptrdiff_t kAtOnce = 100;
  std::size_t erased = 0;
  for (const auto& some : unneeded | std::views::chunk(kAtOnce)) {
    msg::CleanLibraryRequest request;
    for (const msg::UnneededTree& tree : some) {
      request.add_erase(tree.hash());
    }
    try {
      erased += static_cast<std::size_t>(
          cli.call<msg::CleanLibraryReply, msg::CleanLibraryRequest>("library/clean", request)
              .trees_size());
    } catch (const std::exception& error) {
      throw std::runtime_error(
          std::format("{}\nat least {} of {} are erased. `poseidon clean` lists "
                      "what is left",
                      error.what(), erased, unneeded.size()));
    }
  }
  cli.say() << erased << " erased\n";
}

int clean(Cli& cli, Args args) {
  if (!args.empty() && args[0] != "--erase") {
    throw std::runtime_error("clean takes --erase, or nothing to only list");
  }
  const auto reply =
      cli.call<msg::CleanLibraryReply, msg::CleanLibraryRequest>("library/clean", {});
  std::vector<msg::UnneededTree> unneeded{reply.trees().begin(), reply.trees().end()};
  if (unneeded.empty()) {
    cli.say() << "nothing to erase: every revision is needed\n";
    return 0;
  }
  std::ranges::stable_sort(unneeded, {}, &msg::UnneededTree::name);
  std::set<std::string> names;
  std::uint64_t bytes = 0;
  const auto saved = cli.call<msg::ListSavedTreesReply, msg::ListSavedTreesRequest>("library/list");
  for (const msg::SavedTree& tree : saved.trees()) {
    names.insert(tree.name());
  }
  for (const msg::UnneededTree& tree : unneeded) {
    bytes += tree.size();
  }
  print(unneeded, names);
  cli.say() << std::format("nothing needs {} {}, {}{}\n", unneeded.size(),
                           unneeded.size() == 1 ? "revision" : "revisions", kibibytes(bytes),
                           args.empty() ? ". `poseidon clean --erase` erases them for good" : "");
  if (!args.empty()) {
    erase(cli, unneeded);
  }
  return 0;
}

std::string text_of(const std::string& path) {
  std::ifstream file{path};
  if (!file || std::filesystem::is_directory(path)) {
    throw std::runtime_error("cannot read " + path);
  }
  return {std::istreambuf_iterator<char>{file}, {}};
}

int check(Cli& cli, Args args) {
  msg::CheckTreeRequest request;
  request.set_file(text_of(args[0]));
  cli.call<msg::CheckTreeReply, msg::CheckTreeRequest>("library/check", request);
  cli.say() << args[0] << " compiles\n";
  return 0;
}

int save(Cli& cli, Args args) {
  msg::SaveTreeRequest request;
  request.set_file(text_of(args[0]));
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
    throw std::runtime_error(
        "'" + args[0] + "' cannot be used, and has no file here. " +
        "If older revisions have one, `poseidon trees --all` has their name@hash");
  }
  msg::GetSavedTreeRequest request;
  request.set_hash(tree.hash());
  std::cout
      << cli.call<msg::GetSavedTreeReply, msg::GetSavedTreeRequest>("library/get", request).file();
  if (tree.revision() > 1) {
    std::cerr << "poseidon: this file is without the edits made on the Core. "
                 "`poseidon tree` prints them\n";
  }
  return 0;
}

int stop(Cli& cli, Args /*args*/) {
  const auto reply = cli.call<msg::StopMissionReply, msg::StopMissionRequest>("execution/stop", {},
                                                                              kCommand, true);
  cli.patience = {};
  cli.say() << (reply.outcome() == msg::OUTCOME_APPLIED ? "stopped\n" : "nothing is running\n");
  return 0;
}

int watch(Cli& cli, Args args) {
  Sampling sampling{args};
  const Client::Feed feed = cli.client.subscribe(cli.core() + "status/*");
  Watcher watcher;
  watcher.cli = &cli;
  watcher.behind = true;
  if (!sampling.keys.empty()) {
    watcher.values.emplace(cli, sampling.keys);
    watcher.every = sampling.every;
  }
  watcher.catch_up();
  return follow(feed, std::move(watcher));
}

int keys(Cli& cli, Args /*args*/) {
  const Values vehicle{cli, {}};
  for (const msg::KeySpec& key : vehicle.listed.keys()) {
    const auto type = vehicle.types.find(key.name());
    std::cout << std::format("{} {} {}  {}\n", word(key.role()), key.name(),
                             type == vehicle.types.end() ? "?" : type_name(type->second),
                             key.description());
  }
  return 0;
}

int read(Cli& cli, Args args) {
  const Values values{cli, {args.begin(), args.end()}};
  const auto now = cli.call<msg::ReadKeysReply>("blackboard/read", values.request, kCommand);
  for (const msg::KeyValue& sent : now.values()) {
    const auto value = values.value(sent);
    if (value) {
      std::cout << std::format("{}={}  {}\n", sent.key(), to_text(*value), age(sent));
    } else {
      std::cout << sent.key() << " has no value"
                << (sent.has_age_ms() ? ": the last is " + age(sent) : "") << '\n';
    }
  }
  return 0;
}

struct Flown {
  void take(const msg::ChangeEventBatch& batch) {
    for (const msg::ChangeEvent& event : batch.events()) {
      if (event.has_mission() && !over) {
        take(event.mission(), batch.boot());
      }
    }
  }
  void take(const msg::MissionChanged& mission, std::uint32_t boot) {
    if (mission.cause() == msg::MISSION_CAUSE_EDITED) {
      return;
    }
    if (mission.state() == msg::MISSION_STATE_RUNNING) {
      const bool goes_on = mission.cause() == msg::MISSION_CAUSE_RESTART;
      over = begun_in.has_value() && !goes_on;
      begun_in = boot;
    } else if (begun_in) {
      outcome = mission.state();
      over = outcome != msg::MISSION_STATE_FAILED;
    }
  }
  void take(const msg::GetMissionStateReply& state) {
    if (begun_in != state.summary().boot()) {
      over = over || state.restart_note().empty();
      begun_in = state.summary().boot();
    }
    take(state.summary());
  }
  void take(const msg::Summary& now) {
    const bool flies = now.state() == msg::MISSION_STATE_RUNNING || now.fallback_active();
    if (over || (!flies && !begun_in) || begun_in.value_or(now.boot()) != now.boot()) {
      return;
    }
    begun_in = now.boot();
    if (!flies) {
      outcome = now.state();
    }
    over = !flies;
  }
  const std::string& behavior_in(Cli& cli, const msg::Summary& now) {
    const bool fallback = now.fallback_active();
    const std::tuple tree{now.boot(), fallback, now.library_id(), now.revision()};
    if (typed != tree) {
      types.clear();
      try {
        add_types(get(cli, fallback ? fallback_tree() : mission_tree(now.library_id())).root(), "",
                  types);
        typed = tree;
        untyped.clear();
      } catch (const std::runtime_error& error) {
        if (std::exchange(untyped, error.what()) != error.what()) {
          std::cerr << "poseidon: the track has no types of behaviors: " << error.what() << '\n';
        }
      }
    }
    if (const std::string& node = now.active_node(); !node.empty()) {
      const auto type = types.find(node);
      behavior =
          std::format("{},{},{}", fallback ? "fallback" : "mission", node,
                      type == types.end() ? "" : type->second.substr(type->second.rfind('/') + 1));
    }
    return behavior;
  }

  std::optional<std::uint32_t> begun_in;
  bool over = false;
  msg::MissionState outcome = msg::MISSION_STATE_UNSPECIFIED;
  std::optional<std::tuple<std::uint32_t, bool, std::uint32_t, std::uint32_t>> typed;
  Types types;
  std::string behavior = ",,";
  std::string untyped;
};

void take_all(const Client::Feed& feed, Flown& flown) {
  for (auto got = feed.handler().try_recv(); std::holds_alternative<zenoh::Sample>(got);
       got = feed.handler().try_recv()) {
    give(std::get<zenoh::Sample>(got), flown);
  }
}

std::string cells(Values& values) {
  std::string all;
  const msg::ReadKeysReply now = values.now();
  for (const msg::KeyValue& sent : now.values()) {
    const auto value = values.value(sent);
    all += poseidon::csv_cells_after_comma(values.type(sent.key()), value ? &*value : nullptr);
  }
  return all;
}

void put(const std::string& row) {
  if (!(std::cout << row << '\n')) {
    throw std::runtime_error("cannot write the track");
  }
}

int track(Cli& cli, Args args) {
  using Clock = Sampling::Clock;
  const Sampling sampling{args};
  if (sampling.keys.empty()) {
    throw std::runtime_error("a track needs a key. `poseidon keys` lists them");
  }
  const Client::Feed feed = cli.client.subscribe(cli.core() + "status/*");
  Values values{cli, sampling.keys};
  std::string columns;
  for (const std::string& key : sampling.keys) {
    columns += poseidon::csv_columns_after_comma(key, values.type(key));
  }
  put("time" + columns + ",tree,node,behavior");
  Flown flown;
  while (!flown.begun_in) {
    std::this_thread::sleep_for(std::chrono::milliseconds{20});
    take_all(feed, flown);
  }
  const auto begin = Clock::now();
  std::string trouble;
  for (auto next = begin; !flown.over; take_all(feed, flown)) {
    if (Clock::now() < next) {
      std::this_thread::sleep_for(std::chrono::milliseconds{20});
      continue;
    }
    const std::chrono::duration<double> time = Clock::now() - begin;
    next = std::max(next + sampling.every, Clock::now());
    std::string row;
    try {
      const auto state = cli.call_once<msg::GetMissionStateReply>("execution/state",
                                                                  msg::GetMissionStateRequest{});
      take_all(feed, flown);
      flown.take(state);
      row = std::format("{:.2f}{},{}", time.count(), cells(values),
                        flown.behavior_in(cli, state.summary()));
      trouble.clear();
    } catch (const std::runtime_error& error) {
      if (std::exchange(trouble, error.what()) != error.what()) {
        std::cerr << "poseidon: the track has a gap: " << error.what() << '\n';
      }
    }
    take_all(feed, flown);
    if (!row.empty() && !flown.over) {
      put(row);
    }
  }
  return flown.outcome == msg::MISSION_STATE_SUCCEEDED ? 0 : 1;
}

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

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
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

struct Written {
  [[nodiscard]] std::runtime_error refusal(const std::string& why) const {
    return std::runtime_error(std::format("{} '{}' {}{}", kind, name, why, hint(text, type, name)));
  }
  [[nodiscard]] poseidon::Binding read() const {
    auto bound = poseidon::binding_from_yaml(text);
    if (!bound) {
      throw refusal(bound.error());
    }
    return *std::move(bound);
  }
  void fit(const Value& value, msg::Value& sent) const {
    const auto fitted = coerce(value, type);
    if (!fitted) {
      throw refusal(fitted.error());
    }
    poseidon::triton::to_wire(*fitted, type, sent);
  }

  std::string_view kind;
  std::string name;
  std::string_view text;
  Type type;
};

msg::PortBinding binding(const Catalog& catalog, const std::string& node, std::string_view written,
                         const msg::NodeDefinition* now = nullptr) {
  msg::PortBinding binding;
  const std::size_t equals = written.find('=');
  binding.set_port(std::string{written.substr(0, equals)});
  const auto type = catalog.type(node, binding.port());
  msg::PortBinding bound = binding;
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
  const Written given{
      .kind = "port", .name = binding.port(), .text = written.substr(equals + 1), .type = *type};
  const poseidon::Binding read = given.read();
  if (const auto* key = std::get_if<poseidon::Ref>(&read)) {
    binding.set_key(key->key);
  } else if (const auto* literal = std::get_if<Value>(&read)) {
    const bool partial = now != nullptr && in_part(*literal, *type);
    given.fit(partial ? completed(*literal, bound, *type) : *literal, *binding.mutable_literal());
  }
  return binding;
}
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

struct Interface {
  Interface(Cli& cli, msg::TreeDefinition tree)
      : mission{std::move(tree)},
        types{poseidon::triton::from_wire(
            cli.call<msg::ListTypesReply, msg::ListTypesRequest>("catalog/types").types())} {}

  [[nodiscard]] std::optional<Type> type(const std::string& port) const {
    const auto found = std::ranges::find(mission.interface(), port, &msg::PortSpec::name);
    return found == mission.interface().end() ? std::nullopt
                                              : poseidon::triton::from_wire(found->type(), types);
  }
  [[nodiscard]] std::string unknown(const std::string& input) const {
    std::string known;
    for (const msg::PortSpec& port : mission.interface()) {
      if (port.direction() == msg::PORT_DIRECTION_INPUT) {
        known += (known.empty() ? "" : ", ") + port.name();
      }
    }
    return std::format("'{}' has no input '{}', {}", mission.name(), input,
                       known.empty() ? "and takes none" : "only: " + known);
  }
  [[nodiscard]] std::optional<msg::PortValue> read(const std::string& written) const {
    const auto read = poseidon::argument_from_yaml(written);
    if (!read) {
      const std::size_t equals = written.find('=');
      throw std::runtime_error(read.error() +
                               (equals == std::string::npos
                                    ? ""
                                    : hint(std::string_view{written}.substr(equals + 1), Type::Bool,
                                           written.substr(0, equals))));
    }
    msg::PortValue argument;
    argument.set_port(read->input);
    const auto input = std::ranges::find_if(mission.interface(), [&](const msg::PortSpec& port) {
      return port.name() == argument.port() && port.direction() == msg::PORT_DIRECTION_INPUT;
    });
    const auto wanted = type(argument.port());
    if (input == mission.interface().end() || !wanted) {
      throw std::runtime_error(unknown(argument.port()));
    }
    if (!read->value) {
      return std::nullopt;
    }
    const Written given{.kind = "input",
                        .name = read->input,
                        .text = std::string_view{written}.substr(read->input.size() + 1),
                        .type = *wanted};
    given.fit(*read->value, *argument.mutable_value());
    return argument;
  }
  [[nodiscard]] std::string line(const PortValues& values) const {
    std::string line;
    for (const msg::PortValue& argument : values) {
      const auto wanted = type(argument.port());
      const auto value = !wanted ? std::unexpected{std::string{}}
                                 : poseidon::triton::from_wire(argument.value(), *wanted);
      line +=
          std::format(" {}={}", argument.port(), value.transform(poseidon::to_text).value_or("?"));
    }
    return line;
  }

  msg::TreeDefinition mission;
  poseidon::TypeTable types;
};

void print(Cli& cli, const std::string& lead, const PortValues& values, std::uint32_t mission) {
  if (values.empty()) {
    return;
  }
  std::string line;
  try {
    line = Interface{cli, get(cli, mission)}.line(values);
  } catch (const std::runtime_error& error) {
    line = std::string{" values that cannot be read: "} + error.what();
  }
  std::cout << lead << line << '\n';
}

int start(Cli& cli, Args args) {
  msg::StartMissionRequest request;
  const msg::SavedTree tree = cli.saved(args[0]);
  if (poseidon::tree_name(args[0]) != args[0] && tree.revision() != 1) {
    throw std::runtime_error(shown(tree) + " was edited since. `start " +
                             std::to_string(tree.library_id()) + "` flies it with the edits");
  }
  request.set_library_id(tree.library_id());
  bool watched = false;
  std::vector<std::string> given;
  for (const std::string& word : args.subspan(1)) {
    if (word == "--watch") {
      watched = true;
    } else {
      given.push_back(word);
    }
  }
  if (!given.empty()) {
    const Interface inputs{cli, get(cli, tree.library_id())};
    for (const std::string& word : given) {
      if (auto argument = inputs.read(word)) {
        *request.add_arguments() = *std::move(argument);
      }
    }
  }
  const Client::Feed feed = cli.client.subscribe(cli.core() + "status/*");
  Watcher watcher;
  watcher.cli = &cli;
  if (watched) {
    watcher.names = cli.names();
    watcher.seen = mission(cli).summary();
  }
  const auto reply = cli.call<msg::StartMissionReply, msg::StartMissionRequest>("execution/start",
                                                                                request, kCommand);
  const bool flying = reply.outcome() == msg::OUTCOME_NO_EFFECT;
  cli.say() << args[0] << (flying ? " is already running\n" : " started\n");
  watcher.until = flying ? Until::Ended : Until::Started;
  return watched ? follow(feed, std::move(watcher)) : 0;
}

void print(const Catalog& catalog, const msg::NodeDefinition& node, int depth) {
  std::cout << std::format("{:{}}{} {}", "", depth * 2, node.path(), shown(node.type()));
  for (const msg::PortBinding& port : node.ports()) {
    std::string shown = "$" + port.key();
    if (!port.has_key()) {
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
void print_all(const Catalog& catalog, const msg::NodeDefinition& node, int depth = 0) {
  print(catalog, node, depth);
  for (const msg::NodeDefinition& child : node.children()) {
    print_all(catalog, child, depth + 1);
  }
}

int fallback(Cli& cli, Args /*args*/) {
  const msg::TreeDefinition tree = get(cli, fallback_tree());
  std::cout << tree.name() << '\n';
  print_all(Catalog{cli}, tree.root());
  return 0;
}

int tree(Cli& cli, Args args) {
  const msg::TreeDefinition tree = get(cli, cli.saved(args[0]).library_id());
  std::cout << std::format("{} revision {}\n", tree.name(), tree.revision());
  const Catalog catalog{cli};
  print(tree.interface(), catalog.types);
  print_all(catalog, tree.root());
  return 0;
}

int state(Cli& cli, Args /*args*/) {
  report(cli, cli.names());
  return 0;
}

struct FailurePrinter {
  FailurePrinter(Cli& cli, const msg::GetFailureReply& reply) : catalog{cli} {
    for (const msg::KeySpec& key : reply.keys()) {
      if (auto type = poseidon::triton::from_wire(key.type(), catalog.types)) {
        key_types.emplace(key.name(), *std::move(type));
      }
    }
  }

  void print(const msg::RecordedTick& tick) {
    before_failure_ms = tick.before_failure_ms();
    if (tick.has_root()) {
      if (!first) {
        say("the mission was edited");
      }
      depth_first.clear();
      index(tick.root());
      Types before = std::exchange(types, {});
      add_types(tick.root(), "", types);
      types.merge(before);
    }
    for (const msg::RecordedChange& change : tick.changes()) {
      if (change.has_value()) {
        learn(change.value());
      } else if (change.has_fault()) {
        const std::string& node = change.fault().node();
        say(std::format("fault{}: {}", node.empty() ? "" : " at node " + named(node, types),
                        change.fault().description()));
      } else if (const msg::NodeStatusChanged& node = change.node();
                 !first || reached(node.node(), tick)) {
        say(std::format("node {} {}", named(node.node(), types), word(node.status())));
        if (node.status() != msg::NODE_STATUS_IDLE) {
          print_ports(node.node());
        }
      }
    }
    first = false;
  }

 private:
  void learn(msg::KeyValue value) {
    if (value.has_age_ms()) {
      value.set_age_ms(value.age_ms() + before_failure_ms);
    }
    aged_until_the_failure.insert_or_assign(value.key(), value);
  }

  void index(const msg::NodeDefinition& node) {
    depth_first.push_back(&node);
    for (const msg::NodeDefinition& child : node.children()) {
      index(child);
    }
  }

  [[nodiscard]] auto find(const std::string& path) const {
    return std::ranges::find(depth_first, path, &msg::NodeDefinition::path);
  }

  [[nodiscard]] bool reached(const std::string& path, const msg::RecordedTick& tick) const {
    const std::string& visited = tick.visited();
    const auto place = static_cast<std::size_t>(find(path) - depth_first.begin());
    return place / 8 < visited.size() &&
           ((static_cast<unsigned char>(visited[place / 8]) >> (place % 8)) & 1U) != 0;
  }

  void say(const std::string& what) const {
    std::cout << std::format("{:6.1f} s  {}\n", static_cast<double>(before_failure_ms) / 1000,
                             what);
  }

  void print_ports(const std::string& path) const {
    const auto found = find(path);
    const msg::NodeManifest* made =
        found == depth_first.end() ? nullptr : catalog.node((*found)->type());
    if (made == nullptr || made->kind() == msg::NODE_KIND_COMPOSITE) {
      return;
    }
    const auto writes = [made](const msg::PortBinding& port) {
      const auto spec = std::ranges::find(made->ports(), port.port(), &msg::PortSpec::name);
      return spec != made->ports().end() && spec->direction() == msg::PORT_DIRECTION_OUTPUT;
    };
    std::set<std::string> written;
    for (const msg::PortBinding& port : (*found)->ports()) {
      if (port.has_key() && writes(port)) {
        written.insert(port.key());
      }
    }
    for (const msg::PortBinding& port : (*found)->ports()) {
      std::string held;
      if (port.has_literal()) {
        held = catalog.type(made->type(), port.port())
                   .and_then([&port](const Type& type) { return value(port, type); })
                   .transform(poseidon::to_text)
                   .value_or("?");
      } else if (written.contains(port.key()) && !writes(port)) {
        held = std::format("?  (${}, which the node writes too)", port.key());
      } else {
        held = of_key(port.key());
      }
      std::cout << std::format("{:12}{}={}\n", "", port.port(), held);
    }
  }

  [[nodiscard]] std::string of_key(const std::string& key) const {
    const auto told = aged_until_the_failure.find(key);
    const auto type = key_types.find(key);
    std::string held = "?";
    std::string old;
    if (told != aged_until_the_failure.end() && type != key_types.end()) {
      msg::KeyValue now = told->second;
      if (now.has_value()) {
        held = value_of(now, type->second).transform(poseidon::to_text).value_or("?");
      }
      if (now.has_age_ms() && now.age_ms() > before_failure_ms) {
        now.set_age_ms(now.age_ms() - before_failure_ms);
        old = ", " + age(now);
      }
    }
    return std::format("{}  (${}{})", held, key, old);
  }

  Catalog catalog;
  std::map<std::string, Type> key_types;
  std::vector<const msg::NodeDefinition*> depth_first;
  std::map<std::string, msg::KeyValue> aged_until_the_failure;
  Types types;
  std::uint64_t before_failure_ms = 0;
  bool first = true;
};

int failure(Cli& cli, Args args) {
  constexpr std::string_view kTicks = "--ticks=";
  msg::GetFailureRequest request;
  if (!args.empty()) {
    const std::uint32_t ticks =
        args.size() == 1 && args[0].starts_with(kTicks)
            ? number<std::uint32_t>(args[0].substr(kTicks.size())).value_or(0)
            : 0;
    if (ticks == 0) {
      throw std::runtime_error("failure takes one --ticks=<number>, from 1");
    }
    request.set_last_ticks(ticks);
  }
  const auto reply =
      cli.call<msg::GetFailureReply, msg::GetFailureRequest>("execution/failure", request);
  FailurePrinter printer{cli, reply};
  std::cout << std::format(
      "{} revision {} failed at {}. Seconds before the failure:\n", reply.mission(),
      reply.revision(),
      to_text(Value{poseidon::Time{std::chrono::nanoseconds{reply.failed_at_ns()}}}));
  for (const msg::RecordedTick& tick : reply.ticks()) {
    printer.print(tick);
  }
  return 0;
}

const msg::NodeDefinition* find(const msg::NodeDefinition& node, const std::string& wanted) {
  const msg::NodeDefinition* found = node.path() == wanted ? &node : nullptr;
  for (int child = 0; found == nullptr && child < node.children_size(); ++child) {
    found = find(node.children(child), wanted);
  }
  return found;
}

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
    std::cout << '\n';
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

std::string from_environment() {
  const char* name = std::getenv("POSEIDON_AS");
  return name != nullptr ? name : "";
}

std::string secret_from_environment() {
  const char* text = std::getenv("POSEIDON_SECRET");
  if (text == nullptr || *text == '\0') {
    return {};
  }
  const auto secret = poseidon::triton::key_from(text);
  if (!secret) {
    throw std::runtime_error(std::format("$POSEIDON_SECRET is not {}", poseidon::triton::kKeyRule));
  }
  return *secret;
}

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
int make_key() {
  std::string secret;
  std::random_device device;
  while (secret.size() < poseidon::triton::kKeyBytes) {
    secret += static_cast<char>(device());
  }
  std::cout << std::format("POSEIDON_SECRET={}\nkey: {}\n", poseidon::triton::key_text(secret),
                           poseidon::triton::key_text(poseidon::triton::public_key(secret)));
  return 0;
}
int pass(Cli& cli, Args args) { return control(cli, args[0]); }
int release(Cli& cli, Args /*args*/) { return control(cli, {}); }

struct Command {
  constexpr Command(std::string_view usage, int (*run)(Cli&, Args), std::string_view does)
      : usage{usage},
        name{usage.substr(0, usage.find(' '))},
        least{static_cast<std::size_t>(std::ranges::count(usage, '<'))},
        run{run},
        does{does} {}
  std::string_view usage;
  std::string_view name;
  std::size_t least;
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
    Command{"check <file>", check,
            "says whether a mission file compiles on the Core, and saves nothing"},
    Command{"save <file>", save, "saves a mission file as the newest revision of its tree"},
    Command{"get <tree>", get_file, "prints the mission file of a saved tree, as `save` takes it"},
    Command{"delete <name>", remove_tree,
            "deletes the name of a saved tree. Trees that use a revision of it still start"},
    Command{"clean [--erase]", clean,
            "lists the saved revisions that nothing needs, older ones of a name too.\n"
            "                          --erase then erases what it listed, for good"},
    Command{"start <tree> [input=value]... [--watch]", start,
            "starts a saved tree, by name, name@hash or ID, with values for its inputs, which\n"
            "                          `poseidon tree` lists. A value is as in a mission file:\n"
            "                          speed=2 dwell=90s 'target={x: 60, y: 40}'.\n"
            "                          input=~ is its default. --watch follows it to its end"},
    Command{"stop", stop, "stops the mission, or the fallback tree. The operator's stop"},
    Command{"state", state, "prints the state of the mission"},
    Command{"watch [--every=seconds] [key]...", watch,
            "follows the summary and the change events until killed. With keys, also what they\n"
            "                          hold, once a second or as often as --every says"},
    Command{"keys", keys, "lists the vehicle's telemetry and commands, each a key with its type"},
    Command{"track <key>... [--every=seconds]", track,
            "writes the flight as CSV to its end, or that of the next mission: a row a second, or\n"
            "                          every --every, with what the keys hold and the behavior"},
    Command{"read [key]...", read, "prints what these keys hold now, or all of them"},
    Command{
        "failure [--ticks=number]", failure,
        "prints the last minute of the last mission that failed: each node that changed\n"
        "                          and what its ports held then. --ticks: only the last so many"},
    Command{"tree <mission>", tree,
            "prints a saved mission: its revision, its inputs, and each node by its path"},
    Command{"fallback", fallback, "prints the fallback tree, which can fly when a mission fails"},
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
            "                          edits, saves, deletes or cleans"},
    Command{"pass <name>", pass, "passes control on to another operator"},
    Command{"release", release, "gives control up: any operator may take it"},
};

int run(const Command& command, std::string principal, const std::string& wanted, Args args) {
  if (!principal.empty() && !poseidon::triton::is_principal(principal)) {
    std::cerr << "poseidon: the name of --as or $POSEIDON_AS must be "
              << poseidon::triton::kPrincipalRule << '\n';
    if (command.run != stop) {
      return 1;
    }
    principal.clear();
  }
  std::string secret;
  try {
    secret = secret_from_environment();
  } catch (const std::exception& error) {
    std::cerr << "poseidon: " << error.what() << '\n';
    if (command.run != stop) {
      return 1;
    }
  }
  std::optional<Cli> cli;
  try {
    std::jthread patience = command.run == stop ? std::jthread{say_unconfirmed} : std::jthread{};
    cli.emplace(std::move(patience), Client{std::move(principal), std::move(secret)}).wanted =
        wanted;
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
    } else if (command.run == stop) {
      std::cerr << std::format(
          "poseidon: the stop is not confirmed. The robot may still be flying: `poseidon --core {} "
          "watch` shows it. If that gets no answer, stop it at its platform\n",
          wanted.empty() ? cli->name : wanted);
    }
    return 1;
  }
}

}  // namespace

int main(int argc, char** argv) {
  const poseidon::EscapedLines output{std::cout};
  const poseidon::EscapedLines errors{std::cerr};
  const std::span<char*> words = std::span{argv, static_cast<std::size_t>(argc)}.subspan(1);
  std::vector<std::string> args{words.begin(), words.end()};
  std::string wanted;
  std::string principal = from_environment();
  while (args.size() >= 2 && (args[0] == "--core" || args[0] == "--as")) {
    (args[0] == "--core" ? wanted : principal) = args[1];
    args.erase(args.begin(), args.begin() + 2);
  }
  if (args == std::vector<std::string>{"key"}) {
    return make_key();
  }
  const bool help = args == std::vector<std::string>{"--help"};
  const auto* command =
      args.empty() ? kCommands.end() : std::ranges::find(kCommands, args[0], &Command::name);
  const bool fits =
      command != kCommands.end() && args.size() > command->least &&
      std::ranges::all_of(
          args.begin() + 1 + static_cast<std::ptrdiff_t>(command->least), args.end(),
          [command](const std::string& option) {
            return command->usage.contains("[" + option + "]") ||
                   command->usage.contains("[" + option.substr(0, option.find('=')) + "=") ||
                   (command->usage.contains("...") && !option.starts_with("--"));
          });
  if (!fits) {
    std::ostream& out = help ? std::cout : std::cerr;
    out << "usage: poseidon [--core <name|id>] [--as <name>] <command>\n"
           "--as says who commands, or else $POSEIDON_AS does. $POSEIDON_SECRET proves it\n";
    for (const Command& known : kCommands) {
      out << std::format(
          "  {:<24}{}{}\n", known.usage, known.usage.size() > 22 ? "\n" : "",
          known.usage.size() > 22 ? std::format("{:26}{}", "", known.does) : known.does);
    }
    out << std::format("  {:<24}{}\n", "key",
                       "makes a secret for $POSEIDON_SECRET, and the `key` that checks it for the\n"
                       "                          Core's authority file. Asks no Core");
    return help ? 0 : 2;
  }
  return run(*command, principal, wanted, std::span{args}.subspan(1));
}
