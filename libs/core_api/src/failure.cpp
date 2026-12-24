#include "poseidon/core/api/failure.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/core/api/nodes.hpp"
#include "poseidon/core/api/reply.hpp"
#include "poseidon/core/api/values.hpp"
#include "poseidon/core/engine/blackboard.hpp"
#include "poseidon/triton/values.hpp"

namespace poseidon::api {
namespace {

msg::KeyRole role_of(const Slot& key) {
  if (key.key.name.starts_with(kPeer)) {
    return msg::KEY_ROLE_PEER;
  }
  switch (key.role) {
    case Slot::Role::Private:
      return msg::KEY_ROLE_MISSION;
    case Slot::Role::Telemetry:
      return msg::KEY_ROLE_TELEMETRY;
    case Slot::Role::Command:
      return msg::KEY_ROLE_COMMAND;
  }
  std::unreachable();
}

// NOLINTNEXTLINE(misc-no-recursion)
void show_node(msg::NodeDefinition& sent, const Tree& tree, std::size_t index,
               const Blackboard& board) {
  const Tree::Node& node = tree.nodes.at(index);
  sent.set_path(node.path);
  sent.set_type(node.type);
  for (const auto& [port, bound] : std::views::zip(node.manifest->ports, node.ports)) {
    if (std::holds_alternative<Unbound>(bound)) {
      continue;
    }
    msg::PortBinding& binding = *sent.add_ports();
    binding.set_port(port.name);
    if (const auto* literal = std::get_if<Stored>(&bound)) {
      triton::to_wire(literal->value(), port.type, *binding.mutable_literal());
    } else if (const auto* slot = std::get_if<std::size_t>(&bound)) {
      binding.set_key(board.slot(*slot).key.name);
    } else if (const auto* peer = std::get_if<PeerKey>(&bound)) {
      binding.set_key(peer->name());
    }
  }
  for (const std::size_t child : node.children) {
    show_node(*sent.add_children(), tree, child, board);
  }
}

class Teller {
 public:
  Teller(msg::GetFailureReply& reply, const FailureRecord& record, const Registry& registry,
         std::size_t room)
      : reply_{&reply},
        registry_{&registry},
        room_{room},
        failed_at_{record.ticks.back().now},
        replay_{record.before_first_tick} {}

  void skip(const FailureRecord::Tick& tick) { replay_.apply(tick.events); }

  void tell(const FailureRecord::Tick& tick) {
    msg::RecordedTick& sent = *reply_->add_ticks();
    const bool first = reply_->ticks_size() == 1;
    sent.set_before_failure_ms(
        static_cast<std::uint64_t>(std::llround((failed_at_ - tick.now) * 1000)));
    if (first) {
      find_what_keeps_its_status(tick.events);
    }
    const std::shared_ptr<const Tree> tree_before = replay_.tree();
    std::vector<bool> visited;
    untold_ = every_key();
    for (const Event& event : tick.events) {
      const auto* changed = std::get_if<StatusChanged>(&event);
      const auto* fault = std::get_if<Fault>(&event);
      if (changed != nullptr || fault != nullptr) {
        tell_values(sent, tick.now);
      }
      replay_.apply(event);
      if (changed != nullptr) {
        tell_status(sent, status_of(replay_, changed->node));
      } else if (fault != nullptr) {
        msg::FaultRaised& raised = *sent.add_changes()->mutable_fault();
        raised.set_description(as_utf8(fault->what));
        raised.set_node(fault->node ? replay_.tree()->nodes.at(*fault->node).path : "");
        spend(raised.ByteSizeLong());
      } else if (const auto* written = std::get_if<KeyWritten>(&event)) {
        untold_.insert(written->key);
      } else if (const auto* cleared = std::get_if<KeyCleared>(&event)) {
        untold_.insert(cleared->key);
      } else if (const auto* reached = std::get_if<Visited>(&event)) {
        visited = reached->by_node;
      } else {
        untold_ = every_key();
      }
    }
    tell_values(sent, tick.now);
    const Tree& tree = *replay_.tree();
    if (first || replay_.tree() != tree_before) {
      Blackboard board{*registry_};
      board.open(*tree.keys);
      show_node(*sent.mutable_root(), tree, 0, board);
      spend(sent.root().ByteSizeLong());
    }
    visited.resize(tree.nodes.size());
    if (sent.has_root() || visited != visited_) {
      sent.set_visited(packed(visited));
      visited_ = std::move(visited);
    }
  }

  [[nodiscard]] bool fits() const { return fits_; }
  [[nodiscard]] const std::string& mission() const { return replay_.tree()->name; }

 private:
  struct Told {
    const Stored* value = nullptr;
    double written = 0;
    bool operator==(const Told&) const = default;
  };

  void spend(std::size_t bytes) {
    fits_ = fits_ && bytes <= room_;
    room_ -= std::min(bytes, room_);
  }

  void tell_status(msg::RecordedTick& sent, msg::NodeStatusChanged status) {
    spend(status.ByteSizeLong());
    *sent.add_changes()->mutable_node() = std::move(status);
  }

  static msg::NodeStatusChanged status_of(const Replay& replay, std::size_t node) {
    msg::NodeStatusChanged status;
    status.set_node(replay.tree()->nodes.at(node).path);
    status.set_status(shown(replay.status_by_node().at(node)));
    return status;
  }

  void find_what_keeps_its_status(const std::vector<Event>& events) {
    Replay after = replay_;
    std::set<std::string> changes;
    for (const Event& event : events) {
      after.apply(event);
      if (const auto* changed = std::get_if<StatusChanged>(&event)) {
        changes.insert(after.tree()->nodes.at(changed->node).path);
      }
    }
    for (std::size_t node = 0; node < after.status_by_node().size(); ++node) {
      if (after.status_by_node()[node] && !changes.contains(after.tree()->nodes[node].path)) {
        kept_.push_back(status_of(after, node));
      }
    }
  }

  [[nodiscard]] std::set<std::string> every_key() const {
    return std::views::keys(replay_.keys()) | std::ranges::to<std::set>();
  }

  static std::string packed(const std::vector<bool>& bits) {
    std::string bytes((bits.size() + 7) / 8, '\0');
    for (std::size_t bit = 0; bit < bits.size(); ++bit) {
      if (bits[bit]) {
        bytes[bit / 8] =
            static_cast<char>(static_cast<unsigned char>(bytes[bit / 8]) | (1U << (bit % 8)));
      }
    }
    return bytes;
  }

  void tell_values(msg::RecordedTick& sent, double now) {
    for (const std::string& name : std::exchange(untold_, {})) {
      const auto found = replay_.keys().find(name);
      if (found == replay_.keys().end()) {
        continue;
      }
      const Slot& key = found->second;
      const Reading held = key.read(now);
      const Told holds{.value = held.stored, .written = key.written};
      const auto [told, first] = told_.try_emplace(name, holds);
      if (first) {
        msg::KeySpec& spec = *reply_->add_keys();
        show(spec, key.key, role_of(key));
        spend(spec.ByteSizeLong());
      } else if (told->second == holds) {
        continue;
      }
      told->second = holds;
      const Latest latest{.in_force = held.stored != nullptr ? key.value : nullptr,
                          .age = held.age};
      msg::KeyValue& value = *sent.add_changes()->mutable_value();
      fits_ = show(value, key.key, latest, room_) && fits_;
      spend(value.ByteSizeLong());
    }
    for (msg::NodeStatusChanged& status : std::exchange(kept_, {})) {
      tell_status(sent, std::move(status));
    }
  }

  msg::GetFailureReply* reply_;
  const Registry* registry_;
  std::size_t room_;
  bool fits_ = true;
  double failed_at_;
  Replay replay_;
  std::vector<bool> visited_;
  std::map<std::string, Told, std::less<>> told_;
  std::set<std::string> untold_;
  std::vector<msg::NodeStatusChanged> kept_;
};

}  // namespace

bool show(msg::GetFailureReply& reply, const Failure& failure, std::size_t last_ticks,
          const Registry& registry, std::size_t room) {
  const FailureRecord& record = *failure.record;
  const std::size_t kept = record.ticks.size();
  const std::size_t skipped = last_ticks == 0 ? 0 : kept - std::min(kept, last_ticks);
  Teller teller{reply, record, registry, room};
  for (std::size_t place = 0; place < kept; ++place) {
    if (place < skipped) {
      teller.skip(record.ticks[place]);
      continue;
    }
    teller.tell(record.ticks[place]);
    if (!teller.fits()) {
      return false;
    }
  }
  reply.set_mission(teller.mission());
  reply.set_library_id(failure.library_id);
  reply.set_revision(failure.revision);
  reply.set_failed_at_ns(failure.at.time_since_epoch().count());
  return reply.ByteSizeLong() <= room;
}

}  // namespace poseidon::api
