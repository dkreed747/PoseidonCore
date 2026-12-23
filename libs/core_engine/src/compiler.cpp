#include <algorithm>
#include <cstdint>
#include <format>
#include <memory>
#include <set>
#include <string>
#include <utility>

#include "poseidon/core/engine/blackboard.hpp"
#include "poseidon/core/engine/tree.hpp"

namespace poseidon {
namespace {

// A node that uses a subtree, once expanded: it runs the subtree's root and ends as that does.
struct Use : Decorator {
  Status tick(TickContext& ctx) override { return ctx.tick_child(0); }
};
const NodeManifest& use() {
  static const NodeManifest manifest{
      .name = "Subtree", .kind = Kind::Decorator, .description = "", .ports = {}, .make = [] {
        return std::make_unique<Use>();
      }};
  return manifest;
}

class Compiler {
 public:
  Compiler(const TreeDef& def, const Registry& registry,
           const std::set<std::string, std::less<>>& given)
      : registry_{&registry}, board_{registry} {
    tree_.name = def.name;
    tree_.role = def.role;
    tree_.keys = def.keys;
    if (!board_.open(def.keys)) {
      errors_.emplace_back("a private key has the name of a world key");
    }
    add(def.root, "", 1);
    for (const std::size_t key : read_) {
      if (board_.slot(key).role == Slot::Role::Private && !written_.contains(key) &&
          !given.contains(board_.slot(key).key.name)) {
        errors_.push_back("key '" + board_.slot(key).key.name + "' is read but never written");
      }
    }
  }

  std::expected<Tree, std::vector<std::string>> result() {
    if (errors_.empty()) {
      return std::move(tree_);
    }
    return std::unexpected{std::move(errors_)};
  }

 private:
  // `inside` is the path of the use the node is in, and a `/`. Empty in the mission itself.
  std::size_t add(const NodeDef& def, const std::string& inside, std::size_t depth) {
    const std::size_t index = tree_.nodes.size();
    Tree::Node node{.manifest = def.subtree ? &use() : registry_->find_node(def.type),
                    .ports = {},
                    .children = {},
                    .path = inside + std::to_string(def.id),
                    .type = def.type};
    const std::string where = std::format("node {} ({}): ", node.path, def.type);
    tree_.nodes.emplace_back();
    if (!fits(node.path, depth, where)) {
      return index;
    }
    if (node.manifest == nullptr) {
      errors_.push_back(where + (tree_name(def.type) == def.type
                                     ? "unknown node type" + longer_names(def.type)
                                     : "no such revision is saved here. A headless run and the "
                                       "fallback tree have none"));
    } else {
      const std::size_t count = def.children.size();
      const Kind kind = node.manifest->kind;
      if (kind == Kind::Composite ? count == 0 : count != (kind == Kind::Decorator ? 1U : 0U)) {
        errors_.push_back(where + "wrong number of children: " + std::to_string(count));
      }
      node.ports = ports(def, node.manifest->ports, where);
      reachable(def, where);
    }
    for (const NodeDef& child : def.children) {
      node.children.push_back(add(child, def.subtree ? node.path + "/" : inside, depth + 1));
    }
    tree_.nodes.at(index) = std::move(node);
    return index;
  }

  // What each of these ports of the node resolves to.
  std::vector<Tree::Bound> ports(const NodeDef& def, const std::vector<Port>& all,
                                 const std::string& where) {
    for (const auto& [name, binding] : def.ports) {
      // expand has held a use's ports to the interface and put them in their places
      if (!def.subtree && !std::ranges::contains(all, name, &Port::name)) {
        errors_.push_back(std::format("{}no port '{}'", where, name));
      }
    }
    std::vector<Tree::Bound> made;
    for (const Port& port : all) {
      const auto bound = def.ports.find(port.name);
      made.push_back(bind(port, bound == def.ports.end() ? port.fallback : bound->second,
                          where + "port '" + port.name + "' "));
    }
    return made;
  }

  // Checks the node's path, and that the tree has room for it. False: it has not.
  bool fits(const std::string& path, std::size_t depth, const std::string& where) {
    if (!paths_.insert(path).second) {
      errors_.push_back(where + "its id is used twice");
    }
    const bool room = depth <= kMaxDepth && tree_.nodes.size() <= kMaxNodes;
    if (!room && !std::exchange(oversize_, true)) {
      errors_.push_back(
          std::format("the tree has more than {} nodes or {} levels", kMaxNodes, kMaxDepth));
    }
    return room;
  }

  // The node types that end in this one, a word or more, as when a type was split and renamed.
  [[nodiscard]] std::string longer_names(const std::string& type) const {
    const bool word = !type.empty() && type.front() >= 'A' && type.front() <= 'Z';
    std::string names;
    for (const NodeManifest& node : registry_->nodes()) {
      if (word && node.name.ends_with(type)) {
        names += (names.empty() ? ". There is " : ", ") + node.name;
      }
    }
    return names;
  }

  // A Parallel cannot wait for more successes than it has children. No port's check sees both.
  void reachable(const NodeDef& def, const std::string& where) {
    const auto bound = def.ports.find("successes");
    if (def.type != "Parallel" || bound == def.ports.end()) {
      return;
    }
    const auto* literal = std::get_if<Value>(&bound->second);
    const auto* needed = literal == nullptr ? nullptr : std::get_if<std::int64_t>(literal);
    if (needed != nullptr && std::cmp_greater(*needed, def.children.size())) {
      errors_.push_back(std::format("{}port 'successes' is {}, with {} children", where, *needed,
                                    def.children.size()));
    }
  }

  Tree::Bound bind(const Port& port, const Binding& binding, const std::string& where) {
    const auto* ref = std::get_if<Ref>(&binding);
    const std::optional<std::size_t> key = ref == nullptr ? std::nullopt : board_.find(ref->key);
    const Slot* slot = key ? &board_.slot(*key) : nullptr;
    if (const auto peer = ref == nullptr ? std::nullopt : peer_key(ref->key)) {
      return bind(port, *peer, where);
    }
    auto fitted = fit_binding(port, binding, slot == nullptr ? nullptr : &slot->key.type);
    if (!fitted) {
      errors_.push_back(where + fitted.error());
      return Unbound{};
    }
    if (auto* literal = std::get_if<Value>(&*fitted)) {
      return Stored{std::move(*literal)};
    }
    if (!key) {
      return Unbound{};
    }
    const bool input = port.direction == Port::Direction::In;
    if (!input && slot->role == Slot::Role::Telemetry) {
      errors_.push_back(where + "cannot write telemetry key '" + ref->key + "'");
      return Unbound{};
    }
    (input ? read_ : written_).insert(*key);
    return *key;
  }

  Tree::Bound bind(const Port& port, const PeerKey& peer, const std::string& where) {
    const std::optional<std::size_t> own = board_.find(peer.key);
    if (!own) {
      errors_.push_back(std::format(
          "{}needs key '{}' of another robot, which nothing declares here", where, peer.key));
    } else if (!board_.slot(*own).key.shared) {
      errors_.push_back(std::format(
          "{}needs key '{}' of another robot, which is not shared: its Io has to mark it", where,
          peer.key));
    } else if (port.direction == Port::Direction::Out) {
      errors_.push_back(std::format("{}cannot write '{}' of another robot", where, peer.key));
    } else if (const auto fitted = fit_binding(port, Ref{peer.name()}, &board_.slot(*own).key.type);
               !fitted) {
      errors_.push_back(where + fitted.error());
    } else {
      return peer;
    }
    return Unbound{};
  }

  const Registry* registry_;
  Blackboard board_;  // gives each key the slot index the engine's blackboard will give it
  Tree tree_;
  std::vector<std::string> errors_;
  std::set<std::size_t> read_;
  std::set<std::size_t> written_;
  std::set<std::string> paths_;
  bool oversize_ = false;
};

}  // namespace

std::expected<Tree, std::vector<std::string>> compile(
    TreeDef def, const Registry& registry, const std::set<std::string, std::less<>>& given) {
  number(def.root);
  return Compiler{def, registry, given}.result();
}

}  // namespace poseidon
