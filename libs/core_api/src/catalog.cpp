#include "poseidon/core/api/catalog.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <regex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "poseidon/triton/values.hpp"
#include "poseidon/version.hpp"

namespace poseidon::api {
namespace {
constexpr std::size_t kMaxName = 64;          // bytes
constexpr std::uint32_t kSchemaRevision = 7;  // 7: node statuses in execution/state

// The 16 bytes of a UUID written as text.
std::string uuid_bytes(const std::string& text) {
  if (!std::regex_match(text, std::regex{"[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}"})) {
    throw std::invalid_argument("the Core's id is not a lowercase UUID: '" + text + "'");
  }
  std::string bytes;
  for (std::size_t at = 0; at < text.size(); at += 2) {
    at += text[at] == '-' ? 1 : 0;
    bytes.push_back(static_cast<char>(std::stoi(text.substr(at, 2), nullptr, 16)));
  }
  return bytes;
}

// Whether every client can read this name and print it on one line. Protobuf's own reader is asked
// about the encoding: it refuses a reply with a string that is not UTF-8, so no client would find
// this Core, not even to stop it.
bool readable(const std::string& name) {
  const auto control = [](unsigned char byte) { return byte < 0x20 || byte == 0x7f; };
  msg::GetIdentityReply reply;
  reply.set_participant_name(name);
  return !name.empty() && name.size() <= kMaxName && std::ranges::none_of(name, control) &&
         reply.ParseFromString(reply.SerializeAsString());
}

void describe(msg::NodeManifest& node, const std::string& type, msg::NodeKind kind,
              const std::vector<Port>& ports) {
  node.set_type(type);
  node.set_kind(kind);
  for (const Port& port : ports) {
    msg::PortSpec& spec = *node.add_ports();
    spec.set_name(port.name);
    spec.set_direction(port.direction == Port::Direction::In ? msg::PORT_DIRECTION_INPUT
                                                             : msg::PORT_DIRECTION_OUTPUT);
    spec.set_description(port.description);
    triton::to_wire(port.type, *spec.mutable_type());
  }
}
}  // namespace

Catalog::Catalog(const Registry& registry, const MissionLibrary& library, const Identity& identity)
    : registry_{&registry}, library_{&library} {
  if (!readable(identity.name)) {
    throw std::invalid_argument("the Core's name must be UTF-8 text of 1 to " +
                                std::to_string(kMaxName) + " bytes, without control characters");
  }
  whoami_.set_participant_id(uuid_bytes(identity.id));
  whoami_.set_participant_name(identity.name);
  whoami_.set_core_version(std::string{version()});
  whoami_.set_schema_revision(kSchemaRevision);
  whoami_.set_forge_abi_version(kForgeAbi);
  whoami_.set_type_table_hash(type_hash(registry.types()));
  // The time of the start counts up across restarts, and needs no file to remember it.
  whoami_.set_boot(
      static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::seconds>(
                                     std::chrono::system_clock::now().time_since_epoch())
                                     .count()));
}

void Catalog::identity(const msg::GetIdentityRequest& /*request*/,
                       msg::GetIdentityReply& reply) const {
  reply = whoami_;
}

void Catalog::nodes(const msg::ListNodesRequest& /*request*/, msg::ListNodesReply& reply) const {
  static constexpr std::array kKinds{msg::NODE_KIND_ACTION, msg::NODE_KIND_CONDITION,
                                     msg::NODE_KIND_DECORATOR,
                                     msg::NODE_KIND_COMPOSITE};  // in the order of Kind
  for (const NodeManifest& node : registry_->nodes()) {
    msg::NodeManifest& listed = *reply.add_nodes();
    describe(listed, node.name, kKinds.at(std::to_underlying(node.kind)), node.ports);
    listed.set_description(node.description);
  }
  for (const auto& [name, tree] : library_->newest()) {
    if (tree->interface) {
      describe(*reply.add_nodes(), name, msg::NODE_KIND_SUBTREE, *tree->interface);
    }
  }
}

void Catalog::types(const msg::ListTypesRequest& /*request*/, msg::ListTypesReply& reply) const {
  for (const auto& entry : registry_->types()) {
    triton::to_wire(entry.second, *reply.add_types());
  }
  reply.set_type_table_hash(whoami_.type_table_hash());
}

}  // namespace poseidon::api
