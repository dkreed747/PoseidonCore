#include "poseidon/core/library.hpp"

#include <algorithm>
#include <exception>
#include <format>
#include <regex>
#include <set>
#include <utility>
#include <variant>

#include "poseidon/core/yaml.hpp"

namespace poseidon {
namespace {

std::string quoted(const std::string& text) { return to_text(Value{text}); }

// The text the hash is of. Every name is quoted, so no two trees share a text.
void describe(std::string& out, const Binding& binding) {
  if (const auto* ref = std::get_if<Ref>(&binding)) {
    out += "$" + quoted(ref->key);
  } else if (const auto* literal = std::get_if<Value>(&binding)) {
    out += to_text(*literal);
  } else {
    out += "unbound";
  }
}
void describe(std::string& out, const NodeDef& node) {
  out += quoted(node.type) + "(";
  for (const auto& [port, binding] : node.ports) {
    out += quoted(port) + ":";
    describe(out, binding);
    out += ",";
  }
  out += ")[";
  for (const NodeDef& child : node.children) {
    describe(out, child);
  }
  out += "]";
}

// Whether the tree works by itself. A subtree is held to it with its ports as keys: its inputs are
// written by whoever uses it.
std::vector<std::string> wrong(TreeDef def, const Library& trees, const Registry& registry) {
  std::set<std::string, std::less<>> given;
  for (const Port& port : def.interface.value_or(std::vector<Port>{})) {
    if (!def.keys.emplace(port.name, port.type).second) {
      return {"key '" + port.name + "' is also a port"};
    }
    if (port.direction == Port::Direction::In) {
      given.insert(port.name);
    }
  }
  def.interface.reset();
  const auto whole = expand(def, trees, registry);
  if (!whole) {
    return whole.error();
  }
  const auto tree = compile(*whole, registry, given);
  return tree ? std::vector<std::string>{} : tree.error();
}

bool names(const NodeDef& node, const std::string& tree) {
  return node.type == tree || std::ranges::any_of(node.children, [&tree](const NodeDef& child) {
           return names(child, tree);
         });
}

}  // namespace

std::string Revision::key() const {
  return hash == 0 ? name : std::format("{}@{:016x}", name, hash);
}

std::uint64_t tree_hash(const TreeDef& def) {
  std::string text = quoted(def.name) + "{";
  for (const auto& [key, type] : def.keys) {
    text += quoted(key) + ":" + type_name(type) + ",";
  }
  text += "}";
  if (def.interface) {
    text += "<";
    for (const Port& port : *def.interface) {
      text += port.direction == Port::Direction::In ? "in " : "out ";
      text += quoted(port.name) + ":" + type_name(port.type) + "=";
      describe(text, port.fallback);
      text += quoted(port.description) + ",";
    }
    text += ">";
  }
  describe(text, def.root);
  return fnv1a(text);
}

MissionLibrary::MissionLibrary(const Registry& registry, const Library& files, Store* store)
    : registry_{&registry}, store_{store} {
  if (store_ != nullptr) {
    read_store();
  }
  std::set<std::string> seen;
  for (const auto& entry : files) {
    take(files, entry.first, seen);
  }
}

void MissionLibrary::read_store() {
  for (const std::string& name : store_->names()) {
    std::vector<std::uint64_t> hashes = store_->history(name);
    std::ranges::reverse(hashes);  // `add` makes each the newest in turn
    for (const std::uint64_t hash : hashes) {
      const Revision revision{.name = name, .hash = hash};
      const auto def = from_yaml(store_->get(hash), registry_->types());
      if (!def) {
        troubles_.push_back(revision.key() + " is left out: " + def.error().front());
      } else if (def->name != name || tree_hash(*def) != hash) {
        troubles_.push_back(revision.key() + " is left out: its file was changed after the save");
      } else {
        add(revision, *def);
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
  const TreeDef& def = files.at(name);
  for (const auto& entry : files) {
    if (names(def.root, entry.first)) {
      take(files, entry.first, seen);
    }
  }
  const auto tree = canonical(def);
  if (!tree) {
    troubles_.push_back("the file of '" + name + "' is not saved: " + tree.error().front());
    trees_.try_emplace(name, def);
    return;
  }
  const Revision revision{.name = name, .hash = tree_hash(*tree)};
  const std::vector<std::uint64_t>& known = history_[name];
  if (std::ranges::contains(known, revision.hash)) {
    if (known.front() != revision.hash) {
      troubles_.push_back("the file of '" + name + "' is an older revision, " + revision.key() +
                          ". The newest stays " +
                          Revision{.name = name, .hash = known.front()}.key());
    }
    return;
  }
  try {
    if (store_ != nullptr) {
      store_->put(revision, to_yaml(*tree));
    }
  } catch (const std::exception& error) {  // no reason not to fly it
    troubles_.emplace_back(error.what());
  }
  add(revision, *tree);
}

void MissionLibrary::add(const Revision& revision, const TreeDef& def) {
  std::vector<std::uint64_t>& hashes = history_[revision.name];
  std::erase(hashes, revision.hash);
  hashes.insert(hashes.begin(), revision.hash);
  trees_.insert_or_assign(revision.key(), def);
  trees_.insert_or_assign(revision.name, def);
}

void MissionLibrary::settle(NodeDef& node, std::vector<std::string>& errors) const {
  const std::vector<Port>* ports = nullptr;
  if (const NodeManifest* manifest = registry_->find_node(node.type)) {
    ports = &manifest->ports;
  } else if (const auto used = trees_.find(node.type); used != trees_.end()) {
    ports = used->second.interface ? &*used->second.interface : nullptr;
    if (const auto known = history_.find(node.type); known != history_.end()) {
      node.type = Revision{.name = node.type, .hash = known->second.front()}.key();
    } else if (!node.type.contains('@')) {
      errors.push_back("it uses '" + node.type + "', which is not saved");
    }
  }
  for (auto& [name, binding] : node.ports) {
    auto* literal = std::get_if<Value>(&binding);
    if (literal == nullptr || ports == nullptr) {
      continue;
    }
    if (const auto port = std::ranges::find(*ports, name, &Port::name); port != ports->end()) {
      if (auto typed = coerce(*literal, port->type)) {  // else the compiler says why not
        binding = *std::move(typed);
      }
    }
  }
  for (NodeDef& child : node.children) {
    settle(child, errors);
  }
}

std::expected<TreeDef, std::vector<std::string>> MissionLibrary::canonical(TreeDef def) const {
  // The name is part of a file's name and of a key.
  static const std::regex kName{"[A-Za-z0-9_-]{1,64}"};
  std::vector<std::string> errors;
  if (!std::regex_match(def.name, kName)) {
    errors.push_back("'" + def.name +
                     "' is no name to save: 1 to 64 letters, digits, '_' and '-' are");
  }
  settle(def.root, errors);
  if (!errors.empty()) {
    return std::unexpected{std::move(errors)};
  }
  // As its file reads back: a duration is then text, here as in every Core that gets the file.
  auto read = from_yaml(to_yaml(def), registry_->types());
  if (read) {
    errors = wrong(*read, trees_, *registry_);
  }
  return errors.empty() ? std::move(read) : std::unexpected{std::move(errors)};
}

std::expected<Revision, std::vector<std::string>> MissionLibrary::save(std::string_view file) {
  const auto tree = from_yaml(file, registry_->types()).and_then([this](const TreeDef& def) {
    return canonical(def);
  });
  if (!tree) {
    return std::unexpected{tree.error()};
  }
  Revision revision{.name = tree->name, .hash = tree_hash(*tree)};
  if (const auto same = trees_.find(revision.key());
      same != trees_.end() && same->second != *tree) {
    return std::unexpected{std::vector{"another tree has the hash of " + revision.key()}};
  }
  if (store_ != nullptr) {
    store_->put(revision, to_yaml(*tree));
  }
  add(revision, *tree);
  return revision;
}

std::vector<Revision> MissionLibrary::list() const {
  std::vector<Revision> all;
  for (const auto& entry : trees_) {
    if (const auto known = history_.find(entry.first); known != history_.end()) {
      for (const std::uint64_t hash : known->second) {
        all.push_back({.name = entry.first, .hash = hash});
      }
    } else if (!entry.first.contains('@')) {
      all.push_back({.name = entry.first});
    }
  }
  return all;
}

std::string MissionLibrary::file(const Revision& revision) const {
  return to_yaml(trees_.at(revision.key()));
}

}  // namespace poseidon
