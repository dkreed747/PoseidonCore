#include "poseidon/core/api/trees.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <expected>
#include <format>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "poseidon/core/api/reply.hpp"
#include "poseidon/core/yaml.hpp"

namespace poseidon::api {
struct Room {
  std::size_t nodes = kMaxNodes;
  std::size_t bytes = kMaxSize;
};
namespace {
constexpr std::string_view kNoFolder =
    "this Core has no folder to save in: its platform file has no core setting 'state'";
constexpr int kMaxOps = 256;

std::string too_much(std::string_view whose) {
  return std::format(
      "{} at most {} nodes, {} levels and {} MiB of port bindings, subtrees written out", whose,
      kMaxNodes, kMaxDepth, kMaxSize >> 20U);
}
void number(NodeDef& node, Draft& draft, msg::EditTreeReply& reply) {
  node.id = ++draft.last_id;
  reply.add_assigned(std::to_string(node.id));
  for (NodeDef& child : node.children) {
    number(child, draft, reply);
  }
}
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
NodeDef* find(NodeDef& node, const std::string& wanted) {
  NodeDef* found = std::to_string(node.id) == wanted ? &node : nullptr;
  for (std::size_t child = 0; found == nullptr && child < node.children.size(); ++child) {
    found = find(node.children[child], wanted);
  }
  return found;
}
bool remove(NodeDef& node, const std::string& wanted) {
  if (std::erase_if(node.children, [&wanted](const NodeDef& child) {
        return std::to_string(child.id) == wanted;
      }) > 0) {
    return true;
  }
  return std::ranges::any_of(node.children,
                             [&wanted](NodeDef& child) { return remove(child, wanted); });
}
std::string missing(NodeDef& root, const std::string& path) {
  const std::string outer = path.substr(0, path.find('/'));
  const NodeDef* user = outer == path ? nullptr : find(root, outer);
  const bool use = user != nullptr && tree_name(user->type) != user->type;
  return !use ? "no such node"
              : std::format(
                    "node {} is inside {}, which stays as it was saved. Name node {}, "
                    "which uses it",
                    path, tree_name(user->type), outer);
}
void add_used(Library& used, const NodeDef& node, const Library& files) {
  if (const auto file = files.find(node.type); file != files.end()) {
    used.insert(*file);
  }
  for (const NodeDef& child : node.children) {
    add_used(used, child, files);
  }
}
}  // namespace

Trees::Trees(const Registry& registry, MissionLibrary& library, const TreeDef& fallback,
             const Library& hand_written)
    : registry_{&registry}, library_{&library}, nodes_{registry, library} {
  if (!fallback.root.type.empty()) {
    Library used;
    add_used(used, fallback.root, hand_written);
    const MissionLibrary files{registry, used};
    fallback_.emplace().set_name(fallback.name);
    Nodes{registry, files}.show(*fallback_->mutable_root(), fallback.root);
  }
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
  listed.set_kind(library_->subtree(tree) ? msg::TREE_KIND_SUBTREE : msg::TREE_KIND_MISSION);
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
  if (const auto file = library_->file(request.hash())) {
    reply.set_file(*file);
  } else {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_NOT_FOUND,
           "no saved tree has that hash: " + file.error());
  }
}

void Trees::refuse_during_a_change(const Draft& mission, std::uint32_t library_id,
                                   std::uint32_t flying) const {
  const Revision& tree = saved_.at(library_id - 1).tree;
  const SavedState::Changing changing = library_->changing();
  if (library_id != flying && changing.name == tree.name) {
    throw NotNow{std::format(
        "a save or delete of '{}' is not over, as the disk of the 'state' folder does not "
        "answer in time. Nothing changed: try again later",
        tree.name)};
  }
  if (changing.erased.empty()) {
    return;
  }
  std::set<std::string> used = pins_in(to_yaml(mission.whole));
  used.insert(hex(tree.hash));
  if (std::ranges::any_of(changing.erased, [&used](const std::string& hash) {
        return std::ranges::any_of(
            used, [&](const std::string& digits) { return hex(hash).starts_with(digits); });
      })) {
    throw NotNow{std::format(
        "a clean-up that may erase '{}' or what it uses is not over, as the disk of the 'state' "
        "folder does not answer in time. Nothing changed: try again later",
        tree.key().substr(0, tree.name.size() + 7))};
  }
}

void Trees::check(const msg::CheckTreeRequest& request, msg::CheckTreeReply& reply) const {
  try {
    if (const auto tree = library_->check(request.file()); !tree) {
      invalid(*reply.mutable_header(), tree.error());
    }
  } catch (const std::exception& error) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_INTERNAL, error.what());
  }
}

void Trees::save(const msg::SaveTreeRequest& request, msg::SaveTreeReply& reply,
                 std::uint32_t flying, const std::string& why_no_edit) {
  if (!library_->keeps()) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_NOT_WRITABLE, std::string{kNoFolder});
    return;
  }
  try {
    if (!why_no_edit.empty() && drops_edits(request.file(), flying)) {
      refuse(*reply.mutable_header(), msg::RESULT_CODE_PERMISSION_DENIED,
             "this mission is saved already, and has edits that saving it again would drop. " +
                 why_no_edit);
      return;
    }
    const auto drop_edits = [this, flying](const Revision& saved) {
      if (const std::uint32_t known = library_id(saved); known != flying) {
        drop(known);
      }
    };
    if (const auto tree = library_->save(request.file(), drop_edits)) {
      show(*reply.mutable_tree(), *tree);
    } else {
      invalid(*reply.mutable_header(), tree.error());
    }
  } catch (const NotNow& full) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_NOT_WRITABLE, full.what());
  } catch (const std::exception& error) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_INTERNAL, error.what());
  }
}

bool Trees::drops_edits(std::string_view file, std::uint32_t flying) const {
  const auto tree = library_->check(file);
  const auto known = tree ? ids_.find(tree->revision.key()) : ids_.end();
  return known != ids_.end() && known->second != flying && drafts_.contains(known->second);
}

void Trees::erase(const msg::DeleteTreeRequest& request, msg::DeleteTreeReply& reply,
                  std::uint32_t flying) {
  const std::string& name = request.name();
  if (flying != 0 && saved_[flying - 1].tree.name == name && library_->undeletable(name).empty()) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_BUSY,
           "'" + name + "' is flying: stop it first");
    return;
  }
  msg::ListSavedTreesReply before;
  list({}, before);
  try {
    const auto drop_edits = [this, name] {
      for (std::size_t tree = 0; tree < saved_.size(); ++tree) {
        if (saved_[tree].tree.name == name) {
          drop(static_cast<std::uint32_t>(tree + 1));
        }
      }
    };
    if (!library_->remove(name, drop_edits)) {
      refuse(*reply.mutable_header(), msg::RESULT_CODE_NOT_FOUND,
             "no saved tree has the name '" + name + "'. A delete takes a bare name");
      return;
    }
    for (const msg::SavedTree& tree : before.trees()) {
      if (tree.name() == name) {
        *reply.add_deleted() = tree;
      }
    }
  } catch (const NotNow& error) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_NOT_WRITABLE, error.what());
  } catch (const std::exception& error) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_INTERNAL, error.what());
  }
}

void Trees::clean(const msg::CleanLibraryRequest& request, msg::CleanLibraryReply& reply,
                  bool flying) {
  if (!library_->keeps()) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_NOT_WRITABLE, std::string{kNoFolder});
    return;
  }
  if (flying) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_BUSY,
           "a mission or the fallback tree is flying: stop it first");
    return;
  }
  std::set<std::string> needed;
  for (const auto& [mission, draft] : drafts_) {
    needed.insert(hex(saved_[mission - 1].tree.hash));
    needed.merge(pins_in(to_yaml(draft.def)));
  }
  try {
    const auto trees =
        request.erase().empty()
            ? library_->unneeded(needed)
            : library_->erase({request.erase().begin(), request.erase().end()}, needed);
    for (const SavedFiles::Unneeded& tree : trees) {
      msg::UnneededTree& listed = *reply.add_trees();
      listed.set_name(tree.name);
      listed.set_hash(tree.hash);
      listed.set_size(tree.bytes);
    }
  } catch (const NotNow& error) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_NOT_WRITABLE, error.what());
  } catch (const std::exception& error) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_INTERNAL, error.what());
  }
}

std::expected<Draft, std::vector<std::string>> Trees::as_saved(const Revision& tree) const {
  const auto saved = library_->load(tree);
  if (!saved) {
    return std::unexpected{std::vector{saved.error()}};
  }
  return outline(**saved, library_->trees(), *registry_).transform([&](TreeDef whole) {
    Draft made{.def = **saved, .whole = std::move(whole), .hash = tree.hash};
    made.last_id = number(made.def.root);
    return made;
  });
}

std::optional<Draft> Trees::draft(std::uint32_t wanted, msg::ReplyHeader& refusal) const {
  if (wanted - 1 >= saved_.size() || !library_->lists(saved_[wanted - 1].tree)) {
    refuse(refusal, msg::RESULT_CODE_NOT_FOUND, "no saved tree has that library ID");
  } else if (const auto saved = library_->load(saved_[wanted - 1].tree); !saved) {
    invalid(refusal, {saved.error()});
  } else if (const std::string gone = library_->gone((*saved)->root); !gone.empty()) {
    invalid(refusal, {gone});
  } else if (const auto found = drafts_.find(wanted); found != drafts_.end()) {
    return found->second;
  } else if (auto made = as_saved(saved_[wanted - 1].tree); !made) {
    invalid(refusal, made.error());
  } else {
    return *std::move(made);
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
  if (request.fallback()) {
    if (fallback_) {
      *reply.mutable_tree() = *fallback_;
    } else {
      refuse(*reply.mutable_header(), msg::RESULT_CODE_NOT_FOUND,
             "the platform file of this Core names no fallback tree");
    }
  } else if (const auto mission = draft(request.library_id(), *reply.mutable_header())) {
    reply.mutable_tree()->set_name(mission->def.name);
    reply.mutable_tree()->set_library_id(request.library_id());
    reply.mutable_tree()->set_revision(mission->revision);
    for (const Port& port : mission->def.interface) {
      api::show(*reply.mutable_tree()->add_interface(), port);
    }
    nodes_.show(*reply.mutable_tree()->mutable_root(), mission->whole.root);
  }
}

namespace {
std::nullopt_t rejected(msg::EditTreeReply& reply, const std::vector<std::string>& errors) {
  invalid(*reply.mutable_header(), errors);
  reply.clear_assigned();
  return std::nullopt;
}
}  // namespace

std::optional<Trees::Edit> Trees::edit(const msg::EditTreeRequest& request,
                                       msg::EditTreeReply& reply, std::uint32_t flying) {
  auto mission = draft(request.library_id(), *reply.mutable_header());
  if (!mission) {
    return std::nullopt;
  }
  reply.set_revision(mission->revision);
  if (request.base_revision() != mission->revision) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_STALE_REVISION,
           "the mission is at another revision");
    return std::nullopt;
  }
  if (request.ops_size() == 0) {
    return std::nullopt;
  }
  if (request.ops_size() > kMaxOps) {
    refuse(*reply.mutable_header(), msg::RESULT_CODE_INVALID_ARGUMENT,
           "an edit has at most 256 ops");
    return std::nullopt;
  }
  const std::size_t most = request.library_id() == flying ? kMaxEditedFlying : kMaxEdited;
  if (drafts_.size() >= most && !drafts_.contains(request.library_id())) {
    refuse(
        *reply.mutable_header(), msg::RESULT_CODE_INVALID_ARGUMENT,
        std::format("this Core keeps the edits of at most {} missions, and has those of {}. To "
                    "drop the edits of one that is not flying, save its file again: library/get "
                    "has it. That also makes it the newest of its name. To delete its name "
                    "drops them too, and a restart of the Core those of all but the mission that "
                    "is flying then",
                    most, edited()));
    return std::nullopt;
  }
  Draft next = *std::move(mission);
  Room room;
  for (const msg::EditOp& change : request.ops()) {
    std::string wrong = apply(next, change, room, reply);
    if (Room most; wrong.empty() && !fits(next.def.root, most)) {
      wrong = too_much("a mission has");
    }
    if (!wrong.empty()) {
      refuse(*reply.mutable_header(), msg::RESULT_CODE_INVALID_ARGUMENT, wrong);
      reply.clear_assigned();
      return std::nullopt;
    }
  }
  auto whole = outline(next.def, library_->trees(), *registry_);
  if (!whole) {
    return rejected(reply, whole.error());
  }
  whole->keys.insert(next.whole.keys.begin(), next.whole.keys.end());
  std::string added;
  for (const auto& entry : whole->keys) {
    if (added.empty() && !std::ranges::contains(next.whole.keys, entry)) {
      added = entry.first;
    }
  }
  next.whole = *std::move(whole);
  refuse_during_a_change(next, request.library_id(), flying);
  auto file = library_->canonical(next.def, kMaxText);
  if (!file) {
    return rejected(reply, file.error());
  }
  next.def = std::move(file->def);
  next.hash = file->revision.hash;
  const std::string& saved_hash = saved_[request.library_id() - 1].tree.hash;
  next.edits = next.hash == saved_hash
                   ? nullptr
                   : std::make_shared<const Edits>(
                         Edits{.saved_hash = saved_hash, .file = std::move(file->file)});
  auto tree = request.library_id() == flying ? fly(next, started_) : Tree{};
  if (!tree) {
    return rejected(reply, tree.error());
  }
  if (!added.empty()) {
    const std::string name = added.substr(added.find('.', added.find('#')) + 1);
    refuse(
        *reply.mutable_header(), msg::RESULT_CODE_INVALID_ARGUMENT,
        std::format("the nodes of a subtree would share a new key, '{}', which an edit cannot add "
                    "yet. If '{}' is an output of the node that you insert or set, bind it to a "
                    "key of the mission. If "
                    "not, make the change in the mission's file and save it",
                    added, name));
    reply.clear_assigned();
    return std::nullopt;
  }
  next.revision = saved_[request.library_id() - 1].last + 1;
  return Edit{.draft = std::move(next), .tree = *std::move(tree)};
}

std::optional<Arguments> Trees::arguments(const msg::StartMissionRequest& request,
                                          msg::ReplyHeader& refusal) const {
  Arguments arguments;
  std::vector<std::string> wrong;
  const std::string mission = saved_.at(request.library_id() - 1).tree.key();
  for (const msg::PortValue& sent : request.arguments()) {
    auto value = nodes_.read(mission, sent.port(), sent.value());
    if (!value) {
      wrong.push_back(std::format("input '{}' {}", sent.port(), value.error()));
    } else if (!arguments.emplace(sent.port(), *std::move(value)).second) {
      wrong.push_back("input '" + sent.port() + "' is given twice");
    }
  }
  std::size_t size = 0;
  for (const msg::PortValue& shown : show(request.library_id(), arguments)) {
    size += shown.ByteSizeLong();
  }
  if (size > kMaxPortValues) {
    wrong.push_back(
        std::format("the arguments take {} bytes with every field written out, and {} is the most",
                    size, kMaxPortValues));
  }
  if (!wrong.empty()) {
    invalid(refusal, wrong);
    return std::nullopt;
  }
  return arguments;
}

std::vector<msg::PortValue> Trees::show(std::uint32_t library_id,
                                        const Arguments& arguments) const {
  std::vector<msg::PortValue> shown;
  for (const auto& [port, value] : arguments) {
    msg::PortValue& sent = shown.emplace_back();
    sent.set_port(port);
    nodes_.show(*sent.mutable_value(), saved_.at(library_id - 1).tree.key(), port, value);
  }
  return shown;
}

std::expected<Tree, std::vector<std::string>> Trees::fly(const Draft& mission,
                                                         const Arguments& arguments) const {
  return expand(mission.def, library_->trees(), *registry_, arguments)
      .and_then([&](TreeDef def) {
        def.keys.insert(mission.whole.keys.begin(), mission.whole.keys.end());
        return compile(std::move(def), *registry_);
      })
      .transform([&](Tree tree) {
        tree.hash = mission.hash;
        tree.arguments = arguments;
        tree.edits = mission.edits;
        return tree;
      });
}

std::expected<std::uint32_t, std::string> Trees::take_up(const Mission& left) {
  if (left.edits && left.hash.empty()) {
    return std::unexpected{"its edits could not be saved"};
  }
  try {
    const Revision flew{.name = left.name, .hash = left.hash};
    const Revision saved{.name = left.name,
                         .hash = left.edits ? left.edits->saved_hash : left.hash};
    const auto known = ids_.find(saved.key());
    if (known == ids_.end()) {
      return std::unexpected{"the revision that flew is not saved any more"};
    }
    if (left.edits) {
      auto edited = as_saved(flew);
      if (!edited) {
        return std::unexpected{edited.error().front()};
      }
      edited->revision = saved_[known->second - 1].last + 1;
      edited->edits = left.edits;
      keep(known->second, *std::move(edited));
    }
    return known->second;
  } catch (const std::exception& error) {
    return std::unexpected{std::string{error.what()}};
  }
}

std::expected<Start, std::string> Trees::interrupted(
    const std::expected<std::uint32_t, std::string>& left,
    const std::expected<Progress, std::string>& from) {
  if (!from || !left) {
    return std::unexpected{from ? left.error() : from.error()};
  }
  try {
    msg::ReplyHeader refusal;
    const auto made = draft(*left, refusal);
    if (!made) {
      return std::unexpected{refusal.message()};
    }
    auto tree = fly(*made, from->arguments);
    if (!tree) {
      return std::unexpected{tree.error().front()};
    }
    started(from->arguments);
    return Start{.library_id = *left,
                 .revision = made->revision,
                 .tree = *std::move(tree),
                 .arguments = show(*left, from->arguments)};
  } catch (const std::exception& error) {
    return std::unexpected{std::string{error.what()}};
  }
}

void Trees::drop(std::uint32_t library_id) {
  drafts_.erase(library_id);
  library_->drop_edits_of(saved_[library_id - 1].tree.hash);
}

void Trees::keep(std::uint32_t library_id, Draft draft) {
  if (!draft.edits) {
    drop(library_id);
  }
  saved_[library_id - 1].last = draft.revision;
  drafts_[library_id] = std::move(draft);
}

std::string Trees::apply(Draft& next, const msg::EditOp& change, Room& room,
                         msg::EditTreeReply& reply) const {
  NodeDef& root = next.def.root;
  if (change.has_set()) {
    NodeDef* node = find(root, change.set().node());
    if (node == nullptr) {
      return "set: " + missing(root, change.set().node());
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
      return "insert: " + missing(root, change.insert().parent());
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
  } else if (!change.has_remove()) {
    return "an op is empty";
  } else if (const std::string& node = change.remove().node(); !remove(root, node)) {
    return "remove: " + (find(root, node) != nullptr ? "the root stays" : missing(root, node));
  }
  return {};
}

}  // namespace poseidon::api
