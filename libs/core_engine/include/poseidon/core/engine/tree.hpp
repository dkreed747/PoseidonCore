#pragma once

#include <cstddef>
#include <expected>
#include <map>
#include <string>
#include <variant>
#include <vector>

#include "poseidon/registry.hpp"
#include "poseidon/value.hpp"

namespace poseidon {

// A tree as a client writes it. A port the tree does not bind takes its manifest default.
struct NodeDef {
  std::string type;
  std::map<std::string, Binding, std::less<>> ports;
  std::vector<NodeDef> children;
};
struct TreeDef {
  std::string name;
  std::map<std::string, Type, std::less<>> keys;  // the mission's private blackboard keys
  NodeDef root;
};

// A validated tree, flat and immutable. A node's id is its index, in depth-first order from the
// root at 0. Manifests point into the registry, which must outlive the tree.
struct Tree {
  // What a port resolved to: nothing, a literal, or a blackboard slot index.
  using Bound = std::variant<Unbound, Value, std::size_t>;
  struct Node {
    const NodeManifest* manifest = nullptr;
    std::vector<Bound> ports;  // parallel to manifest->ports
    std::vector<std::size_t> children;
  };
  std::string name;
  std::map<std::string, Type, std::less<>> keys;
  std::vector<Node> nodes;
};

// The tree, or every reason it cannot run: an unknown node type or port, a wrong child count, a
// type mismatch, a required input left unbound, a key nobody declares, provides or writes.
std::expected<Tree, std::vector<std::string>> compile(const TreeDef& def, const Registry& registry);

// Registers Sequence, Fallback and Parallel.
void add_composites(Registry& registry);

}  // namespace poseidon
