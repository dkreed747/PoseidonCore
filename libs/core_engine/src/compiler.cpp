#include <algorithm>
#include <cstdint>
#include <format>
#include <set>
#include <utility>

#include "poseidon/core/engine/blackboard.hpp"
#include "poseidon/core/engine/tree.hpp"

namespace poseidon {
namespace {

class Compiler {
 public:
  Compiler(const TreeDef& def, const Registry& registry,
           const std::set<std::string, std::less<>>& given)
      : registry_{&registry}, board_{registry} {
    tree_.keys = def.keys;
    if (!board_.open(def.keys)) {
      errors_.emplace_back("a private key has the name of a world key");
    }
    add(def.root, 1);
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
  std::size_t add(const NodeDef& def, std::size_t depth) {
    const std::size_t index = tree_.nodes.size();
    const std::string where = std::format("node {} ({}): ", def.id != 0 ? def.id : index, def.type);
    Tree::Node node{
        .manifest = registry_->find_node(def.type), .ports = {}, .children = {}, .id = def.id};
    tree_.nodes.emplace_back();
    if (!fits(def, depth, where)) {
      return index;
    }
    if (node.manifest == nullptr) {
      errors_.push_back(where + (tree_name(def.type) == def.type
                                     ? "unknown node type"
                                     : "no such revision is saved here. A headless run and the "
                                       "fallback tree have none"));
    } else {
      const std::size_t count = def.children.size();
      const Kind kind = node.manifest->kind;
      if (kind == Kind::Composite ? count == 0 : count != (kind == Kind::Decorator ? 1U : 0U)) {
        errors_.push_back(where + "wrong number of children: " + std::to_string(count));
      }
      for (const auto& [name, binding] : def.ports) {
        if (!std::ranges::contains(node.manifest->ports, name, &Port::name)) {
          errors_.push_back(std::format("{}no port '{}'", where, name));
        }
      }
      for (const Port& port : node.manifest->ports) {
        const auto bound = def.ports.find(port.name);
        node.ports.push_back(bind(port, bound == def.ports.end() ? port.fallback : bound->second,
                                  where + "port '" + port.name + "' "));
      }
    }
    for (const NodeDef& child : def.children) {
      node.children.push_back(add(child, depth + 1));
    }
    tree_.nodes.at(index) = std::move(node);
    return index;
  }

  // Checks the node's id, and that the tree has room for it. False: it has not.
  bool fits(const NodeDef& def, std::size_t depth, const std::string& where) {
    if (def.id != 0 && !ids_.insert(def.id).second) {
      errors_.push_back(where + "its id is used twice");
    }
    const bool room = depth <= kMaxDepth && tree_.nodes.size() <= kMaxNodes;
    if (!room && !std::exchange(oversize_, true)) {
      errors_.push_back(
          std::format("the tree has more than {} nodes or {} levels", kMaxNodes, kMaxDepth));
    }
    return room;
  }

  Tree::Bound bind(const Port& port, const Binding& binding, const std::string& where) {
    const bool input = port.direction == Port::Direction::In;
    if (const auto* literal = std::get_if<Value>(&binding)) {
      auto typed = coerce(*literal, port.type);
      if (const std::string_view wanted = typed && input ? unmet(port, *typed) : "";
          !wanted.empty()) {
        errors_.push_back(where + "must be " + std::string{wanted});
        return Unbound{};
      }
      if (typed && input) {
        return Stored{*std::move(typed)};
      }
      errors_.push_back(where +
                        (input ? typed.error_or("") : "is an output and cannot take a literal"));
    } else if (const auto* ref = std::get_if<Ref>(&binding)) {
      const std::optional<std::size_t> key = board_.find(ref->key);
      if (!key) {
        errors_.push_back(where + "needs key '" + ref->key + "', which nothing declares");
      } else if (const Slot& slot = board_.slot(*key); !binds(port, slot.key.type)) {
        errors_.push_back(where + "is a " + std::string{type_name(port.type)} + " but key '" +
                          ref->key + "' is a " + std::string{type_name(slot.key.type)});
      } else if (!input && slot.role == Slot::Role::Telemetry) {
        errors_.push_back(where + "cannot write telemetry key '" + ref->key + "'");
      } else {
        (input ? read_ : written_).insert(*key);
        return *key;
      }
    } else if (!may_be_unbound(port)) {
      errors_.push_back(where + "is required");
    }
    return Unbound{};
  }

  const Registry* registry_;
  Blackboard board_;  // gives each key the slot index the engine's blackboard will give it
  Tree tree_;
  std::vector<std::string> errors_;
  std::set<std::size_t> read_;
  std::set<std::size_t> written_;
  std::set<std::uint32_t> ids_;
  bool oversize_ = false;
};

}  // namespace

std::expected<Tree, std::vector<std::string>> compile(
    const TreeDef& def, const Registry& registry, const std::set<std::string, std::less<>>& given) {
  return Compiler{def, registry, given}.result();
}

}  // namespace poseidon
