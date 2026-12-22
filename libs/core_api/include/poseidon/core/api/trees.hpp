#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "poseidon/core/api/nodes.hpp"
#include "poseidon/core/engine/tree.hpp"
#include "poseidon/core/library.hpp"
#include "poseidon/registry.hpp"
#include "poseidon/triton/v1/triton.pb.h"

namespace poseidon::api {

// A mission as the Core starts and edits it: its subtrees expanded and every node numbered.
struct Draft {
  TreeDef def;
  std::uint32_t revision = 1;  // counts its edits
  std::uint32_t next_id = 1;
};

// library/* and tree/*: the saved trees, and the draft of each mission that a client has read,
// edited or started since boot. A library ID names one revision until the Core restarts: its place
// in the library's list then, from 1, and the next number for what is saved later.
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
  void get(const msg::GetTreeRequest& request, msg::GetTreeReply& reply);
  // Every op on a copy, then the compiler. Nothing, and the reply is complete, if there is
  // nothing to keep.
  std::optional<Edit> edit(const msg::EditTreeRequest& request, msg::EditTreeReply& reply);
  // Makes it the draft of that mission.
  void keep(std::uint32_t library_id, Draft draft) { drafts_[library_id] = std::move(draft); }

  // The draft of the mission with that library ID, made at its first use. Null, and the reply
  // says why, if no mission has that ID or its subtrees do not expand.
  const Draft* draft(std::uint32_t wanted, msg::ReplyHeader& refusal);

 private:
  // What one edit may still add. What a later op takes away again is not given back.
  struct Room {
    std::size_t nodes = kMaxNodes;
    std::size_t bytes = kMaxSize;  // of port bindings
    // Uses it up. Returns what there is too little of, or nothing.
    std::string take(const NodeDef& added);
    std::string take(std::size_t size);
  };

  // The ID of a revision, given at its first use.
  std::uint32_t library_id(const Revision& tree);
  void show(msg::SavedTree& listed, const Revision& tree);
  [[nodiscard]] std::string inlined(NodeDef& node) const;
  std::string apply(Draft& next, const msg::EditOp& change, Room& room,
                    msg::EditTreeReply& reply) const;

  const Registry* registry_;
  MissionLibrary* library_;
  Nodes nodes_;
  std::vector<Revision> saved_;               // by library ID - 1
  std::map<std::string, std::uint32_t> ids_;  // the library ID of a revision, by its key
  std::map<std::uint32_t, Draft> drafts_;     // by library ID: the missions used since boot
};

}  // namespace poseidon::api
