#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "poseidon/core/engine/tree.hpp"
#include "poseidon/registry.hpp"

namespace poseidon {

// Where revisions are kept: a folder, a database. It knows no trees, only text under a revision.
// Both calls throw std::runtime_error if they cannot be done.
class Store {
 public:
  struct Kept {
    Revision revision;
    std::string text;  // from `read`, empty: it is there, and cannot be read
    std::string over;  // the hash of the hand-written file it was saved over, if any
  };
  Store() = default;
  Store(const Store&) = delete;
  Store& operator=(const Store&) = delete;
  Store(Store&&) = delete;
  Store& operator=(Store&&) = delete;
  virtual ~Store() = default;
  // Keeps the text, and makes it the newest of its name, also if it was there already. Once it
  // returns, the text outlives a power cut.
  virtual void put(const Kept& kept) = 0;
  // All there is. Of one name, an older revision comes before a newer.
  [[nodiscard]] virtual std::vector<Kept> read() const = 0;
};

// A folder of mission files named `<name>.<n>.<hash>.yaml`, or `<name>.<n>.<hash>.<over>.yaml`. The
// highest <n> of a name is its newest revision, so the order needs no clock and outlives a copy of
// the folder. The first `put` makes the folder.
class FolderStore : public Store {
 public:
  explicit FolderStore(std::filesystem::path folder) : folder_{std::move(folder)} {}
  void put(const Kept& kept) override;
  [[nodiscard]] std::vector<Kept> read() const override;

 private:
  struct File;
  [[nodiscard]] std::vector<File> files() const;  // the highest <n> last
  std::filesystem::path folder_;
};

// Whether this can name a tree, a robot or a kind of robot: 1 to 64 letters, digits, '_' and '-'.
bool is_name(const std::string& text);

// Why no tree can be saved under this name, or nothing. The name is part of a file's name and of a
// revision's key, and a node type's would hide that node.
std::string misnamed(const std::string& name, const Registry& registry);

// The saved trees of a Core. A revision's hash is of its mission file as `save` writes it: SHA-256.
// So a file proves its own hash, on any Core and whatever its plugins. Only what compiled
// has a hash, but the store may have it from a Core with other plugins: a start compiles it again.
class MissionLibrary {
 public:
  // Reads the store, then saves each of `files`, the trees someone put in a folder by hand. While
  // a file is there, its name means that file, so an older one put back is the newest again. Only
  // what `save` put over that very file stays the newest, until someone changes the file. One
  // that does not compile is listed without a hash, so a start by its name says why. A store
  // that cannot be read or written stops nothing: see report. Without a store the trees last as
  // long as this. The registry and the store must outlive it.
  MissionLibrary(const Registry& registry, const Library& files, Store* store = nullptr);

  // Saves a mission file, or says every reason it cannot be. The tree is pinned: see pin. Then it
  // must compile, in at most 64 KiB, and is the newest of its name. Throws what the store throws,
  // and then this library is as it was.
  std::expected<Revision, std::vector<std::string>> save(std::string_view file);
  // Whether there is a store, so that what is saved outlives the Core.
  [[nodiscard]] bool keeps() const { return store_ != nullptr; }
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
  // What the constructor left out, could not do, or did in place of what was the newest.
  [[nodiscard]] const std::vector<std::string>& report() const { return report_; }

 private:
  // `room` is how many bytes of literals it may still write. At 0 it leaves the rest as they are.
  std::vector<std::string> pin(NodeDef& node, std::size_t& room) const;
  struct Saved {
    TreeDef def;
    std::string file;
    Revision revision;
  };
  [[nodiscard]] std::expected<Saved, std::vector<std::string>> canonical(TreeDef& def,
                                                                         std::size_t most) const;
  [[nodiscard]] std::expected<std::string, std::string> resolve(const std::string& type) const;
  void read_store();
  void take(const Library& files, const std::string& name, std::set<std::string>& seen);
  void add(const Saved& saved);

  const Registry* registry_;
  Store* store_;
  Library trees_;
  std::map<std::string, std::string> files_;    // by key
  std::map<std::string, std::string> by_hand_;  // the hash of each hand-written file, by name
  std::map<std::string, std::string> over_;     // the hash of the file the newest was saved over
  // By name, newest first. An empty one is the hand-written file, if it does not compile.
  std::map<std::string, std::vector<std::string>, std::less<>> hashes_;
  std::vector<std::string> report_;
};

}  // namespace poseidon
