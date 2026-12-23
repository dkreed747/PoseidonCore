#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "poseidon/core/engine/tree.hpp"
#include "poseidon/registry.hpp"

namespace poseidon {

// Where revisions are kept: a folder, a database. It knows no trees, only text under a revision.
// Every call throws std::runtime_error if it cannot be done.
class Store {
 public:
  // Who the name of a tree is from, as its newest revision says.
  enum class Namer : std::uint8_t {
    Client,
    File,     // a hand-written one: without it the bare name means nothing
    Nobody,   // the name was deleted, and the bare name means nothing
    Unsaved,  // no name at all: a mission with edits, kept while it flies. No tree of the library
  };
  struct Kept {
    Revision revision;
    std::string text;  // from `read`, empty: it is there, and cannot be read
    std::string over;  // the hash of the hand-written file a client saved it over, if any
    Namer namer = Namer::Client;
    bool shut = false;  // from `read`: it could not be opened or read through, but may be whole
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
  // Forgets each that is `gone`, also one that cannot be read. Once it returns, a power cut brings
  // none back.
  virtual void remove(const std::function<bool(const Revision&)>& gone) = 0;
  // All there is, the oldest first.
  [[nodiscard]] virtual std::vector<Kept> read() const = 0;
};

// A folder of mission files named `<name>.<n>.<hash>.yaml`, with one more part before the `.yaml`
// if it was saved over a file, the hash of that, or if its namer is no client: `file`, `nobody` or
// `unsaved`.
// The highest <n> is the newest, so the order needs no clock and outlives a copy of the folder. The
// first `put` makes the folder.
class FolderStore : public Store {
 public:
  explicit FolderStore(std::filesystem::path folder) : folder_{std::move(folder)} {}
  void put(const Kept& kept) override;
  void remove(const std::function<bool(const Revision&)>& gone) override;
  [[nodiscard]] std::vector<Kept> read() const override;

 private:
  struct File;
  [[nodiscard]] std::vector<File> files() const;  // the highest <n> last
  std::filesystem::path folder_;
};

// The most revisions a library keeps, over all names. Every start reads them all.
inline constexpr std::size_t kMaxKept = 256;

// Why a save or a delete that is well formed cannot be done now. The library is as it was.
struct NotNow : std::runtime_error {
  using std::runtime_error::runtime_error;
};

// Adds the type of each node at or below this one.
void collect(const NodeDef& node, std::set<std::string>& types);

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
  // that does not compile is listed without a hash, so a start by its name says why. A name whose
  // file is gone means nothing, unless a client saved over the file: its revisions stay and are
  // named by their hashes, and the name is back when the file is. A store
  // that cannot be read or written stops nothing: see report. Without a store the trees last as
  // long as this. The registry and the store must outlive it. For `recorded` see set_recorded.
  MissionLibrary(const Registry& registry, const Library& files, Store* store = nullptr,
                 std::string recorded = {});

  // Saves a mission file, or says every reason it cannot be. The tree is pinned: see pin. Then it
  // must compile, in at most 64 KiB, and is the newest of its name. Of more than kMaxKept the
  // oldest goes that nothing needs: not the newest of a name, one a tree is pinned to, the recorded
  // one, or one whose key is `held`. Throws NotNow if all are needed, or this start could not read
  // the store, and what the store throws, and then this library is as it was.
  std::expected<Revision, std::vector<std::string>> save(std::string_view file,
                                                         const std::set<std::string>& held = {});
  struct Deleted {
    std::vector<Revision> gone;
    std::map<std::string, Revision> pinned;  // what stays, by key: a tree that is pinned to it,
                                             // maybe one that only the store has
  };
  // Takes away a name and its revisions, but for those that a tree of another name is pinned to.
  // They stay, named by their hashes. So do those in `users`: by key, a tree with edits that use
  // it. Deletes nothing if there is no such name. Throws NotNow while `undeletable` has a
  // reason, or a tree is pinned to a revision of it that the store cannot give back, and what the
  // store throws: some revisions may be gone then.
  Deleted remove(const std::string& name, const std::multimap<std::string, Revision>& users = {});
  // Keeps a mission with edits before it flies, and returns the key of its revision. It is in the
  // store alone: no list has it and no name means it, until a client saves the same file. What it
  // is pinned to stays with it. Throws std::runtime_error if it cannot be kept.
  std::string keep_unsaved(TreeDef mission);
  // The restart record names this revision, by key, or none. Forgets every other unsaved one,
  // or tries again the next time.
  void set_recorded(const std::string& key);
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
  // Why a node at or below this one names nothing though it once did, or nothing.
  [[nodiscard]] std::string gone(const NodeDef& node) const;
  // Why this name cannot be deleted before the Core starts again, or nothing: a hand-written file
  // has or uses it, or this start could not read the store.
  [[nodiscard]] std::string undeletable(const std::string& name) const;
  // Whether the bare name means this revision.
  [[nodiscard]] bool newest(const Revision& revision) const;
  // Whether it is what the hand-written file of its name holds.
  [[nodiscard]] bool by_hand(const Revision& revision) const;
  // The newest tree of each name that means one.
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
  void drop(const Revision& revision);
  // By the key of each revision that a tree is pinned to: the trees that are.
  [[nodiscard]] std::multimap<std::string, Revision> pinned() const;
  // The same for what is in the store now and not here: a start left it out, or did not find it.
  // Throws NotNow if one is shut, as its pins are not known.
  [[nodiscard]] std::multimap<std::string, Revision> pinned_unseen() const;
  // The revisions that nothing needs, the oldest first. A new one of the name `replaced` comes.
  [[nodiscard]] std::vector<Revision> spare(const std::set<std::string>& needed,
                                            const std::string& replaced) const;
  void forget_spare();

  const Registry* registry_;
  Store* store_;
  std::string recorded_;           // the key that the restart record names
  std::set<std::string> unsaved_;  // the keys of the unsaved revisions in the store
  bool unread_ = false;  // the store may hold trees that are not here, and what they are pinned to
  Library trees_;
  std::map<std::string, std::string> files_;    // by key
  std::map<std::string, std::string> by_hand_;  // the hash of each hand-written file, by name
  std::map<std::string, std::string> used_;     // by what a hand-written file uses: its name
  std::map<std::string, std::string> holds_;    // the hash of the tree each of them holds, by name
  std::map<std::string, Store::Kept> stored_;   // the newest of each name in the store, by name
  std::map<std::string, std::uint64_t> ages_;   // by key: the higher, the newer
  std::uint64_t added_ = 0;
  // By name, newest first. An empty one is the hand-written file, if it does not compile.
  std::map<std::string, std::vector<std::string>, std::less<>> hashes_;
  std::set<std::string, std::less<>> nameless_;  // those of hashes_ whose bare name means nothing
  std::vector<std::string> report_;
};

}  // namespace poseidon
