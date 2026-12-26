#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "poseidon/core/api/flight.hpp"
#include "poseidon/core/api/nodes.hpp"
#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/engine/tree.hpp"
#include "poseidon/core/library.hpp"
#include "poseidon/registry.hpp"
#include "poseidon/triton/v1/triton.pb.h"

namespace poseidon::api {

struct Draft {
  TreeDef def;
  TreeDef whole;
  std::uint32_t revision = 1;
  std::uint32_t last_id = 0;
  std::string hash;
  std::shared_ptr<const Edits> edits = nullptr;
};

struct Room;

inline constexpr std::size_t kMaxEdited = 16;
inline constexpr std::size_t kMaxEditedFlying = 32;

class Trees {
 public:
  struct Edit {
    Draft draft;
    Tree tree;
  };

  Trees(const Registry& registry, MissionLibrary& library, const TreeDef& fallback,
        const Library& hand_written);
  void list(const msg::ListSavedTreesRequest& request, msg::ListSavedTreesReply& reply);
  void file(const msg::GetSavedTreeRequest& request, msg::GetSavedTreeReply& reply) const;
  void check(const msg::CheckTreeRequest& request, msg::CheckTreeReply& reply) const;
  void save(const msg::SaveTreeRequest& request, msg::SaveTreeReply& reply, std::uint32_t flying,
            const std::string& why_no_edit = {});
  void erase(const msg::DeleteTreeRequest& request, msg::DeleteTreeReply& reply,
             std::uint32_t flying);
  void clean(const msg::CleanLibraryRequest& request, msg::CleanLibraryReply& reply, bool flying);
  void get(const msg::GetTreeRequest& request, msg::GetTreeReply& reply) const;
  std::optional<Edit> edit(const msg::EditTreeRequest& request, msg::EditTreeReply& reply,
                           std::uint32_t flying);
  std::optional<Arguments> arguments(const msg::StartMissionRequest& request,
                                     msg::ReplyHeader& refusal) const;
  [[nodiscard]] std::vector<msg::PortValue> show(std::uint32_t library_id,
                                                 const Arguments& arguments) const;
  [[nodiscard]] std::expected<Tree, std::vector<std::string>> fly(const Draft& mission,
                                                                  const Arguments& arguments) const;
  std::expected<std::uint32_t, std::string> take_up(const Mission& left);
  std::expected<Start, std::string> interrupted(
      const std::expected<std::uint32_t, std::string>& left,
      const std::expected<Progress, std::string>& from);
  void started(Arguments arguments) { started_ = std::move(arguments); }
  void keep(std::uint32_t library_id, Draft draft);

  void refuse_during_a_change(const Draft& mission, std::uint32_t library_id,
                              std::uint32_t flying) const;
  std::optional<Draft> draft(std::uint32_t wanted, msg::ReplyHeader& refusal) const;

 private:
  [[nodiscard]] bool drops_edits(std::string_view file, std::uint32_t flying) const;
  void drop(std::uint32_t library_id);
  std::uint32_t library_id(const Revision& tree);
  [[nodiscard]] std::expected<Draft, std::vector<std::string>> as_saved(const Revision& tree) const;
  void show(msg::SavedTree& listed, const Revision& tree);
  [[nodiscard]] std::string edited() const;
  std::string apply(Draft& next, const msg::EditOp& change, Room& room,
                    msg::EditTreeReply& reply) const;

  struct Saved {
    Revision tree;
    std::uint32_t last = 1;
  };
  const Registry* registry_;
  MissionLibrary* library_;
  Nodes nodes_;
  std::vector<Saved> saved_;
  std::map<std::string, std::uint32_t> ids_;
  Arguments started_;
  std::map<std::uint32_t, Draft> drafts_;
  std::optional<msg::TreeDefinition> fallback_;
};

}  // namespace poseidon::api
