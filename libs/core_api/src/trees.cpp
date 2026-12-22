#include "poseidon/core/api/trees.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <expected>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "poseidon/core/api/reply.hpp"

namespace poseidon::api {
// What a mission may have, and what all the ops of one edit may add, also if a later one takes it
// away: every op costs time while other requests wait.
struct Room {
  std::size_t nodes = kMaxNodes;
  std::size_t bytes = kMaxSize;  // of port bindings. No edit adds a key
};
namespace {
constexpr int kMaxOps = 256;  // in one edit, each of which walks the tree while other requests wait

std::string too_much(std::string_view whose) {
  return std::format(
      "{} at most {} nodes, {} levels and {} MiB of port bindings, subtrees written out", whose,
      kMaxNodes, kMaxDepth, kMaxSize >> 20U);
}
// Gives an ID to every node at or below `node`, depth first.
void number(NodeDef& node, Draft& draft, msg::EditTreeReply& reply) {
  node.id = ++draft.last_id;
  reply.add_assigned(std::to_string(node.id));
  for (NodeDef& child : node.children) {
    number(child, draft, reply);
  }
}
// Whether the tree at `node` is within kMaxDepth and fits in `room`, which it uses up.
bool fits(const NodeDef& node, Room& room, std::size_t depth = 1) {
  const std::size_t bytes = size_of(node.ports);
  if (room.nodes == 0 || bytes > room.bytes || depth > kMaxDepth) {
    return false;
  }
  --room.nodes;
  room.bytes -= bytes;
  return std::ranges::all_of(
      node.children, [&room, depth](const NodeDef& child) { return fits(child, room, depth + 1); });
}
// The node with that path at or below `node`, or null.
NodeDef* find(NodeDef& node, const std::string& wanted) {
  NodeDef* found = std::to_string(node.id) == wanted ? &node : nullptr;
  for (std::size_t child = 0; found == nullptr && child < node.children.size(); ++child) {
    found = find(node.children[child], wanted);
  }
  return found;
}
// Takes the node with that path, and all below it, out from under `node`.
bool remove(NodeDef& node, const std::string& wanted) {
  if (std::erase_if(node.children, [&wanted](const NodeDef& child) {
        return std::to_string(child.id) == wanted;
      }) > 0) {
    return true;
  }
  return std::ranges::any_of(node.children,
                             [&wanted](NodeDef& child) { return remove(child, wanted); });
}
// The path of the node that an op names.
const std::string& named(const msg::EditOp& change) {
  if (change.has_set()) {
    return change.set().node();
  }
  return change.has_insert() ? change.insert().parent() : change.remove().node();
}
// Why an op cannot name this node, or nothing: it is inside a subtree.
std::string inside(NodeDef& root, const std::string& path) {
  const std::string outer = path.substr(0, path.find('/'));
  const NodeDef* user = outer == path ? nullptr : find(root, outer);
  return user == nullptr
             ? ""
             : std::format("node {} is inside {}. Set the ports of node {}, which uses it", path,
                           tree_name(user->type), outer);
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
    saved_.push_back({.tree = tree});
  }
  return known->second;
}

void Trees::show(msg::SavedTree& listed, const Revision& tree) {
  listed.set_library_id(library_id(tree));
  listed.set_name(tree.name);
  listed.set_hash(tree.hash);
  const bool mission = library_->trees().at(tree.key()).interface.empty();
  listed.set_kind(mission ? msg::TREE_KIND_MISSION : msg::TREE_KIND_SUBTREE);
  const auto draft = drafts_.find(listed.library_id());
  listed.set_revision(draft == drafts_.end() ? 1 : draft->second.revision);
}

void Trees::list(const msg::ListSavedTreesRequest& /*request*/, msg::ListSavedTreesReply& reply) {
  for (const Revision& tree : library_->list()) {
    show(*reply.add_trees(), tree);
  }
}

void Trees::file(const msg::GetSavedTreeRequest& request, msg::GetSavedTreeReply& reply) const {
  const auto found = std::ranges::find(
      saved_, request.hash(), [](const Saved& saved) -> const auto& { return saved.tree.hash; });
  if (request.hash().empty() || found == saved_.end()) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_NOT_FOUND, "no saved tree has that hash");
  } else {
    reply.set_file(library_->file(found->tree));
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
      wanted - 1 < saved_.size() ? &library_->trees().at(saved_[wanted - 1].tree.key()) : nullptr;
  if (mission == nullptr) {
    refuse(refusal, msg::RESULT_CODE_NOT_FOUND, "no saved tree has that library ID");
  } else if (!mission->interface.empty()) {
    refuse(refusal, msg::RESULT_CODE_WRONG_KIND, "'" + mission->name + "' is a subtree");
  } else if (const auto found = drafts_.find(wanted); found != drafts_.end()) {
    return &found->second;
  } else if (auto whole = expand(*mission, library_->trees(), *registry_); !whole) {
    invalid(refusal, whole.error());
  } else {
    Draft& made = drafts_[wanted];
    made.def = *mission;
    made.last_id = number(made.def.root);
    made.whole = *std::move(whole);
    return &made;
  }
  return nullptr;
}

void Trees::get(const msg::GetTreeRequest& request, msg::GetTreeReply& reply) {
  if (const Draft* mission = draft(request.library_id(), *reply.mutable_header())) {
    reply.mutable_tree()->set_name(mission->def.name);
    reply.mutable_tree()->set_library_id(request.library_id());
    reply.mutable_tree()->set_revision(mission->revision);
    nodes_.show(*reply.mutable_tree()->mutable_root(), mission->whole.root);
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
    std::string wrong = apply(next, change, room, reply);
    // At each op and not left to the compiler, so that no later op walks an oversize tree.
    if (Room most; wrong.empty() && !fits(next.def.root, most)) {
      wrong = too_much("a mission has");
    }
    if (!wrong.empty()) {
      refuse(*reply.mutable_header(), msg::RESULT_CODE_INVALID_ARGUMENT, wrong);
      reply.clear_assigned();
      return std::nullopt;
    }
  }
  auto whole = expand(next.def, library_->trees(), *registry_);
  auto tree = whole.and_then([&](TreeDef& def) {
    // engine.edit takes the same keys: those of a node taken out stay.
    def.keys.insert(mission->whole.keys.begin(), mission->whole.keys.end());
    return compile(def, *registry_);
  });
  if (!tree) {
    invalid(*reply.mutable_header(), tree.error());
  } else if (whole->keys != mission->whole.keys) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_INVALID_ARGUMENT,
           "insert: a subtree with keys of its own cannot be inserted yet");
    tree = std::unexpected{std::vector<std::string>{}};
  }
  if (!tree) {
    reply.clear_assigned();
    return std::nullopt;
  }
  next.whole = *std::move(whole);
  next.revision = saved_[request.library_id() - 1].last + 1;
  return Edit{.draft = std::move(next), .tree = *std::move(tree)};
}

void Trees::keep(std::uint32_t library_id, Draft draft) {
  saved_[library_id - 1].last = draft.revision;
  drafts_[library_id] = std::move(draft);
}

// One op on the draft. An insert uses up `room`, before it is in the draft. Returns what is wrong
// with it, or nothing.
std::string Trees::apply(Draft& next, const msg::EditOp& change, Room& room,
                         msg::EditTreeReply& reply) const {
  NodeDef& root = next.def.root;
  if (std::string wrong = inside(root, named(change)); !wrong.empty()) {
    return wrong;
  }
  if (change.has_set()) {
    NodeDef* node = find(root, change.set().node());
    if (node == nullptr) {
      return "set: no such node";
    }
    const auto binding = nodes_.read(node->type, change.set().binding());
    if (!binding) {
      return "set: " + binding.error();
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
    if (const auto errors = library_->pin(*node); !errors.empty()) {
      return "insert: " + errors.front();
    }
    if (!fits(*node, room)) {
      return "insert: " + too_much("an edit adds");
    }
    number(*node, next, reply);
    const std::size_t position =
        std::min<std::size_t>(change.insert().position(), parent->children.size());
    parent->children.insert(parent->children.begin() + static_cast<std::ptrdiff_t>(position),
                            *std::move(node));
  } else if (!change.has_remove() || !remove(root, change.remove().node())) {
    return change.has_remove() ? "remove: no such node below the root" : "an op is empty";
  }
  return {};
}

}  // namespace poseidon::api
