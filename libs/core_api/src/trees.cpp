#include "poseidon/core/api/trees.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <expected>
#include <string>
#include <utility>
#include <variant>

#include "poseidon/core/api/reply.hpp"

namespace poseidon::api {
namespace {
constexpr int kMaxOps = 256;  // in one edit, each of which walks the tree while other requests wait

// Gives an ID to every node at or below `node` that has none, depth first.
void number(NodeDef& node, Draft& draft, google::protobuf::RepeatedField<std::uint32_t>* given) {
  if (node.id == 0) {
    node.id = draft.next_id++;
    if (given != nullptr) {
      given->Add(node.id);
    }
  }
  for (NodeDef& child : node.children) {
    number(child, draft, given);
  }
}
// Whether the tree at `node` is within kMaxDepth and has at most `room` nodes, which it uses up.
bool fits(const NodeDef& node, std::size_t& room, std::size_t depth = 1) {
  if (room == 0 || depth > kMaxDepth) {
    return false;
  }
  --room;
  return std::ranges::all_of(
      node.children, [&room, depth](const NodeDef& child) { return fits(child, room, depth + 1); });
}
// The node with that ID at or below `node`, or null.
NodeDef* find(NodeDef& node, std::uint32_t wanted) {
  NodeDef* found = node.id == wanted ? &node : nullptr;
  for (std::size_t child = 0; found == nullptr && child < node.children.size(); ++child) {
    found = find(node.children[child], wanted);
  }
  return found;
}
// Whether a saved tree is named at or below `node`.
bool uses(const NodeDef& node, const Library& library) {
  return library.contains(node.type) ||
         std::ranges::any_of(node.children,
                             [&library](const NodeDef& child) { return uses(child, library); });
}
// Takes the node with that ID, and all below it, out from under `node`.
bool remove(NodeDef& node, std::uint32_t wanted) {
  if (std::erase_if(node.children, [wanted](const NodeDef& child) { return child.id == wanted; }) >
      0) {
    return true;
  }
  return std::ranges::any_of(node.children,
                             [wanted](NodeDef& child) { return remove(child, wanted); });
}
}  // namespace

Trees::Trees(const Registry& registry, MissionLibrary& library)
    : registry_{&registry}, library_{&library}, nodes_{registry, library} {
  for (const Revision& tree : library.list()) {
    library_id(tree);
  }
}

std::uint32_t Trees::library_id(const Revision& tree) {
  const auto [known, added] =
      ids_.try_emplace(tree.key(), static_cast<std::uint32_t>(saved_.size() + 1));
  if (added) {
    saved_.push_back(tree);
  }
  return known->second;
}

void Trees::show(msg::SavedTree& listed, const Revision& tree) {
  listed.set_library_id(library_id(tree));
  listed.set_name(tree.name);
  listed.set_hash(tree.hash);
  const bool subtree = library_->trees().at(tree.key()).interface.has_value();
  listed.set_kind(subtree ? msg::TREE_KIND_SUBTREE : msg::TREE_KIND_MISSION);
  const auto draft = drafts_.find(listed.library_id());
  listed.set_revision(draft == drafts_.end() ? 1 : draft->second.revision);
}

void Trees::list(const msg::ListSavedTreesRequest& /*request*/, msg::ListSavedTreesReply& reply) {
  for (const Revision& tree : library_->list()) {
    show(*reply.add_trees(), tree);
  }
}

void Trees::file(const msg::GetSavedTreeRequest& request, msg::GetSavedTreeReply& reply) const {
  const auto found = std::ranges::find(saved_, request.hash(), &Revision::hash);
  if (request.hash().empty() || found == saved_.end()) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_NOT_FOUND, "no saved tree has that hash");
  } else {
    reply.set_file(library_->file(*found));
  }
}

void Trees::save(const msg::SaveTreeRequest& request, msg::SaveTreeReply& reply,
                 std::uint32_t flying) {
  if (!library_->keeps()) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_NOT_WRITABLE,
           "this Core has no folder to save in: its platform file has no core setting 'state'");
    return;
  }
  try {
    if (const auto tree = library_->save(request.file())) {
      if (const std::uint32_t known = library_id(*tree); known != flying) {
        drafts_.erase(known);
      }
      show(*reply.mutable_tree(), *tree);
    } else {
      invalid(*reply.mutable_header(), tree.error());
    }
  } catch (const std::exception& error) {  // the disk is full, or gone: nothing changed
    refuse(*reply.mutable_header(), msg::RESULT_CODE_INTERNAL, error.what());
  }
}

const Draft* Trees::draft(std::uint32_t wanted, msg::ReplyHeader& refusal) {
  const TreeDef* mission =
      wanted - 1 < saved_.size() ? &library_->trees().at(saved_[wanted - 1].key()) : nullptr;
  if (mission == nullptr) {
    refuse(refusal, msg::RESULT_CODE_NOT_FOUND, "no saved tree has that library ID");
  } else if (mission->interface) {
    refuse(refusal, msg::RESULT_CODE_WRONG_KIND, "'" + mission->name + "' is a subtree");
  } else if (const auto found = drafts_.find(wanted); found != drafts_.end()) {
    return &found->second;
  } else if (auto whole = expand(*mission, library_->trees(), *registry_); !whole) {
    invalid(refusal, whole.error());
  } else {
    Draft& made = drafts_[wanted];
    made.def = *std::move(whole);
    number(made.def.root, made, nullptr);
    return &made;
  }
  return nullptr;
}

void Trees::get(const msg::GetTreeRequest& request, msg::GetTreeReply& reply) {
  if (const Draft* mission = draft(request.library_id(), *reply.mutable_header())) {
    reply.mutable_tree()->set_name(mission->def.name);
    reply.mutable_tree()->set_library_id(request.library_id());
    reply.mutable_tree()->set_revision(mission->revision);
    nodes_.show(*reply.mutable_tree()->mutable_root(), mission->def.root);
  }
}

std::optional<Trees::Edit> Trees::edit(const msg::EditTreeRequest& request,
                                       msg::EditTreeReply& reply) {
  const Draft* mission = draft(request.library_id(), *reply.mutable_header());
  if (mission == nullptr) {
    return std::nullopt;
  }
  reply.set_revision(mission->revision);  // unless the edit applies: also the one to read
  if (request.base_revision() != mission->revision) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_STALE_REVISION,
           "the mission is at another revision");
    return std::nullopt;
  }
  if (request.ops_size() == 0) {  // nothing to do is no new revision
    return std::nullopt;
  }
  Draft next = *mission;
  if (request.ops_size() > kMaxOps) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_INVALID_ARGUMENT,
           "an edit has at most 256 ops");
    return std::nullopt;
  }
  Room room;
  for (const msg::EditOp& change : request.ops()) {
    if (const std::string wrong = apply(next, change, room, reply); !wrong.empty()) {
      refuse(*reply.mutable_header(), msg::RESULT_CODE_INVALID_ARGUMENT, wrong);
      reply.clear_assigned();
      return std::nullopt;
    }
  }
  // Without its keys, which no edit adds to. So a mission that expands is never past it.
  if (size_of(next.def.root) > kMaxSize) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_INVALID_ARGUMENT,
           "the mission's port bindings would take more than 4 MiB");
    reply.clear_assigned();
    return std::nullopt;
  }
  auto tree = compile(next.def, *registry_);
  if (!tree) {
    invalid(*reply.mutable_header(), tree.error());
    reply.clear_assigned();
    return std::nullopt;
  }
  ++next.revision;
  return Edit{.draft = std::move(next), .tree = *std::move(tree)};
}

// Puts the nodes of each saved subtree the node names in the place of its name, as the mission
// had it done at its first read. Returns what is wrong with a use, or nothing.
std::string Trees::inlined(NodeDef& node) const {
  if (const auto errors = library_->pin(node); !errors.empty()) {
    return errors.front();
  }
  if (!uses(node, library_->trees())) {
    return {};
  }
  auto whole = expand({.name = "", .keys = {}, .root = node}, library_->trees(), *registry_);
  if (!whole) {
    return whole.error().front();
  }
  if (!whole->keys.empty()) {  // engine.edit takes no new keys
    return "a subtree with keys of its own cannot be inserted yet";
  }
  node = std::move(whole->root);
  return {};
}

std::string Trees::Room::take(const NodeDef& added) {
  if (!fits(added, nodes) && nodes == 0) {
    return "an edit adds at most " + std::to_string(kMaxNodes) + " nodes";
  }
  return take(size_of(added));
}

std::string Trees::Room::take(std::size_t size) {
  if (size > bytes) {
    return "an edit adds at most 4 MiB of port bindings";
  }
  bytes -= size;
  return {};
}

// One op on the draft. What it adds uses up `room`, and is not copied into the draft if there
// is too little. Returns what is wrong with it, or nothing.
std::string Trees::apply(Draft& next, const msg::EditOp& change, Room& room,
                         msg::EditTreeReply& reply) const {
  NodeDef& root = next.def.root;
  if (change.has_set()) {
    NodeDef* node = find(root, change.set().node());
    if (node == nullptr) {
      return "set: no such node";
    }
    const auto binding = nodes_.read(node->type, change.set().binding());
    if (!binding) {
      return "set: " + binding.error();
    }
    if (const std::string wrong =
            room.take(change.set().binding().port().size() + size_of(*binding));
        !wrong.empty()) {
      return "set: " + wrong;
    }
    node->ports.erase(change.set().binding().port());
    if (!std::holds_alternative<Unbound>(*binding)) {
      node->ports.emplace(change.set().binding().port(), *binding);
    }
  } else if (change.has_insert()) {
    NodeDef* parent = find(root, change.insert().parent());
    if (parent == nullptr) {
      return "insert: no such parent";
    }
    auto node = nodes_.read(change.insert().node());
    if (!node) {
      return "insert: " + node.error();
    }
    if (const std::string wrong = inlined(*node); !wrong.empty()) {
      return "insert: " + wrong;
    }
    if (const std::string wrong = room.take(*node); !wrong.empty()) {
      return "insert: " + wrong;
    }
    number(*node, next, reply.mutable_assigned());
    const std::size_t position =
        std::min<std::size_t>(change.insert().position(), parent->children.size());
    parent->children.insert(parent->children.begin() + static_cast<std::ptrdiff_t>(position),
                            *std::move(node));
    // Checked here and not left to the compiler, so that no later op walks an oversize tree.
    if (std::size_t most = kMaxNodes; !fits(root, most)) {
      return "insert: the tree would be too large or too deep";
    }
  } else if (!change.has_remove() || !remove(root, change.remove().node())) {
    return change.has_remove() ? "remove: no such node below the root" : "an op is empty";
  }
  return {};
}

}  // namespace poseidon::api
