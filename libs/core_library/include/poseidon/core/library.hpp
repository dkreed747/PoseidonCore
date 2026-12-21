#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "poseidon/core/engine/tree.hpp"
#include "poseidon/registry.hpp"

namespace poseidon {

// One saved content of a tree. It never changes, so two Cores that hold the same hash hold the same
// tree, down to every subtree in it.
struct Revision {
  std::string name;
  std::uint64_t hash = 0;  // 0: the tree is not saved, because it does not compile
  // What a node names it by, and the Library: `LoiterFor@3fa9c2e1b0d4c7a8`, or the name alone if it
  // is not saved.
  [[nodiscard]] std::string key() const;
  bool operator==(const Revision&) const = default;
};

// Where revisions are kept: a folder, a database. It knows no trees, only text under a hash. Every
// call throws std::runtime_error if it cannot be done.
class Store {
 public:
  Store() = default;
  Store(const Store&) = delete;
  Store& operator=(const Store&) = delete;
  Store(Store&&) = delete;
  Store& operator=(Store&&) = delete;
  virtual ~Store() = default;
  // Keeps the text, and makes it the newest of its name, also if it was there already.
  virtual void put(const Revision& revision, std::string_view text) = 0;
  [[nodiscard]] virtual std::string get(std::uint64_t hash) const = 0;
  [[nodiscard]] virtual std::set<std::string> names() const = 0;
  // The hashes of a name, newest first.
  [[nodiscard]] virtual std::vector<std::uint64_t> history(const std::string& name) const = 0;
};

// A folder of mission files named `<name>.<n>.<hash>.yaml`. The highest <n> of a name is its newest
// revision, so the order needs no clock and outlives a copy of the folder.
class FolderStore : public Store {
 public:
  explicit FolderStore(std::filesystem::path folder);  // made if it is not there
  void put(const Revision& revision, std::string_view text) override;
  [[nodiscard]] std::string get(std::uint64_t hash) const override;
  [[nodiscard]] std::set<std::string> names() const override;
  [[nodiscard]] std::vector<std::uint64_t> history(const std::string& name) const override;

 private:
  struct File;
  [[nodiscard]] std::vector<File> files() const;  // newest first
  std::filesystem::path folder_;
};

// The saved trees of a Core. Only `save` adds one, so each has compiled against this Core's
// catalog, or against that of the Core that wrote the store: a start compiles it again.
class MissionLibrary {
 public:
  // Reads the store, then saves each of `files`, the trees someone put in a folder by hand, unless
  // the store has it. One that cannot be saved is listed without a hash if the store has nothing by
  // its name, so that a client can see what is wrong with it. Without a store the trees last as
  // long as this. The registry and the store must outlive it.
  MissionLibrary(const Registry& registry, const Library& files, Store* store);

  // Saves a mission file, or says every reason it cannot be. The tree is pinned: each node that
  // names a subtree names its newest revision from here on. Each literal is written as its port's
  // type has it, so `2` and `2.0` for a float are one revision. Then it must compile, and is the
  // newest of its name. Throws what the store throws, and then nothing has changed.
  std::expected<Revision, std::vector<std::string>> save(std::string_view file);
  // Every saved tree in name order, the revisions of a name newest first.
  [[nodiscard]] std::vector<Revision> list() const;
  // The trees for `expand`: the newest by its name, and every revision by its key.
  [[nodiscard]] const Library& trees() const { return trees_; }
  // The mission file of a saved tree, its subtrees pinned.
  [[nodiscard]] std::string file(const Revision& revision) const;
  // What the constructor left out or could not do, a line for each.
  [[nodiscard]] const std::vector<std::string>& troubles() const { return troubles_; }

 private:
  [[nodiscard]] std::expected<TreeDef, std::vector<std::string>> canonical(TreeDef def) const;
  void settle(NodeDef& node, std::vector<std::string>& errors) const;
  void read_store();
  void take(const Library& files, const std::string& name, std::set<std::string>& seen);
  void add(const Revision& revision, const TreeDef& def);

  const Registry* registry_;
  Store* store_;
  Library trees_;
  std::map<std::string, std::vector<std::uint64_t>> history_;  // by name, newest first
  std::vector<std::string> troubles_;
};

// The hash of a tree as `save` leaves it: 64 bits, FNV-1a, of everything its file says but the
// comments. It needs no catalog, so every Core computes the same.
std::uint64_t tree_hash(const TreeDef& def);

}  // namespace poseidon
