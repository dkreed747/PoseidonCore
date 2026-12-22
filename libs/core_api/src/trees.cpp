#include "poseidon/core/api/trees.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <expected>
#include <format>
#include <map>
#include <set>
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
    saved_.push_back({.tree = tree});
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
  listed.set_newest(library_->newest(tree));
  listed.set_by_hand(library_->by_hand(tree));
}

void Trees::list(const msg::ListSavedTreesRequest& /*request*/, msg::ListSavedTreesReply& reply) {
  for (const Revision& tree : library_->list()) {
    show(*reply.add_trees(), tree);
  }
}

void Trees::file(const msg::GetSavedTreeRequest& request, msg::GetSavedTreeReply& reply) const {
  const auto found = std::ranges::find(
      saved_, request.hash(), [](const Saved& saved) -> const auto& { return saved.tree.hash; });
  if (request.hash().empty() || found == saved_.end() ||
      !library_->trees().contains(found->tree.key())) {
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
  const auto before = known();
  try {
    if (const auto tree = library_->save(request.file(), held(flying))) {
      if (const std::uint32_t known = library_id(*tree); known != flying) {
        drafts_.erase(known);
      }
      show(*reply.mutable_tree(), *tree);
      for (const auto& [key, old] : before) {
        if (!library_->trees().contains(key)) {
          *reply.add_deleted() = old;
        }
      }
    } else {
      invalid(*reply.mutable_header(), tree.error());
    }
  } catch (const NotNow& full) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_NOT_WRITABLE, full.what());
  } catch (const std::exception& error) {  // the disk is full, or gone: nothing changed
    refuse(*reply.mutable_header(), msg::RESULT_CODE_INTERNAL, error.what());
  }
}

std::map<std::string, msg::SavedTree> Trees::known() {
  std::map<std::string, msg::SavedTree> all;
  for (const Revision& tree : library_->list()) {
    show(all[tree.key()], tree);
  }
  return all;
}

std::set<std::string> Trees::held(std::uint32_t flying) const {
  std::set<std::string> held;
  if (flying != 0) {
    held.insert(saved_[flying - 1].tree.key());
  }
  for (const auto& entry : drafts_) {
    held.insert(saved_[entry.first - 1].tree.key());
  }
  return held;
}

void Trees::erase(const msg::DeleteTreeRequest& request, msg::DeleteTreeReply& reply,
                  std::uint32_t flying) {
  const std::string& name = request.name();
  // What takes a new start of the Core is the longer way round, so it is said before anybody stops
  // a mission for nothing.
  if (flying != 0 && saved_[flying - 1].tree.name == name && library_->undeletable(name).empty()) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_BUSY,
           "'" + name + "' is flying: stop it first");
    return;
  }
  const auto before = known();
  try {
    const MissionLibrary::Deleted deleted = library_->remove(name);
    if (deleted.gone.empty() && deleted.pinned.empty()) {
      refuse(*reply.mutable_header(), msg::RESULT_CODE_NOT_FOUND,
             "no saved tree has the name '" + name +
                 "'. A delete takes a bare name, and deletes all its revisions");
    }
    for (const Revision& tree : deleted.gone) {
      *reply.add_deleted() = before.at(tree.key());
      drafts_.erase(library_id(tree));
    }
    for (const auto& [key, user] : deleted.pinned) {
      msg::PinnedTree& kept = *reply.add_kept();
      *kept.mutable_tree() = before.at(key);
      kept.mutable_tree()->set_newest(false);
      *kept.mutable_pinned_by() = before.at(user.key());
    }
  } catch (const NotNow& error) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_NOT_WRITABLE, error.what());
  } catch (const std::exception& error) {  // the disk failed: some may be gone
    refuse(*reply.mutable_header(), msg::RESULT_CODE_INTERNAL, error.what());
  }
}

std::optional<Draft> Trees::draft(std::uint32_t wanted, msg::ReplyHeader& refusal) const {
  const Library& trees = library_->trees();
  const auto saved =
      wanted - 1 < saved_.size() ? trees.find(saved_[wanted - 1].tree.key()) : trees.end();
  if (saved == trees.end()) {
    refuse(refusal, msg::RESULT_CODE_NOT_FOUND, "no saved tree has that library ID");
  } else if (saved->second.interface) {
    refuse(refusal, msg::RESULT_CODE_WRONG_KIND, "'" + saved->second.name + "' is a subtree");
  } else if (const std::string gone = library_->gone(saved->second.root); !gone.empty()) {
    invalid(refusal, {gone});
  } else if (const auto found = drafts_.find(wanted); found != drafts_.end()) {
    return found->second;
  } else if (auto whole = expand(saved->second, trees, *registry_); !whole) {
    invalid(refusal, whole.error());
  } else {
    Draft made{.def = *std::move(whole)};
    number(made.def.root, made, nullptr);
    return made;
  }
  return std::nullopt;
}

std::string Trees::edited() const {
  std::string all;
  for (const auto& entry : drafts_) {
    const Revision& tree = saved_[entry.first - 1].tree;
    all += (all.empty() ? "" : ", ") + tree.key().substr(0, tree.name.size() + 7);
  }
  return all;
}

void Trees::get(const msg::GetTreeRequest& request, msg::GetTreeReply& reply) const {
  if (const auto mission = draft(request.library_id(), *reply.mutable_header())) {
    reply.mutable_tree()->set_name(mission->def.name);
    reply.mutable_tree()->set_library_id(request.library_id());
    reply.mutable_tree()->set_revision(mission->revision);
    nodes_.show(*reply.mutable_tree()->mutable_root(), mission->def.root);
  }
}

std::optional<Trees::Edit> Trees::edit(const msg::EditTreeRequest& request,
                                       msg::EditTreeReply& reply, std::uint32_t flying) {
  auto mission = draft(request.library_id(), *reply.mutable_header());
  if (!mission) {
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
  if (request.ops_size() > kMaxOps) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_INVALID_ARGUMENT,
           "an edit has at most 256 ops");
    return std::nullopt;
  }
  const std::size_t most = request.library_id() == flying ? kMaxEditedFlying : kMaxEdited;
  if (drafts_.size() >= most && !drafts_.contains(request.library_id())) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_INVALID_ARGUMENT,
           std::format("this Core keeps the edits of at most {} missions, and has those of {}. To "
                       "drop the edits of one that is not flying, save its file again: library/get "
                       "has it. That also makes it the newest of its name. To delete its name "
                       "drops them too, and a restart of the Core those of all",
                       most, edited()));
    return std::nullopt;
  }
  Draft next = *std::move(mission);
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
  auto tree = compile(next.def, *registry_);
  if (!tree) {
    invalid(*reply.mutable_header(), tree.error());
    reply.clear_assigned();
    return std::nullopt;
  }
  next.revision = saved_[request.library_id() - 1].last + 1;
  return Edit{.draft = std::move(next), .tree = *std::move(tree)};
}

void Trees::keep(std::uint32_t library_id, Draft draft) {
  saved_[library_id - 1].last = draft.revision;
  drafts_[library_id] = std::move(draft);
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

// One op on the draft. An insert uses up `room`, before it is in the draft. Returns what is wrong
// with it, or nothing.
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
    if (!fits(*node, room)) {
      return "insert: " + too_much("an edit adds");
    }
    number(*node, next, reply.mutable_assigned());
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
