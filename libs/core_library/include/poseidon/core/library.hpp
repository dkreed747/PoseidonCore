#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "poseidon/core/engine/tree.hpp"
#include "poseidon/core/saved_files.hpp"
#include "poseidon/registry.hpp"

namespace poseidon {

// Where revisions are kept: a folder, a database. It knows no trees, only text under a revision.
// Every call throws std::runtime_error if it cannot be done.
class Store {
 public:
  // Who the name of a tree is from, as its newest revision says.
  enum class Namer : std::uint8_t {
    Client,
    File,    // a hand-written one: without it the bare name means nothing
    Nobody,  // the name was deleted, and the bare name means nothing
  };
  struct Kept {
    Revision revision;
    std::string text;  // from `read`, empty: it is there, and cannot be read
    std::string over;  // the hash of the hand-written file a client saved it over, if any
    Namer namer = Namer::Client;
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
  // All there is, the oldest first.
  [[nodiscard]] virtual std::vector<Kept> read() const = 0;
};

// A folder of mission files named `<name>.<n>.<hash>.yaml`, with one more part before the `.yaml`
// if it was saved over a file, the hash of that, or if its namer is no client: `file` or `nobody`.
// The highest <n> is the newest, so the order needs no clock and outlives a copy of the folder. The
// first `put` makes the folder.
class FolderStore : public Store {
 public:
  static constexpr std::uint64_t kBytesKeptFree = 64UL << 20U;
  static constexpr std::uint64_t kFilesKeptFree = 1000;

  explicit FolderStore(std::filesystem::path folder, std::uint64_t bytes_kept_free = kBytesKeptFree)
      : folder_{std::move(folder)}, bytes_kept_free_{bytes_kept_free} {}
  void put(const Kept& kept) override;
  [[nodiscard]] std::vector<Kept> read() const override;

 private:
  struct File;
  [[nodiscard]] std::vector<File> files() const;  // the highest <n> last
  void refuse_if_full(std::size_t bytes) const;
  std::filesystem::path folder_;
  std::uint64_t bytes_kept_free_;
};

std::vector<std::string> mistakes(const TreeDef& def, const Library& trees,
                                  const Registry& registry);
std::string misnamed(const std::string& name, const Registry& registry);

class MissionLibrary {
 public:
  MissionLibrary(const Registry& registry, const Library& hand_written, SavedFiles* saved = nullptr,
                 const std::map<std::string, std::string>& refused_files = {});

  std::expected<Revision, std::vector<std::string>> save(std::string_view file);
  bool remove(const std::string& name);
  [[nodiscard]] std::string undeletable(const std::string& name) const;

  [[nodiscard]] bool keeps() const { return saved_ != nullptr; }
  [[nodiscard]] std::vector<Revision> list() const;
  [[nodiscard]] bool lists(const Revision& revision) const;
  [[nodiscard]] bool newest(const Revision& revision) const;
  [[nodiscard]] bool by_hand(const Revision& revision) const;
  [[nodiscard]] bool subtree(const Revision& revision) const;
  [[nodiscard]] std::optional<std::map<std::string, std::vector<Port>>> interfaces(
      std::chrono::steady_clock::time_point until) const;

  [[nodiscard]] const TreeDef* find(const std::string& type) const;
  [[nodiscard]] std::expected<const TreeDef*, std::string> load(const Revision& revision) const;
  [[nodiscard]] const Library& trees() const { return trees_; }
  std::vector<std::string> pin(NodeDef& node) const;
  [[nodiscard]] std::string gone(const NodeDef& node) const;
  [[nodiscard]] std::expected<std::string, std::string> file(const std::string& hash) const;

  [[nodiscard]] const std::vector<std::string>& report() const { return report_; }

 private:
  struct Name {
    NameRecord record;
    std::string gone;
    std::string damaged;
  };
  struct Saved {
    TreeDef def;
    std::string file;
    Revision revision;
  };
  struct HandWritten {
    std::string hash;
    std::string holds;
  };

  void read_names();
  void take(const Library& files, const std::string& name, std::set<std::string>& seen);
  [[nodiscard]] std::expected<Saved, std::vector<std::string>> canonical(TreeDef& def,
                                                                         std::size_t most) const;
  [[nodiscard]] std::expected<Revision, std::string> resolve(const std::string& type) const;
  std::vector<std::string> pin(NodeDef& node, std::size_t& room) const;
  void write(const Saved& tree, const NameRecord& record);
  void refuse_if_changed(const std::string& name) const;
  void add(const Saved& tree, NameRecord record);
  [[nodiscard]] NameRecord with_newest(const Saved& tree, NameRecord::From from,
                                       const std::string& over) const;

  const Registry* registry_;
  SavedFiles* saved_;
  std::string unread_;
  std::map<std::string, NameRecord> on_disk_;
  std::map<std::string, Name, std::less<>> names_;
  std::map<std::string, HandWritten> hand_written_;
  std::map<std::string, std::string> used_by_;
  std::map<std::string, std::string> maybe_used_by_;
  std::map<std::string, std::string> unsaved_;
  mutable Library trees_;
  std::vector<std::string> report_;
};

}  // namespace poseidon
