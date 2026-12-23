#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "poseidon/core/api/nodes.hpp"
#include "poseidon/core/engine/tree.hpp"
#include "poseidon/core/library.hpp"
#include "poseidon/registry.hpp"
#include "poseidon/triton/v1/triton.pb.h"

namespace poseidon::api {

// A mission as a client has edited it.
struct Draft {
  TreeDef def;    // as a file says it: a subtree is one node, which names it by its hash
  TreeDef whole;  // the same expanded, its own ports as they are written: a start has the values
  std::uint32_t revision = 1;  // 1: as it was saved. An edit gives the next number of its mission
  std::uint32_t last_id = 0;   // the largest a node has had, so that no id is given twice
};

struct Room;  // what an edit may still add

// The most missions with edits a Core keeps at once: each may take several MiB. An edit of one more
// is refused, as every other holds somebody's work. The mission that flies has places of its own,
// so that what was edited on the ground keeps nobody from changing it.
inline constexpr std::size_t kMaxEdited = 16;
inline constexpr std::size_t kMaxEditedFlying = 32;

// library/* and tree/*: the saved trees, and the draft of each mission that was edited since boot.
// Any other draft is made when it is asked for, with the same node IDs each time. A library ID
// names one revision until the Core restarts: its place in the library's list then, from 1, and the
// next number for what is saved later.
class Trees {
 public:
  // An edit that compiles and is not kept yet: a running mission must take it first.
  struct Edit {
    Draft draft;
    Tree tree;  // with the arguments it flies with. Without a node if it is not flying
  };

  // Both must outlive this.
  Trees(const Registry& registry, MissionLibrary& library);
  void list(const msg::ListSavedTreesRequest& request, msg::ListSavedTreesReply& reply);
  // The mission file of a revision, by its hash.
  void file(const msg::GetSavedTreeRequest& request, msg::GetSavedTreeReply& reply) const;
  // `flying` is the library ID of the running mission, or 0. Any other starts as it was saved,
  // without the edits made here. A flying one keeps them, and its revision in the reply says so.
  void save(const msg::SaveTreeRequest& request, msg::SaveTreeReply& reply, std::uint32_t flying);
  // Deletes a name and its revisions, with the edits made here. Not while one of them flies.
  void erase(const msg::DeleteTreeRequest& request, msg::DeleteTreeReply& reply,
             std::uint32_t flying);
  void get(const msg::GetTreeRequest& request, msg::GetTreeReply& reply) const;
  // Every op on a copy, then the compiler. Nothing, and the reply is complete, if there is
  // nothing to keep.
  std::optional<Edit> edit(const msg::EditTreeRequest& request, msg::EditTreeReply& reply,
                           std::uint32_t flying);
  // The arguments of a start of that mission, whose draft there is. Nothing, and the reply says
  // why, if one is given twice or its value is not of the shape its port takes. Whether they fit is
  // for `fly` to say.
  std::optional<Arguments> arguments(const msg::StartMissionRequest& request,
                                     msg::ReplyHeader& refusal) const;
  // The same for a client to read, each with every field.
  [[nodiscard]] std::vector<msg::PortValue> show(std::uint32_t library_id,
                                                 const Arguments& arguments) const;
  // The mission as the engine takes it, for a start or a live edit: compiled, with these arguments
  // in the place of its ports. Or every reason it cannot fly with them.
  [[nodiscard]] std::expected<Tree, std::vector<std::string>> fly(const Draft& mission,
                                                                  const Arguments& arguments) const;
  // A mission has started with these. A live edit keeps them.
  void started(Arguments arguments) { started_ = std::move(arguments); }
  // Makes it the draft of that mission.
  void keep(std::uint32_t library_id, Draft draft);

  // The draft of the mission with that library ID. Nothing, and the reply says why, if no mission
  // has that ID or its subtrees do not expand.
  std::optional<Draft> draft(std::uint32_t wanted, msg::ReplyHeader& refusal) const;

 private:
  // The ID of a revision, given at its first use.
  std::uint32_t library_id(const Revision& tree);
  void show(msg::SavedTree& listed, const Revision& tree);
  // Every saved tree as it is shown now, by key: for what a change is about to delete.
  std::map<std::string, msg::SavedTree> known();
  // The keys of the revisions whose loss would lose what flies, or an edit.
  [[nodiscard]] std::set<std::string> held(std::uint32_t flying) const;
  // By the type of each node of a draft: the tree that has those edits.
  [[nodiscard]] std::multimap<std::string, Revision> edits_use() const;
  // The missions that have edits, as a person names them.
  [[nodiscard]] std::string edited() const;
  std::string apply(Draft& next, const msg::EditOp& change, Room& room,
                    msg::EditTreeReply& reply) const;

  struct Saved {
    Revision tree;
    // The last revision an edit gave its draft. It outlives the draft, so a client that read a
    // dropped one cannot edit another under the same number.
    std::uint32_t last = 1;
  };
  const Registry* registry_;
  MissionLibrary* library_;
  Nodes nodes_;
  std::vector<Saved> saved_;                  // by library ID - 1
  std::map<std::string, std::uint32_t> ids_;  // the library ID of a revision, by its key
  Arguments started_;                         // of the mission that started last
  std::map<std::uint32_t, Draft> drafts_;     // by library ID: at most kMaxEditedFlying
};

}  // namespace poseidon::api
