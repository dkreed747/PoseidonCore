#include "poseidon/core/api/catalog.hpp"

#include <array>
#include <chrono>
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
constexpr std::uint32_t kSchemaRevision = 8;  // 8: kind in catalog/identity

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

std::invalid_argument misnamed_core(const std::string& setting) {
  return std::invalid_argument{"the Core's " + setting +
                               " must be 1 to 64 letters, digits, '_' and '-'"};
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
  // A string that is not UTF-8 would hide the Core from every client, and a slow link has no room
  // for a long one.
  if (!is_name(identity.name)) {
    throw misnamed_core("name");
  }
  if (!identity.kind.empty() && !is_name(identity.kind)) {
    throw misnamed_core("kind");
  }
  whoami_.set_participant_id(uuid_bytes(identity.id));
  whoami_.set_participant_name(identity.name);
  whoami_.set_kind(identity.kind);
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
