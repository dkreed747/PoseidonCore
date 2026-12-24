#pragma once

#include <expected>
#include <optional>
#include <string>

#include "poseidon/core/engine/tree.hpp"
#include "poseidon/core/library.hpp"
#include "poseidon/node.hpp"
#include "poseidon/registry.hpp"
#include "poseidon/triton/v1/triton.pb.h"
#include "poseidon/value.hpp"

namespace poseidon::api {
namespace msg = triton::v1;

void show(msg::PortSpec& sent, const Port& port);
msg::NodeStatus shown(std::optional<Status> status);

// Reads and shows the nodes of a mission on the wire. A literal there carries no field names, so
// it is read by the type of its port, on a node type or a saved subtree.
class Nodes {
 public:
  // Both must outlive this.
  Nodes(const Registry& registry, const MissionLibrary& library)
      : registry_{&registry}, library_{&library} {}
  // A binding from the wire, or why its literal is not of the shape the port takes. A literal that
  // fits is held as the port holds it, with every field, which is how its size counts. A literal
  // for a port that no node has cannot be read. It is held as nothing, and the compiler says
  // what is wrong: no such port, or no such node type.
  [[nodiscard]] std::expected<Binding, std::string> read(const std::string& node,
                                                         const msg::PortBinding& sent) const;
  // The same for a value alone. The reason does not name the port.
  [[nodiscard]] std::expected<Value, std::string> read(const std::string& node,
                                                       const std::string& port,
                                                       const msg::Value& sent) const;
  // A node and all below it. A request's node has no path yet, whatever it says.
  [[nodiscard]] std::expected<NodeDef, std::string> read(const msg::NodeDefinition& sent) const;
  // A literal is sent as its port's type holds it: every field, in order. One that does not fit,
  // which the compiler has refused or will, is sent as the text a file would hold, and one for a
  // port no node has as nothing. `inside` is the path of the use it is in, and a `/`, if any.
  void show(msg::NodeDefinition& sent, const NodeDef& node, const std::string& inside = "") const;
  // A literal of that port, sent the same way.
  void show(msg::Value& sent, const std::string& node, const std::string& port,
            const Value& value) const;

 private:
  // The type of a port of a node type or a saved subtree, or null if there is no such port.
  [[nodiscard]] const Type* type(const std::string& node, const std::string& port) const;

  const Registry* registry_;
  const MissionLibrary* library_;
};

}  // namespace poseidon::api
