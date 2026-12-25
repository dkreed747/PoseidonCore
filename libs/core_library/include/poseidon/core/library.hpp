#pragma once

#include <chrono>
#include <cstddef>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "poseidon/core/engine/tree.hpp"
#include "poseidon/core/saved_state.hpp"
#include "poseidon/registry.hpp"

namespace poseidon {

std::vector<std::string> mistakes(const TreeDef& def, const Library& trees,
                                  const Registry& registry);
std::string misnamed(const std::string& name, const Registry& registry);

class MissionLibrary {
 public:
  MissionLibrary(const Registry& registry, const Library& hand_written, SavedState* saved = nullptr,
                 const std::map<std::string, std::string>& refused_files = {});

  struct Saved {
    TreeDef def;
    std::string file;
    Revision revision;
  };
  [[nodiscard]] std::expected<Saved, std::vector<std::string>> canonical(TreeDef& def,
                                                                         std::size_t most) const;
  [[nodiscard]] std::expected<Saved, std::vector<std::string>> check(std::string_view file) const;
  std::expected<Revision, std::vector<std::string>> save(
      std::string_view file, const std::function<void(const Revision&)>& then = {});
  bool remove(const std::string& name, const std::function<void()>& then = {});
  [[nodiscard]] std::string undeletable(const std::string& name) const;

  using Unneeded = std::vector<SavedFiles::Unneeded>;
  [[nodiscard]] Unneeded unneeded(const std::set<std::string>& needed_digits) const;
  Unneeded erase(const std::vector<std::string>& hashes,
                 const std::set<std::string>& needed_digits);

  [[nodiscard]] bool keeps() const { return saved_ != nullptr; }
  void begin_request();
  void drop_edits_of(const std::string& saved_hash);
  [[nodiscard]] SavedState::Changing changing() const;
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
  [[nodiscard]] std::set<std::string> with_own(std::set<std::string> needed_digits) const;
  struct Name {
    NameRecord record;
    std::string gone;
    std::string damaged;
  };
  struct HandWritten {
    std::string hash;
    std::string holds;
  };

  void read_names();
  void take(const Library& files, const std::string& name, std::set<std::string>& seen);
  [[nodiscard]] std::expected<Revision, std::string> resolve(const std::string& type) const;
  std::vector<std::string> pin(NodeDef& node, std::size_t& room) const;
  void write(const Saved& tree, const NameRecord& record, const std::function<void()>& then = {});
  void add(const Saved& tree, NameRecord record);
  [[nodiscard]] NameRecord with_newest(const Saved& tree, NameRecord::From from,
                                       const std::string& over) const;

  const Registry* registry_;
  SavedState* saved_;
  std::map<std::string, Name, std::less<>> names_;
  std::map<std::string, HandWritten> hand_written_;
  std::map<std::string, std::string> used_by_;
  std::set<std::string> pins_by_hand_;
  std::map<std::string, std::string> maybe_used_by_;
  std::map<std::string, std::string> unsaved_;
  mutable Library trees_;
  std::vector<std::string> report_;
};

}  // namespace poseidon
