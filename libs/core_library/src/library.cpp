#include "poseidon/core/library.hpp"

#include <openssl/sha.h>

#include <algorithm>
#include <exception>
#include <format>
#include <iterator>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <variant>

#include "poseidon/core/yaml.hpp"

namespace poseidon {
namespace {

// Bytes of a file that a client saves. Every start compiles it again.
constexpr std::size_t kMaxFile = 65536;

constexpr std::string_view kNameLetters =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-";

constexpr const char* kUnreadableFile = "";
// Why nothing is taken from a store that this start could not read.
constexpr const char* kUnread =
    "this Core could not read the library when it started, so it cannot tell what a saved mission "
    "needs. Start the Core again first: its log says if it still cannot read it";

// What names a mission file, here and in the store.
std::string hash_of(const std::string& file) {
  std::string hash(SHA256_DIGEST_LENGTH, '\0');
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL's bytes are unsigned
  const auto* bytes = reinterpret_cast<const unsigned char*>(file.data());
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
  if (SHA256(bytes, file.size(), reinterpret_cast<unsigned char*>(hash.data())) == nullptr) {
    throw std::runtime_error("OpenSSL has no SHA-256 here: check its configuration");
  }
  return hash;
}

// Gives the keys and ports of a subtree names that no world key has, as a use of it does.
void rename(NodeDef& node, const TreeDef& tree, const std::vector<Port>& ports) {
  for (auto& entry : node.ports) {
    if (auto* ref = std::get_if<Ref>(&entry.second);
        ref != nullptr &&
        (tree.keys.contains(ref->key) || std::ranges::contains(ports, ref->key, &Port::name))) {
      ref->key = tree.name + ":" + ref->key;
    } else if (ref != nullptr && ref->key.starts_with(tree.name + ":")) {
      ref->key = ":" + ref->key;  // written by hand, so it is none of them and nothing declares it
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

std::set<std::string> names_in(std::string text) {
  std::ranges::replace_if(text, [](char letter) { return !kNameLetters.contains(letter); }, ' ');
  std::istringstream words{text};
  return {std::istream_iterator<std::string>{words}, {}};
}

// Whether the names without a hash at or below `node` lead to that file, through other files too.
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

}  // namespace

void collect(const NodeDef& node, std::set<std::string>& types) {
  types.insert(node.type);
  for (const NodeDef& child : node.children) {
    collect(child, types);
  }
}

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

MissionLibrary::MissionLibrary(const Registry& registry, const Library& files, Store* store,
                               const std::map<std::string, std::string>& refused_files)
    : registry_{&registry}, store_{store} {
  if (store_ != nullptr) {
    try {
      read_store();
    } catch (const std::exception& error) {  // the files are still there to fly
      unread_ = true;
      report_.push_back(std::string{"what was saved cannot be read: "} + error.what());
    }
  }
  for (const auto& [name, def] : files) {
    by_hand_[name] = hash_of(def.refused ? def.refused->text : to_yaml(def));
    std::set<std::string> types;
    collect(def.root, types);
    std::ranges::for_each(types,
                          [&](const std::string& type) { used_.emplace(tree_name(type), name); });
  }
  for (const auto& [file, text] : refused_files) {
    const auto words = names_in(text);
    std::ranges::for_each(words, [&](const std::string& word) { may_use_.emplace(word, file); });
    if (words.empty() || text.contains('\0')) {
      may_use_.emplace(kUnreadableFile, file);
    }
  }
  for (const auto& [name, kept] : stored_) {
    if (kept.namer != Store::Namer::Client && !files.contains(name)) {
      nameless_.insert(name);
      if (kept.namer == Store::Namer::Nobody) {
        deleted_.insert(name);
      }
      if (kept.namer == Store::Namer::File) {
        report_.push_back(
            std::format("the file of '{0}' is gone, and so is the name. Use {1}, or delete '{0}'",
                        name, kept.revision.key()));
      }
    }
  }
  std::set<std::string> seen;
  for (const auto& entry : files) {
    take(files, entry.first, seen);
  }
}

void MissionLibrary::read_store() {
  for (const Store::Kept& kept : store_->read()) {
    const auto& [revision, text, over, namer] = kept;
    std::string refused = misnamed(revision.name, *registry_);
    if (hash_of(text) != revision.hash) {
      refused = "its file cannot be read, or was changed after the save";
    }
    const auto def = from_yaml(text, registry_->types());
    if (refused.empty() && !def) {
      refused = def.error().front();
    } else if (refused.empty() && def->name != revision.name) {
      refused = "its file is of '" + def->name + "'";
    }
    if (refused.empty()) {
      add({.def = *def, .file = text, .revision = revision});
      stored_[revision.name] = {.revision = revision, .text = {}, .over = over, .namer = namer};
    } else {
      report_.push_back(revision.key() + " is left out: " + refused);
      if (const auto older = stored_.find(revision.name);  // whose name is gone all the same
          older != stored_.end() && namer != Store::Namer::Client) {
        older->second.namer = namer;
      }
    }
  }
}

// Saves the file's tree, after those it uses: it pins what they are now.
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
  // Such a name would mean the revision before this one, so every start would save one more.
  if (std::set<std::string> used; !def.refused && leads_to(files, def.root, name, used)) {
    def.refused = {.why = "it uses itself, or a file that uses it. `" + name +
                          "@` and a hash names one revision of it",
                   .text = {}};
  }
  const auto known = hashes_.find(name);
  const std::string before = known == hashes_.end() ? "" : known->second.front();
  const auto tree = canonical(def, kMaxText);
  if (tree) {
    holds_[name] = tree->revision.hash;
  }
  const auto stored = stored_.find(name);
  if (stored != stored_.end() && stored->second.over == by_hand_.at(name)) {
    if (!tree || tree->revision.hash != before) {
      report_.push_back(std::format("'{}' stays {}, saved over its file. Change the file to fly it",
                                    name, Revision{.name = name, .hash = before}.key()));
    }
    return;
  }
  if (!tree) {
    report_.push_back("the file of '" + name + "' is not saved: " + tree.error().front());
    holds_[name] = "";
    trees_.insert_or_assign(name, def);
    hashes_[name].insert(hashes_[name].begin(), "");
    return;
  }
  const bool same = before == tree->revision.hash;
  if (same && (store_ == nullptr || stored->second.namer == Store::Namer::File)) {
    return;
  }
  if (!before.empty() && !same) {
    report_.push_back(std::format("'{}' is {} now, as its file is. It was {}", name,
                                  tree->revision.key(),
                                  Revision{.name = name, .hash = before}.key()));
  }
  try {
    if (store_ != nullptr) {
      store_->put({.revision = tree->revision,
                   .text = tree->file,
                   .over = {},
                   .namer = Store::Namer::File});
    }
  } catch (const std::exception& error) {  // no reason not to fly it
    report_.push_back(tree->revision.key() + " is not saved: " + error.what());
  }
  add(*tree);
}

void MissionLibrary::add(const Saved& saved) {
  const Revision& revision = saved.revision;
  std::vector<std::string>& hashes = hashes_[revision.name];
  std::erase(hashes, revision.hash);
  hashes.insert(hashes.begin(), revision.hash);
  trees_.insert_or_assign(revision.key(), saved.def);
  files_.insert_or_assign(revision.key(), saved.file);
  nameless_.erase(revision.name);
  deleted_.erase(revision.name);
}

std::expected<std::string, std::string> MissionLibrary::resolve(const std::string& type) const {
  const auto known = hashes_.find(tree_name(type));
  if (known == hashes_.end()) {
    return std::unexpected{"no tree '" + type + "' is saved here"};
  }
  if (known->first == type && nameless_.contains(type)) {
    return std::unexpected{
        std::format("the name '{}' is gone. Its revisions are named by their hashes, like {}", type,
                    Revision{.name = type, .hash = known->second.front()}.key())};
  }
  if (known->first == type) {
    return Revision{.name = type, .hash = known->second.front()}.key();
  }
  std::vector<std::string> fit;
  for (const std::string& hash : known->second) {
    if (const std::string key = Revision{.name = known->first, .hash = hash}.key();
        key.starts_with(type)) {
      fit.push_back(key);
    }
  }
  if (fit.size() == 1) {
    return fit.front();
  }
  return std::unexpected{fit.empty()
                             ? "no revision '" + type + "' is saved here"
                             : "several revisions are '" + type + "': " + fit[0] + ", " + fit[1]};
}

const TreeDef* MissionLibrary::find(const std::string& type) const {
  const auto key = resolve(type);
  return key ? &trees_.at(*key) : nullptr;
}

std::vector<std::string> MissionLibrary::pin(NodeDef& node) const {
  std::size_t room = std::numeric_limits<std::size_t>::max();
  return pin(node, room);
}

std::vector<std::string> MissionLibrary::pin(NodeDef& node, std::size_t& room) const {
  std::vector<std::string> errors;
  const std::vector<Port>* ports = nullptr;
  if (const NodeManifest* manifest = registry_->find_node(node.type)) {
    ports = &manifest->ports;
  } else if (auto key = resolve(node.type)) {
    if (tree_name(*key) == *key) {  // it has no hash, so the user's would say nothing about it
      errors.push_back("it uses '" + *key + "', which is not saved");
    }
    node.type = *std::move(key);
    ports = &trees_.at(node.type).interface;
  } else if (tree_name(node.type) != node.type ||
             nameless_.contains(node.type)) {  // else the compiler says it is no node type
    errors.push_back(key.error());
  }
  for (auto& [name, binding] : node.ports) {
    auto* literal = std::get_if<Value>(&binding);
    if (literal == nullptr || ports == nullptr) {
      continue;
    }
    if (const auto port = std::ranges::find(*ports, name, &Port::name);
        port != ports->end() && room > 0) {
      if (auto typed = coerce(*literal, port->type)) {  // else the compiler says why not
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

// The tree as its file reads back: a duration is then text, here as in every Core that gets the
// file. `def` is left pinned either way.
std::expected<MissionLibrary::Saved, std::vector<std::string>> MissionLibrary::canonical(
    TreeDef& def, std::size_t most) const {
  if (def.refused) {
    return std::unexpected{std::vector{def.refused->why}};
  }
  if (std::string refused = misnamed(def.name, *registry_); !refused.empty()) {
    return std::unexpected{std::vector{std::move(refused)}};
  }
  // A struct written `{}` gets all its fields, so the size is watched while they are filled in. A
  // value is at least two bytes of the file, a number and a comma.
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
  const Revision revision{.name = def.name, .hash = hash_of(file)};
  return Saved{.def = *std::move(read), .file = std::move(file), .revision = revision};
}

std::expected<Revision, std::vector<std::string>> MissionLibrary::save(std::string_view file) {
  auto def = from_yaml(file, registry_->types(), kMaxFile);
  if (!def) {
    return std::unexpected{std::move(def.error())};
  }
  const auto tree = canonical(*def, kMaxFile);
  if (!tree) {
    return std::unexpected{tree.error()};
  }
  if (store_ != nullptr) {
    const auto file = by_hand_.find(tree->revision.name);
    const bool same = by_hand(tree->revision);  // so the name is still the file's
    store_->put({.revision = tree->revision,
                 .text = tree->file,
                 .over = same || file == by_hand_.end() ? "" : file->second,
                 .namer = same ? Store::Namer::File : Store::Namer::Client});
  }
  add(*tree);
  return tree->revision;
}

std::string MissionLibrary::undeletable(const std::string& name) const {
  if (unread_) {
    return kUnread;
  }
  if (by_hand_.contains(name)) {
    return std::format(
        "'{}' has a hand-written file, which would bring it back at the next start. Take the file "
        "away and start the Core again: then its name is gone, and can be deleted",
        name);
  }
  if (const auto user = used_.find(name); user != used_.end()) {
    return std::format(
        "the hand-written file of '{}' uses '{}'. Take that file away and start the Core again "
        "first",
        user->second, name);
  }
  for (const std::string& word : {name, std::string{kUnreadableFile}}) {
    if (const auto user = may_use_.find(word); user != may_use_.end()) {
      return std::format(
          "the hand-written file '{}' was refused when the Core started, and may use '{}'. Mend it "
          "or take it away, and start the Core again first",
          user->second, name);
    }
  }
  return "";
}

bool MissionLibrary::remove(const std::string& name) {
  if (const std::string why = undeletable(name); !why.empty()) {
    throw NotNow{why};
  }
  const auto known = hashes_.find(name);
  if (known == hashes_.end() || deleted_.contains(name)) {
    return false;
  }
  if (const Revision newest{.name = name, .hash = known->second.front()}; store_ != nullptr) {
    store_->put({.revision = newest,
                 .text = files_.at(newest.key()),
                 .over = {},
                 .namer = Store::Namer::Nobody});
  }
  nameless_.insert(name);
  deleted_.insert(name);
  return true;
}

std::string MissionLibrary::gone(const NodeDef& node) const {
  std::set<std::string> types;
  collect(node, types);
  const auto lost = std::ranges::find_if(
      types, [this](const std::string& type) { return nameless_.contains(type); });
  return lost == types.end() ? "" : resolve(*lost).error();
}

bool MissionLibrary::newest(const Revision& revision) const {
  const auto known = hashes_.find(revision.name);
  return known != hashes_.end() && known->second.front() == revision.hash &&
         !nameless_.contains(revision.name);
}

bool MissionLibrary::by_hand(const Revision& revision) const {
  const auto held = holds_.find(revision.name);
  return held != holds_.end() && held->second == revision.hash;
}

std::vector<Revision> MissionLibrary::list() const {
  std::vector<Revision> all;
  for (const auto& [name, hashes] : hashes_) {
    if (deleted_.contains(name)) {
      continue;
    }
    for (const std::string& hash : hashes) {
      all.push_back({.name = name, .hash = hash});
    }
  }
  return all;
}

std::map<std::string, const TreeDef*> MissionLibrary::newest() const {
  std::map<std::string, const TreeDef*> newest;
  for (const auto& [name, hashes] : hashes_) {
    if (nameless_.contains(name)) {
      continue;
    }
    newest.emplace(name, &trees_.at(Revision{.name = name, .hash = hashes.front()}.key()));
  }
  return newest;
}

const std::string& MissionLibrary::file(const Revision& revision) const {
  return files_.at(revision.key());
}

const std::string* MissionLibrary::file(const std::string& hash) const {
  const auto found = std::ranges::find_if(files_, [&hash](const auto& file) {
    return Revision{.name = std::string{tree_name(file.first)}, .hash = hash}.key() == file.first;
  });
  return found == files_.end() ? nullptr : &found->second;
}

}  // namespace poseidon
