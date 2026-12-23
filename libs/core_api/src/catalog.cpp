#include "poseidon/core/api/catalog.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <regex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "poseidon/core/api/nodes.hpp"
#include "poseidon/core/api/reply.hpp"
#include "poseidon/core/engine/blackboard.hpp"
#include "poseidon/triton/values.hpp"
#include "poseidon/version.hpp"

namespace poseidon::api {
namespace {
constexpr std::chrono::milliseconds kPatience{500};
constexpr std::size_t kMaxNameBytes = 64;

std::string bytes_of_uuid(const std::string& text) {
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

bool is_one_line_of_utf8(const std::string& name) {
  const auto control = [](unsigned char byte) { return byte < 0x20 || byte == 0x7f; };
  return !name.empty() && name.size() <= kMaxNameBytes && std::ranges::none_of(name, control) &&
         is_utf8(name);
}

void describe(msg::NodeManifest& node, const std::string& type, msg::NodeKind kind,
              const std::vector<Port>& ports) {
  node.set_type(type);
  node.set_kind(kind);
  for (const Port& port : ports) {
    show(*node.add_ports(), port);
  }
}
}  // namespace

Catalog::Catalog(const Registry& registry, const MissionLibrary& library, const Identity& identity)
    : registry_{&registry}, library_{&library} {
  if (!is_one_line_of_utf8(identity.name)) {
    throw std::invalid_argument("the Core's name must be UTF-8 text of 1 to " +
                                std::to_string(kMaxNameBytes) +
                                " bytes, without control characters");
  }
  whoami_.set_participant_id(bytes_of_uuid(identity.id));
  whoami_.set_participant_name(identity.name);
  whoami_.set_core_version(std::string{version()});
  whoami_.set_forge_abi_version(kForgeAbi);
  whoami_.set_type_table_hash(type_hash(registry.types()));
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
  static constexpr std::array kKindsInOrderOfKind{msg::NODE_KIND_ACTION, msg::NODE_KIND_CONDITION,
                                                  msg::NODE_KIND_DECORATOR,
                                                  msg::NODE_KIND_COMPOSITE};
  for (const NodeManifest& node : registry_->nodes()) {
    msg::NodeManifest& listed = *reply.add_nodes();
    describe(listed, node.name, kKindsInOrderOfKind.at(std::to_underlying(node.kind)), node.ports);
    listed.set_description(node.description);
  }
  const auto saved = library_->interfaces(std::chrono::steady_clock::now() + kPatience);
  if (!saved) {
    reply.clear_nodes();
    refuse(*reply.mutable_header(), msg::RESULT_CODE_BUSY,
           "the Core has not read every saved subtree yet: ask again");
    return;
  }
  for (const auto& [name, ports] : *saved) {
    describe(*reply.add_nodes(), name, msg::NODE_KIND_SUBTREE, ports);
  }
}

void Catalog::keys(const msg::ListKeysRequest& /*request*/, msg::ListKeysReply& reply) const {
  for (const DeclaredKey& declared : declared_keys(*registry_)) {
    const Key& key = *declared.key;
    msg::KeySpec& listed = *reply.add_keys();
    listed.set_name(key.name);
    triton::to_wire(key.type, *listed.mutable_type());
    listed.set_role(declared.role == Slot::Role::Command ? msg::KEY_ROLE_COMMAND
                                                         : msg::KEY_ROLE_TELEMETRY);
    listed.set_description(key.description);
    if (const double most = std::ceil(key.max_age_s * 1000); most < 0x1p63) {
      listed.set_max_age_ms(static_cast<std::uint64_t>(most));
    }
    listed.set_shared(key.shared);
  }
}

void Catalog::types(const msg::ListTypesRequest& /*request*/, msg::ListTypesReply& reply) const {
  for (const auto& entry : registry_->types()) {
    triton::to_wire(entry.second, *reply.add_types());
  }
  reply.set_type_table_hash(whoami_.type_table_hash());
}

}  // namespace poseidon::api
