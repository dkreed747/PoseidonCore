#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "poseidon/registry.hpp"
#include "poseidon/value.hpp"

namespace poseidon {

struct NodeDef {
  std::string type;
  std::map<std::string, Binding, std::less<>> ports;
  std::vector<NodeDef> children;
  std::uint32_t id = 0;
  bool subtree = false;
  bool operator==(const NodeDef&) const = default;
};
struct Refused {
  std::string why;
  std::string text;
  bool operator==(const Refused&) const = default;
};
struct TreeDef {
  std::string name;
  std::map<std::string, Type, std::less<>> keys;
  NodeDef root;
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::string role = {};
  bool wants_fallback = true;
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::vector<Port> interface = {};
  std::optional<Refused> refused = std::nullopt;
  bool operator==(const TreeDef&) const = default;
};

bool is_name(const std::string& text);

inline constexpr std::uint32_t kMaxId = 1'000'000'000;
std::uint32_t number(NodeDef& root);

inline constexpr std::size_t kMaxNodes = 10'000;
inline constexpr std::size_t kMaxDepth = 100;
inline constexpr std::size_t kMaxType = 200;
inline constexpr std::size_t kMaxSize = 4U << 20U;

struct Revision {
  std::string name;
  std::string hash;
  [[nodiscard]] std::string key() const;
  bool operator==(const Revision&) const = default;
};
std::string hex(std::string_view bytes);
std::string from_hex(const std::string& digits);
std::string_view tree_name(std::string_view key);
std::optional<Revision> revision_of(const std::string& key);

using Library = std::map<std::string, TreeDef, std::less<>>;

std::expected<Binding, std::string> fit_binding(const Port& port, const Binding& binding,
                                                const Type* key);

std::string unknown_ports(std::string_view kind,
                          const std::map<std::string, Binding, std::less<>>& given,
                          const std::vector<Port>& ports);
std::size_t size_of(const Binding& binding);
std::size_t size_of(const std::map<std::string, Binding, std::less<>>& ports);

using Arguments = std::map<std::string, Value, std::less<>>;
using Outputs = std::map<std::string, Value, std::less<>>;

std::expected<TreeDef, std::vector<std::string>> expand(const TreeDef& mission,
                                                        const Library& library,
                                                        const Registry& registry,
                                                        const Arguments& arguments = {});
std::expected<TreeDef, std::vector<std::string>> outline(const TreeDef& mission,
                                                         const Library& library,
                                                         const Registry& registry);

std::map<std::string, Type, std::less<>> world_keys(const Registry& registry);

std::vector<std::string> unprovided(const Registry& registry);

struct PeerKey {
  std::string role;
  std::string key;
  [[nodiscard]] std::string name() const { return std::string{kPeer} + role + "." + key; }
  auto operator<=>(const PeerKey&) const = default;
};
std::optional<PeerKey> peer_key(std::string_view name);
Key key_of_peer(const PeerKey& peer, Key own);

struct Edits {
  std::string saved_hash;
  std::string file;
};

struct Tree {
  using Bound = std::variant<Unbound, Stored, std::size_t, PeerKey>;
  struct Node {
    const NodeManifest* manifest = nullptr;
    std::vector<Bound> ports;
    std::vector<std::size_t> children;
    std::string path;
    std::string type;
  };
  std::string name;
  std::string role;
  bool wants_fallback = true;
  using Keys = std::map<std::string, Type, std::less<>>;
  std::shared_ptr<const Keys> keys = std::make_shared<const Keys>();
  struct Output {
    std::string name;
    Type type;
    std::size_t slot = 0;
  };
  std::vector<Output> outputs;
  std::vector<Node> nodes;
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::string hash = {};
  // NOLINTNEXTLINE(readability-redundant-member-init)
  Arguments arguments = {};
  std::shared_ptr<const Edits> edits = nullptr;
};

std::set<PeerKey> peers_of(const Tree& tree);

std::expected<Tree, std::vector<std::string>> compile(
    TreeDef def, const Registry& registry, const std::set<std::string, std::less<>>& given = {});

void add_composites(Registry& registry);

}  // namespace poseidon
