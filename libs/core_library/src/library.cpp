#include "poseidon/core/library.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <filesystem>
#include <format>
#include <iterator>
#include <limits>
#include <ranges>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <variant>

#include "poseidon/core/yaml.hpp"

namespace poseidon {
namespace {

constexpr std::size_t kMaxFile = 65536;
constexpr const char* kUnreadableFile = "";

constexpr std::string_view kNameLetters =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-";

void rename(NodeDef& node, const TreeDef& tree, const std::vector<Port>& ports) {
  for (auto& entry : node.ports) {
    if (auto* ref = std::get_if<Ref>(&entry.second);
        ref != nullptr &&
        (tree.keys.contains(ref->key) || std::ranges::contains(ports, ref->key, &Port::name))) {
      ref->key = tree.name + ":" + ref->key;
    } else if (ref != nullptr && ref->key.starts_with(tree.name + ":")) {
      ref->key = ":" + ref->key;
    }
  }
  for (NodeDef& child : node.children) {
    rename(child, tree, ports);
  }
}

bool names(const NodeDef& node, const std::string& tree) {
  return tree_name(node.type) == tree ||
         std::ranges::any_of(node.children,
                             [&tree](const NodeDef& child) { return names(child, tree); });
}

bool leads_to(const Library& files, const NodeDef& node, const std::string& name,
              std::set<std::string>& seen) {
  const auto used = files.find(node.type);
  return node.type == name ||
         (used != files.end() && seen.insert(node.type).second &&
          leads_to(files, used->second.root, name, seen)) ||
         std::ranges::any_of(node.children, [&](const NodeDef& child) {
           return leads_to(files, child, name, seen);
         });
}

void collect(const NodeDef& node, std::set<std::string>& types) {
  types.insert(node.type);
  for (const NodeDef& child : node.children) {
    collect(child, types);
  }
}

NameRecord with_hashes(NameRecord record) {
  std::erase_if(record.newest_first,
                [](const NameRecord::Entry& entry) { return entry.hash.empty(); });
  return record;
}

std::set<std::string> names_in(std::string text) {
  std::ranges::replace_if(text, [](char letter) { return !kNameLetters.contains(letter); }, ' ');
  std::istringstream words{text};
  return {std::istream_iterator<std::string>{words}, {}};
}

const NameRecord::Entry* entry_of(const NameRecord& record, const Revision& revision) {
  const auto found =
      std::ranges::find(record.newest_first, revision.hash, &NameRecord::Entry::hash);
  return found == record.newest_first.end() ? nullptr : &*found;
}

}  // namespace

std::vector<std::string> mistakes(const TreeDef& def, const Library& trees,
                                  const Registry& registry) {
  TreeDef alone{.name = def.name, .keys = def.keys, .root = def.root};
  std::set<std::string, std::less<>> given;
  if (!def.interface.empty()) {
    rename(alone.root, def, def.interface);
    alone.keys.clear();
    for (const auto& [key, type] : def.keys) {
      alone.keys.emplace(def.name + ":" + key, type);
    }
    for (const Port& port : def.interface) {
      const std::string key = def.name + ":" + port.name;
      const bool input = port.direction == Port::Direction::In;
      const bool optional = input && port.type.kind == Type::Optional;
      if (!alone.keys.emplace(key, optional ? port.type.item.front() : port.type).second) {
        return {"key '" + port.name + "' is also a port"};
      }
      if (input) {
        given.insert(key);
      }
    }
  }
  const auto whole = expand(alone, trees, registry);
  if (!whole) {
    return whole.error();
  }
  const auto tree = compile(*whole, registry, given);
  return tree ? std::vector<std::string>{} : tree.error();
}

std::string misnamed(const std::string& name, const Registry& registry) {
  if (!is_name(name)) {
    return "'" + name + "' is no name for a tree: 1 to 64 letters, digits, '_' and '-' are";
  }
  return registry.find_node(name) != nullptr ? "'" + name + "' is the name of a node type" : "";
}

MissionLibrary::MissionLibrary(const Registry& registry, const Library& hand_written,
                               SavedState* saved,
                               const std::map<std::string, std::string>& refused_files)
    : registry_{&registry}, saved_{saved} {
  if (saved_ != nullptr) {
    read_names();
  }
  for (const auto& [name, def] : hand_written) {
    HandWritten& file = hand_written_[name];
    const std::string said = def.refused ? def.refused->text : to_yaml(def);
    file.hash = sha256(said);
    pins_by_hand_.merge(pins_in(said));
    std::set<std::string> types;
    collect(def.root, types);
    std::ranges::for_each(
        types, [&](const std::string& type) { used_by_.emplace(tree_name(type), name); });
  }
  for (const auto& [file, text] : refused_files) {
    pins_by_hand_.merge(pins_in(text));
    const auto words = names_in(text);
    std::ranges::for_each(words,
                          [&](const std::string& word) { maybe_used_by_.emplace(word, file); });
    if (words.empty() || text.contains('\0')) {
      maybe_used_by_.emplace(kUnreadableFile, file);
    }
  }
  for (auto& [name, known] : names_) {
    if (known.record.from == NameRecord::From::File && !hand_written.contains(name)) {
      const std::string key =
          Revision{.name = name, .hash = known.record.newest_first.front().hash}.key();
      known.gone = std::format(
          "the name '{}' is gone, as its hand-written file is. Its revisions are named by their "
          "hashes, like {}",
          name, key);
      report_.push_back(std::format(
          "the file of '{0}' is gone, and so is the name. Use {1}, or delete '{0}'", name, key));
    }
  }
  std::set<std::string> seen;
  for (const auto& entry : hand_written) {
    take(hand_written, entry.first, seen);
  }
}

void MissionLibrary::read_names() {
  if (!saved_->unread().empty()) {
    report_.push_back(saved_->unread());
  }
  for (const auto& [name, record] : saved_->names()) {
    if (record) {
      names_[name].record = *record;
    } else {
      Name& known = names_[name];
      known.record.newest_first = {{.hash = ""}};
      known.damaged = std::format(
          "{}, so the Core does not know what '{}' means. Its revisions are still in 'revisions'. "
          "Delete the name, then save it again",
          record.error(), name);
      report_.push_back(known.damaged);
    }
  }
  if (!saved_->old_library().empty()) {
    report_.push_back(std::format(
        "{} is from an older Core and is not read. Save again what you want from it, then take the "
        "folder away. Until then a name means its hand-written file, or nothing",
        saved_->old_library().string()));
  }
}

void MissionLibrary::take(const Library& files, const std::string& name,
                          std::set<std::string>& seen) {
  if (!seen.insert(name).second) {
    return;
  }
  TreeDef def = files.at(name);
  for (const auto& entry : files) {
    if (names(def.root, entry.first)) {
      take(files, entry.first, seen);
    }
  }
  if (std::set<std::string> used; !def.refused && leads_to(files, def.root, name, used)) {
    def.refused = {.why = "it uses itself, or a file that uses it. `" + name +
                          "@` and a hash names one revision of it",
                   .text = {}};
  }
  const auto known = names_.find(name);
  const NameRecord before = known == names_.end() ? NameRecord{} : known->second.record;
  const Revision was{.name = name,
                     .hash = before.newest_first.empty() ? "" : before.newest_first.front().hash};
  HandWritten& file = hand_written_.at(name);
  const auto tree = canonical(def, kMaxText);
  file.holds = tree ? tree->revision.hash : "";
  if (before.over == file.hash) {
    if (file.holds != was.hash) {
      report_.push_back(std::format("'{}' stays {}, saved over its file. Change the file to fly it",
                                    name, was.key()));
    }
    return;
  }
  if (!tree) {
    report_.push_back("the file of '" + name + "' is not saved: " + tree.error().front());
    trees_.insert_or_assign(name, def);
    std::vector<NameRecord::Entry>& entries = names_[name].record.newest_first;
    entries.insert(entries.begin(), {.hash = "", .subtree = !def.interface.empty()});
    return;
  }
  const bool same = was.hash == tree->revision.hash;
  const NameRecord after = with_newest(*tree, NameRecord::From::File, "");
  if (saved_ != nullptr) {
    try {
      if (after != before || !saved_->revision(tree->revision.hash)) {
        write(*tree, after);
      }
    } catch (const std::exception& error) {
      unsaved_[tree->revision.hash] = tree->file;
      report_.push_back(tree->revision.key() + " is not saved: " + error.what());
    }
  }
  if (!was.hash.empty() && !same) {
    report_.push_back(std::format("'{}' is {} now, as its file is. It was {}", name,
                                  tree->revision.key(), was.key()));
  }
  add(*tree, after);
}

NameRecord MissionLibrary::with_newest(const Saved& tree, NameRecord::From from,
                                       const std::string& over) const {
  NameRecord record;
  if (const auto known = names_.find(tree.revision.name);
      known != names_.end() && known->second.damaged.empty()) {
    record = known->second.record;
  }
  std::erase_if(record.newest_first, [&tree](const NameRecord::Entry& entry) {
    return entry.hash == tree.revision.hash;
  });
  record.newest_first.insert(record.newest_first.begin(),
                             {.hash = tree.revision.hash, .subtree = !tree.def.interface.empty()});
  record.from = from;
  record.over = over;
  return record;
}

void MissionLibrary::write(const Saved& tree, const NameRecord& record,
                           const std::function<void()>& then) {
  if (const auto known = names_.find(tree.revision.name);
      known != names_.end() && !known->second.damaged.empty()) {
    throw NotNow{known->second.damaged};
  }
  std::map<std::string, std::string> revisions = unsaved_;
  revisions.emplace(tree.revision.hash, tree.file);
  saved_->save(tree.revision.name, with_hashes(record), revisions, [this, tree, record, then] {
    unsaved_.clear();
    add(tree, record);
    if (then) {
      then();
    }
  });
}

void MissionLibrary::add(const Saved& tree, NameRecord record) {
  if (saved_ == nullptr) {
    unsaved_[tree.revision.hash] = tree.file;
  }
  trees_.insert_or_assign(tree.revision.key(), tree.def);
  names_[tree.revision.name] = {.record = std::move(record), .gone = "", .damaged = ""};
}

std::expected<Revision, std::string> MissionLibrary::resolve(const std::string& type) const {
  const std::string name{tree_name(type)};
  const auto known = names_.find(name);
  if (name == type) {
    if (known == names_.end()) {
      return std::unexpected{"no tree '" + type + "' is saved here"};
    }
    if (!known->second.gone.empty()) {
      return std::unexpected{known->second.gone};
    }
    return Revision{.name = name, .hash = known->second.record.newest_first.front().hash};
  }
  std::vector<Revision> fit;
  if (known != names_.end()) {
    for (const NameRecord::Entry& entry : known->second.record.newest_first) {
      if (const Revision revision{.name = name, .hash = entry.hash};
          revision.key().starts_with(type)) {
        fit.push_back(revision);
      }
    }
  }
  if (const auto whole = revision_of(type); fit.empty() && whole) {
    fit.push_back(*whole);
  }
  if (fit.size() == 1) {
    return fit.front();
  }
  return std::unexpected{fit.empty() ? "no revision '" + type + "' is saved here"
                                     : "several revisions are '" + type + "': " + fit[0].key() +
                                           ", " + fit[1].key()};
}

const TreeDef* MissionLibrary::find(const std::string& type) const {
  return resolve(type)
      .and_then([this](const Revision& revision) { return load(revision); })
      .value_or(nullptr);
}

std::expected<const TreeDef*, std::string> MissionLibrary::load(const Revision& revision) const {
  const std::string key = revision.key();
  if (const auto here = trees_.find(key); here != trees_.end()) {
    return &here->second;
  }
  if (const auto known = names_.find(revision.name);
      revision.hash.empty() && known != names_.end() && !known->second.damaged.empty()) {
    return std::unexpected{known->second.damaged};
  }
  const auto refuse = [&key](const std::string& why) {
    return std::unexpected{std::format("{} cannot be used: {}", key, why)};
  };
  if (const std::string why = misnamed(revision.name, *registry_); !why.empty()) {
    return refuse(why);
  }
  const auto text = file(revision.hash);
  if (!text) {
    return refuse(text.error());
  }
  auto def = from_yaml(*text, registry_->types());
  if (!def) {
    return refuse(def.error().front());
  }
  if (def->name != revision.name) {
    return refuse("its file is of '" + def->name + "'");
  }
  std::set<std::string> types;
  collect(def->root, types);
  for (const std::string& type : types) {
    if (tree_name(type) != type) {
      const auto used =
          resolve(type).and_then([this](const Revision& pinned) { return load(pinned); });
      if (!used) {
        return refuse(used.error());
      }
    }
  }
  return &trees_.insert_or_assign(key, *std::move(def)).first->second;
}

std::expected<std::string, std::string> MissionLibrary::file(const std::string& hash) const {
  if (const auto unsaved = unsaved_.find(hash); unsaved != unsaved_.end()) {
    return unsaved->second;
  }
  return saved_ != nullptr ? saved_->revision(hash)
                           : std::unexpected{std::string{"it is not saved here"}};
}

std::vector<std::string> MissionLibrary::pin(NodeDef& node) const {
  std::size_t room = std::numeric_limits<std::size_t>::max();
  return pin(node, room);
}

std::vector<std::string> MissionLibrary::pin(NodeDef& node, std::size_t& room) const {
  std::vector<std::string> errors;
  const auto refuse =
      [&errors, where = node.id == 0 ? "" : std::format("node {} ({}): ", node.id, node.type)](
          const std::string& why) { errors.push_back(where + why); };
  const std::vector<Port>* ports = nullptr;
  if (const NodeManifest* manifest = registry_->find_node(node.type)) {
    ports = &manifest->ports;
  } else if (const auto revision = resolve(node.type); !revision) {
    if (tree_name(node.type) != node.type || names_.contains(node.type)) {
      refuse(revision.error());
    }
  } else if (const auto tree = load(*revision); !tree) {
    refuse(tree.error());
  } else {
    if (revision->hash.empty()) {
      refuse("it uses '" + revision->name + "', which is not saved");
    }
    node.type = revision->key();
    ports = &(*tree)->interface;
  }
  for (auto& [name, binding] : node.ports) {
    auto* literal = std::get_if<Value>(&binding);
    if (literal == nullptr || ports == nullptr) {
      continue;
    }
    if (const auto port = std::ranges::find(*ports, name, &Port::name);
        port != ports->end() && room > 0) {
      if (auto typed = coerce(*literal, port->type)) {
        binding = *std::move(typed);
        room -= std::min(room, size_of(binding));
      }
    }
  }
  for (NodeDef& child : node.children) {
    std::ranges::move(pin(child, room), std::back_inserter(errors));
  }
  return errors;
}

std::expected<MissionLibrary::Saved, std::vector<std::string>> MissionLibrary::canonical(
    TreeDef& def, std::size_t most) const {
  if (def.refused) {
    return std::unexpected{std::vector{def.refused->why}};
  }
  if (std::string refused = misnamed(def.name, *registry_); !refused.empty()) {
    return std::unexpected{std::vector{std::move(refused)}};
  }
  std::size_t room = 8 * most;
  for (const Port& port : def.interface) {
    room -= std::min(room, size_of(port.fallback));
  }
  if (auto errors = pin(def.root, room); !errors.empty()) {
    return std::unexpected{std::move(errors)};
  }
  std::string file = room == 0 ? "" : to_yaml(def);
  if (room == 0 || file.size() > most) {
    return std::unexpected{std::vector{
        std::format("the file is more than {} bytes with its aliases and pins written out", most)}};
  }
  auto read = from_yaml(file, registry_->types());
  if (!read) {
    return std::unexpected{std::move(read.error())};
  }
  if (auto errors = mistakes(*read, trees_, *registry_); !errors.empty()) {
    return std::unexpected{std::move(errors)};
  }
  const Revision revision{.name = def.name, .hash = sha256(file)};
  return Saved{.def = *std::move(read), .file = std::move(file), .revision = revision};
}

std::expected<MissionLibrary::Saved, std::vector<std::string>> MissionLibrary::check(
    std::string_view file) const {
  return from_yaml(file, registry_->types(), kMaxFile).and_then([this](TreeDef def) {
    return canonical(def, kMaxFile);
  });
}

std::expected<Revision, std::vector<std::string>> MissionLibrary::save(
    std::string_view file, const std::function<void(const Revision&)>& then) {
  const auto tree = check(file);
  if (!tree) {
    return std::unexpected{tree.error()};
  }
  const auto written = hand_written_.find(tree->revision.name);
  const bool is_the_file = by_hand(tree->revision);
  const NameRecord record =
      with_newest(*tree, is_the_file ? NameRecord::From::File : NameRecord::From::Client,
                  is_the_file || written == hand_written_.end() ? "" : written->second.hash);
  const auto done = [then, revision = tree->revision] {
    if (then) {
      then(revision);
    }
  };
  if (saved_ != nullptr) {
    write(*tree, record, done);
  } else {
    add(*tree, record);
    done();
  }
  return tree->revision;
}

void MissionLibrary::begin_request() {
  if (saved_ != nullptr) {
    saved_->begin_request();
  }
}

void MissionLibrary::drop_edits_of(const std::string& saved_hash) {
  if (saved_ != nullptr) {
    saved_->drop_edits_of(saved_hash);
  }
}

SavedState::Changing MissionLibrary::changing() const {
  return saved_ == nullptr ? SavedState::Changing{} : saved_->changing();
}

std::string MissionLibrary::undeletable(const std::string& name) const {
  if (saved_ != nullptr && !saved_->unread().empty()) {
    return saved_->unread();
  }
  if (hand_written_.contains(name)) {
    return std::format(
        "'{}' has a hand-written file, which would bring it back at the next start. Take the file "
        "away and start the Core again: then its name is gone, and can be deleted",
        name);
  }
  if (const auto user = used_by_.find(name); user != used_by_.end()) {
    return std::format(
        "the hand-written file of '{}' uses '{}'. Take that file away and start the Core again "
        "first",
        user->second, name);
  }
  for (const std::string& word : {name, std::string{kUnreadableFile}}) {
    if (const auto user = maybe_used_by_.find(word); user != maybe_used_by_.end()) {
      return std::format(
          "the hand-written file '{}' was refused when the Core started, and may use '{}'. Mend it "
          "or take it away, and start the Core again first",
          user->second, name);
    }
  }
  return "";
}

bool MissionLibrary::remove(const std::string& name, const std::function<void()>& then) {
  if (const std::string why = undeletable(name); !why.empty()) {
    throw NotNow{why};
  }
  const bool known = names_.contains(name);
  const auto done = [this, name, then] {
    names_.erase(name);
    if (then) {
      then();
    }
  };
  if (saved_ != nullptr) {
    saved_->remove(name, done);
  } else {
    done();
  }
  return known;
}

std::set<std::string> MissionLibrary::with_own(std::set<std::string> needed_digits) const {
  if (!saved_->unread().empty()) {
    throw NotNow{saved_->unread()};
  }
  if (const auto file = maybe_used_by_.find(kUnreadableFile); file != maybe_used_by_.end()) {
    throw NotNow{std::format(
        "the hand-written file '{}' could not be read when the Core started, so nobody knows which "
        "revisions it needs. Mend it or take it away, and start the Core again first",
        file->second)};
  }
  needed_digits.insert(pins_by_hand_.begin(), pins_by_hand_.end());
  if (const std::string& flew = saved_->interrupted().hash;
      !flew.empty() && saved_->revision(flew)) {
    needed_digits.insert(hex(flew));
  }
  for (const auto& [name, file] : hand_written_) {
    if (!file.holds.empty()) {
      needed_digits.insert(hex(file.holds));
    }
  }
  for (const auto& [name, known] : names_) {
    if (!known.record.newest_first.front().hash.empty()) {
      needed_digits.insert(hex(known.record.newest_first.front().hash));
    }
  }
  return needed_digits;
}

MissionLibrary::Unneeded MissionLibrary::unneeded(
    const std::set<std::string>& needed_digits) const {
  return saved_->unneeded(with_own(needed_digits));
}

MissionLibrary::Unneeded MissionLibrary::erase(const std::vector<std::string>& hashes,
                                               const std::set<std::string>& needed_digits) {
  const auto erased = std::make_shared<Unneeded>();
  saved_->erase(hashes, with_own(needed_digits), [this, erased](const Unneeded& trees) {
    std::set<std::string> gone;
    for (const SavedFiles::Unneeded& tree : trees) {
      gone.insert(tree.hash);
      trees_.erase(Revision{.name = tree.name, .hash = tree.hash}.key());
    }
    for (auto& [name, known] : names_) {
      forget(known.record, gone);
    }
    *erased = trees;
  });
  return *erased;
}

std::string MissionLibrary::gone(const NodeDef& node) const {
  std::set<std::string> types;
  collect(node, types);
  for (const std::string& type : types) {
    if (const auto known = names_.find(type);
        known != names_.end() && !known->second.gone.empty()) {
      return known->second.gone;
    }
  }
  return "";
}

bool MissionLibrary::newest(const Revision& revision) const {
  const auto known = names_.find(revision.name);
  return known != names_.end() && known->second.gone.empty() &&
         known->second.record.newest_first.front().hash == revision.hash;
}

bool MissionLibrary::by_hand(const Revision& revision) const {
  const auto file = hand_written_.find(revision.name);
  return file != hand_written_.end() && file->second.holds == revision.hash;
}

bool MissionLibrary::lists(const Revision& revision) const {
  const auto known = names_.find(revision.name);
  return known != names_.end() && entry_of(known->second.record, revision) != nullptr;
}

bool MissionLibrary::subtree(const Revision& revision) const {
  const auto known = names_.find(revision.name);
  const auto* entry = known == names_.end() ? nullptr : entry_of(known->second.record, revision);
  return entry != nullptr && entry->subtree;
}

std::vector<Revision> MissionLibrary::list() const {
  std::vector<Revision> all;
  for (const auto& [name, known] : names_) {
    for (const NameRecord::Entry& entry : known.record.newest_first) {
      all.push_back({.name = name, .hash = entry.hash});
    }
  }
  return all;
}

std::optional<std::map<std::string, std::vector<Port>>> MissionLibrary::interfaces(
    std::chrono::steady_clock::time_point until) const {
  std::map<std::string, std::vector<Port>> interfaces;
  for (const auto& [name, known] : names_) {
    if (!known.gone.empty() || !known.damaged.empty()) {
      continue;
    }
    if (!known.record.newest_first.front().subtree) {
      interfaces.try_emplace(name);
    } else if (const TreeDef* tree = find(name); tree != nullptr) {
      interfaces.emplace(name, tree->interface);
    }
    if (std::chrono::steady_clock::now() > until) {
      return std::nullopt;
    }
  }
  return interfaces;
}

}  // namespace poseidon
