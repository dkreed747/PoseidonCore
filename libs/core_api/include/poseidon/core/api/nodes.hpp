#pragma once

#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <utility>

#include "poseidon/core/engine/tree.hpp"
#include "poseidon/node.hpp"
#include "poseidon/registry.hpp"
#include "poseidon/triton/v1/triton.pb.h"
#include "poseidon/value.hpp"

namespace poseidon::api {
namespace msg = triton::v1;

void show(msg::PortSpec& sent, const Port& port);
msg::NodeStatus shown(std::optional<Status> status);

class Nodes {
 public:
  using FindTree = std::function<const TreeDef*(const std::string&)>;
  Nodes(const Registry& registry, FindTree find_tree)
      : registry_{&registry}, find_tree_{std::move(find_tree)} {}
  [[nodiscard]] std::expected<Binding, std::string> read(const std::string& node,
                                                         const msg::PortBinding& sent) const;
  [[nodiscard]] std::expected<Value, std::string> read(const std::string& node,
                                                       const std::string& port,
                                                       const msg::Value& sent) const;
  [[nodiscard]] std::expected<NodeDef, std::string> read(const msg::NodeDefinition& sent) const;
  void show(msg::NodeDefinition& sent, const NodeDef& node, const std::string& inside = "") const;
  void show(msg::Value& sent, const std::string& node, const std::string& port,
            const Value& value) const;

 private:
  [[nodiscard]] const Type* type(const std::string& node, const std::string& port) const;

  const Registry* registry_;
  FindTree find_tree_;
};

}  // namespace poseidon::api
