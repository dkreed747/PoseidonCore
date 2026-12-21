#pragma once

#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "poseidon/core/engine/tree.hpp"
#include "poseidon/registry.hpp"

namespace poseidon {

// Why no tree can be saved under this name, or nothing. The name is part of a file's name and of a
// revision's key, and a node type's would hide that node.
std::string misnamed(const std::string& name, const Registry& registry);

// The saved trees of a Core, in memory. A revision's hash is of its mission file as `save` writes
// it: 64 bits, FNV-1a. So a file proves its own hash, on any Core and whatever its plugins. Only
// what compiled against this Core's catalog has a hash.
class MissionLibrary {
 public:
  // Saves each of `files`, the trees someone put in a folder by hand. One that does not compile is
  // listed without a hash, so a start by its name says why. The registry must outlive the library.
  MissionLibrary(const Registry& registry, const Library& files);

  // Saves a mission file, or says every reason it cannot be. The tree is pinned: see pin. Then it
  // must compile, and is the newest of its name.
  std::expected<Revision, std::vector<std::string>> save(std::string_view file);
  // Makes each node that names a subtree name one revision of it: the newest for a bare name, and
  // the one it fits for the first digits of a hash. Writes each literal as its port's type has it,
  // so `2` and `2.0` for a float are one tree. Returns why a name fits no revision, or several, or
  // one that is not saved.
  std::vector<std::string> pin(NodeDef& node) const;

  // Every tree in name order, the revisions of a name newest first.
  [[nodiscard]] std::vector<Revision> list() const;
  // Every tree by its revision's key, for `expand` once a mission is pinned.
  [[nodiscard]] const Library& trees() const { return trees_; }
  // The newest tree of each name.
  [[nodiscard]] std::map<std::string, const TreeDef*> newest() const;
  // The tree a node's type names, as `pin` reads it, or null.
  [[nodiscard]] const TreeDef* find(const std::string& type) const;
  // The mission file of a revision that `save` returned, byte for byte what its hash is of.
  [[nodiscard]] const std::string& file(const Revision& revision) const;
  // Why the constructor did not save a file, a line for each it did not.
  [[nodiscard]] const std::vector<std::string>& report() const { return report_; }

 private:
  struct Saved {
    TreeDef def;
    std::string file;
    Revision revision;
  };
  [[nodiscard]] std::expected<Saved, std::vector<std::string>> canonical(TreeDef& def) const;
  [[nodiscard]] std::expected<std::string, std::string> resolve(const std::string& type) const;
  void take(const Library& files, const std::string& name, std::set<std::string>& seen);
  void add(const Saved& saved);

  const Registry* registry_;
  Library trees_;
  std::map<std::string, std::string> files_;  // by key
  // By name, newest first. A 0 is the file that does not compile.
  std::map<std::string, std::vector<std::uint64_t>, std::less<>> hashes_;
  std::vector<std::string> report_;
};

}  // namespace poseidon
