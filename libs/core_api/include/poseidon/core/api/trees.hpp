#pragma once

#include <cstddef>
#include <cstdint>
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
  TreeDef whole;  // as the Core starts it: expanded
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
    Tree tree;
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
  // Makes it the draft of that mission.
  void keep(std::uint32_t library_id, Draft draft);

  // The draft of the mission with that library ID. Nothing, and the reply says why, if no mission
  // has that ID or its subtrees do not expand.
  std::optional<Draft> draft(std::uint32_t wanted, msg::ReplyHeader& refusal) const;
  // The key of the revision that flies when that draft of that mission does. One with edits is on
  // disk then, for a restart. Throws if it cannot be.
  std::string revision(std::uint32_t library_id, const Draft& draft);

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
  std::map<std::uint32_t, Draft> drafts_;     // by library ID: at most kMaxEditedFlying
};

}  // namespace poseidon::api
