#include "poseidon/core/yaml.hpp"

#include <yaml-cpp/yaml.h>

#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>
#include <variant>

namespace poseidon {
namespace {

constexpr int kFormat = 1;
constexpr std::size_t kMaxText = 1U << 20U;  // bytes
constexpr std::size_t kMaxValues = 100 * kMaxNodes;

// What reading one text may cost. Every value read is spent from it, so a small file whose
// aliases repeat it many times over is refused instead of read for minutes.
struct Budget {
  std::size_t left = kMaxValues;
  void spend(std::size_t values) {
    if (values > left) {
      throw std::length_error(std::format("the file has more than {} values", kMaxValues));
    }
    left -= values;
  }
};

// The text's one document. A second one would be dropped without a word, so it is an error.
YAML::Node document(std::string_view text) {
  if (text.size() > kMaxText) {
    throw std::length_error(std::format("the file is larger than {} bytes", kMaxText));
  }
  std::vector<YAML::Node> all = YAML::LoadAll(std::string{text});
  if (all.size() > 1) {
    throw YAML::Exception(all[1].Mark(), "a second document: one file is one tree");
  }
  return all.empty() ? YAML::Node{} : all.front();
}

template <class... Fn>
struct Overloaded : Fn... {
  using Fn::operator()...;
};

// The shortest text that reads back as the same float, and never as an int.
void emit(YAML::Emitter& out, double number) {
  if (!std::isfinite(number)) {
    out << number;  // .inf, -.inf, .nan
    return;
  }
  const std::string text = std::format("{}", number);
  out << (text.find_first_of(".e") == std::string::npos ? text + ".0" : text);
}

// A literal. A struct is a map, an enum its symbol, and an id, a time and a duration their text.
void emit(YAML::Emitter& out, const Value& value) {
  std::visit(
      Overloaded{
          [&out](std::monostate /*nothing*/) { out << YAML::Null; },
          [&out](bool flag) { out << flag; },
          [&out](std::int64_t whole) { out << whole; },
          [&out](double number) { emit(out, number); },
          [&out](const std::string& text) {
            out << YAML::DoubleQuoted << (text.starts_with('$') ? "$" + text : text);
          },
          [&out](const List& list) {
            out << YAML::Flow << YAML::BeginSeq;
            for (const Value& item : list) {
              emit(out, item);
            }
            out << YAML::EndSeq;
          },
          [&out](const Record& record) {
            out << YAML::Flow << YAML::BeginMap;
            for (const Field& field : record) {
              out << YAML::Key << field.name << YAML::Value;
              emit(out, field.value);
            }
            out << YAML::EndMap;
          },
          [&](const auto& /*id_time_or_duration*/) { out << YAML::DoubleQuoted << to_text(value); },
      },
      static_cast<const detail::Shapes&>(value));
}

void emit(YAML::Emitter& out, const Binding& binding) {
  std::visit(Overloaded{
                 [&out](Unbound /*unbound*/) { out << YAML::Null; },
                 [&out](const Ref& ref) { out << "$" + ref.key; },
                 [&out](const Value& value) { emit(out, value); },
             },
             binding);
}

void emit(YAML::Emitter& out, const Port& port) {
  out << YAML::Key << port.name << YAML::Value << YAML::Flow << YAML::BeginMap;
  out << YAML::Key << "type" << YAML::Value << type_name(port.type);
  if (!port.description.empty()) {
    out << YAML::Key << "description" << YAML::Value << YAML::DoubleQuoted << port.description;
  }
  if (std::holds_alternative<Value>(port.fallback)) {
    out << YAML::Key << "default" << YAML::Value;
    emit(out, port.fallback);
  }
  out << YAML::EndMap;
}

void emit(YAML::Emitter& out, const NodeDef& node) {
  out << YAML::BeginMap << YAML::Key << "type" << YAML::Value << node.type;
  if (!node.ports.empty()) {
    out << YAML::Key << "ports" << YAML::Value << YAML::Flow << YAML::BeginMap;
    for (const auto& [name, binding] : node.ports) {
      out << YAML::Key << name << YAML::Value;
      emit(out, binding);
    }
    out << YAML::EndMap;
  }
  if (!node.children.empty()) {
    out << YAML::Key << "children" << YAML::Value << YAML::BeginSeq;
    for (const NodeDef& child : node.children) {
      emit(out, child);
    }
    out << YAML::EndSeq;
  }
  out << YAML::EndMap;
}

// A literal as written, before any type is known: `~` is nothing, a list is a list, a map is a
// struct's fields by name. The port's type then reads an int as a float, a string as an enum's
// symbol, an id, a time or a duration, and fills the fields a map leaves out. Nothing comes back
// for what is no literal: a map whose key is not a word, or a `$key` inside a list or a map.
std::optional<Value> literal(const YAML::Node& yaml, Budget& budget, std::size_t depth = 1);

// A plain scalar is the first of bool, int, float and string that reads it. A quoted one is a
// string.
std::optional<Value> scalar(const YAML::Node& yaml) {
  const std::string& text = yaml.Scalar();
  if (text.starts_with('$')) {
    return text.starts_with("$$") ? std::optional{Value{text.substr(1)}} : std::nullopt;
  }
  if (yaml.Tag() == "!") {  // yaml-cpp's mark for a quoted scalar
    return Value{text};
  }
  if (text == "true" || text == "false") {
    return Value{text == "true"};
  }
  if (std::int64_t whole = 0; YAML::convert<std::int64_t>::decode(yaml, whole)) {
    return Value{whole};
  }
  if (double number = 0; YAML::convert<double>::decode(yaml, number)) {
    return Value{number};
  }
  return Value{text};
}
std::optional<Value> items(const YAML::Node& yaml, Budget& budget, std::size_t depth) {
  List list;
  for (const YAML::Node& item : yaml) {
    std::optional<Value> value = literal(item, budget, depth);
    if (!value) {
      return std::nullopt;
    }
    list.push_back(*std::move(value));
  }
  return list;
}
std::optional<Value> fields(const YAML::Node& yaml, Budget& budget, std::size_t depth) {
  Record record;
  for (const auto& entry : yaml) {
    std::optional<Value> value = literal(entry.second, budget, depth);
    if (!value || !entry.first.IsScalar()) {
      return std::nullopt;
    }
    record.push_back({.name = entry.first.Scalar(), .value = *std::move(value)});
  }
  return record;
}
std::optional<Value> literal(const YAML::Node& yaml, Budget& budget, std::size_t depth) {
  if (depth > kMaxDepth) {  // an alias can name its own parent
    throw std::length_error(std::format("a value is more than {} deep", kMaxDepth));
  }
  if (yaml.IsNull()) {
    return Value{};
  }
  if (yaml.IsScalar()) {
    return scalar(yaml);
  }
  budget.spend(yaml.size());
  return yaml.IsMap() ? fields(yaml, budget, depth + 1) : items(yaml, budget, depth + 1);
}

// What a port's YAML means: `~` leaves it unbound, `$key` binds it to a key, anything else is a
// literal. Nothing comes back if it is none of them.
std::optional<Binding> read(const YAML::Node& yaml, Budget& budget) {
  if (yaml.IsNull()) {
    return Unbound{};
  }
  if (yaml.IsScalar() && yaml.Scalar().starts_with('$') && !yaml.Scalar().starts_with("$$")) {
    return Ref{yaml.Scalar().substr(1)};
  }
  return literal(yaml, budget);
}

constexpr std::string_view kTypes =
    "bool, int, float, string, id, time, duration, optional<T>, list<T>, or a struct or enum that "
    "a plugin declares";
constexpr std::string_view kNoValue =
    "is not a value or a $key. Inside a list or a map, a string that starts with $ is written $$";

class Parser {
 public:
  explicit Parser(const TypeTable& types) : types_{&types} {}

  std::expected<TreeDef, std::vector<std::string>> parse(std::string_view text) {
    TreeDef def;
    try {
      def = file(document(text));
    } catch (const std::exception& error) {
      errors_.emplace_back(error.what());  // a syntax error, with its line, or a limit
    }
    if (errors_.empty()) {
      return def;
    }
    return std::unexpected{std::move(errors_)};
  }

 private:
  void fail(const YAML::Node& yaml, const std::string& what) {
    const int line = yaml.Mark().line + 1;  // 0 for an empty file
    errors_.push_back(line > 0 ? std::format("line {}: {}", line, what) : what);
  }

  // Calls visit(field, value) for each entry of a map. YAML lets a field repeat. A tree does not.
  void each(const YAML::Node& yaml, const std::string& what, const auto& visit) {
    if (!yaml.IsMap()) {
      fail(yaml, what + "is not a map");
      return;
    }
    budget_.spend(yaml.size());
    std::set<std::string, std::less<>> seen;
    for (const auto& entry : yaml) {
      const auto field = entry.first.as<std::string>("");
      if (seen.insert(field).second) {
        visit(field, entry.second);
      } else {
        fail(entry.second, std::format("{}has '{}' twice", what, field));
      }
    }
  }

  TreeDef file(const YAML::Node& yaml) {
    TreeDef def;
    std::vector<Port> ports;
    bool subtree = false;
    const std::string where = "the file ";
    each(yaml, where, [&](const std::string& field, const YAML::Node& value) {
      if (field == "poseidon") {
        if (value.as<int>(0) != kFormat) {
          fail(value, std::format("{}is not format {}, the one this Core reads", where, kFormat));
        }
      } else if (field == "tree" && value.IsScalar()) {
        def.name = value.Scalar();
      } else if (field == "kind" && value.IsScalar() &&
                 (value.Scalar() == "subtree" || value.Scalar() == "mission")) {
        subtree = value.Scalar() == "subtree";
      } else if (field == "interface") {
        ports = interface(value);
      } else if (field == "blackboard") {
        each(value, "blackboard ", [&](const std::string& key, const YAML::Node& type) {
          if (const auto known = type_from_name(type.as<std::string>(""), *types_)) {
            def.keys.emplace(key, *known);
          } else {
            fail(type, std::format("key '{}' needs a type: {}", key, kTypes));
          }
        });
      } else if (field == "root") {
        def.root = node(value);
      } else {
        fail(value, where + "has a bad field '" + field + "'");
      }
    });
    for (const char* field : {"poseidon", "tree", "root"}) {
      if (yaml.IsMap() && !yaml[field]) {
        fail(yaml, where + "has no '" + field + "'");
      }
    }
    if (subtree) {
      def.interface = std::move(ports);
    } else if (!ports.empty()) {
      fail(yaml, where + "has an interface, which takes 'kind: subtree'");
    }
    return def;
  }

  // A subtree's ports, inputs first.
  std::vector<Port> interface(const YAML::Node& yaml) {
    std::vector<Port> ports;
    each(yaml, "interface ", [&](const std::string& side, const YAML::Node& listed) {
      if (side != "inputs" && side != "outputs") {
        fail(listed, "interface has a bad field '" + side + "'");
        return;
      }
      each(listed, side + " ", [&](const std::string& name, const YAML::Node& spec) {
        if (std::ranges::contains(ports, name, &Port::name)) {
          fail(spec, "port '" + name + "' is both an input and an output");
        } else if (auto made = port(side == "inputs", name, spec)) {
          ports.push_back(*std::move(made));
        }
      });
    });
    std::ranges::stable_sort(ports, {}, &Port::direction);
    return ports;
  }

  // One port of a subtree: a type name, or a map of `type`, `description` and, for an input, a
  // literal `default`.
  std::optional<Port> port(bool input, const std::string& name, const YAML::Node& spec) {
    const std::string where = "port '" + name + "' ";
    Port port = input ? in(name, Type::Bool, "") : out(name, Type::Bool, "");
    std::optional<Type> type =
        spec.IsScalar() ? type_from_name(spec.Scalar(), *types_) : std::nullopt;
    if (spec.IsMap()) {
      each(spec, where, [&](const std::string& field, const YAML::Node& value) {
        const std::optional<Binding> literal = read(value, budget_);
        if (field == "type") {
          type = type_from_name(value.as<std::string>(""), *types_);
        } else if (field == "description" && value.IsScalar()) {
          port.description = value.Scalar();
        } else if (field == "default" && input && literal &&
                   std::holds_alternative<Value>(*literal)) {
          port.fallback = *literal;
        } else {
          fail(value, where + "has a bad field '" + field + "'");
        }
      });
    }
    if (!type) {
      fail(spec, std::format("{}needs a type: {}", where, kTypes));
      return std::nullopt;
    }
    port.type = *type;
    if (const auto* fallback = std::get_if<Value>(&port.fallback)) {
      const auto typed = coerce(*fallback, *type);
      if (!typed) {
        fail(spec, where + "default " + typed.error());
        return std::nullopt;
      }
      port.fallback = *typed;
    }
    return port;
  }

  // An alias can name its own parent, so the depth is counted too.
  NodeDef node(const YAML::Node& yaml, std::size_t depth = 1) {
    NodeDef def;
    def.type = yaml.IsMap() ? yaml["type"].as<std::string>("") : "";
    if (count_ == kMaxNodes || depth > kMaxDepth) {
      throw std::length_error(std::format(
          "the file has more than {} nodes, or is more than {} deep", kMaxNodes, kMaxDepth));
    }
    const std::string where = std::format("node {} ({}): ", count_++, def.type);
    each(yaml, where, [&](const std::string& field, const YAML::Node& value) {
      if (field == "ports") {
        each(value, where + "ports ", [&](const std::string& port, const YAML::Node& bound) {
          if (auto binding = read(bound, budget_)) {
            def.ports.emplace(port, *std::move(binding));
          } else {
            fail(bound, std::format("{}port '{}' {}", where, port, kNoValue));
          }
        });
      } else if (field == "children" && value.IsSequence()) {
        for (const YAML::Node& child : value) {
          def.children.push_back(node(child, depth + 1));
        }
      } else if (field != "type" || def.type.empty()) {
        fail(value, where + "has a bad field '" + field + "'");
      }
    });
    if (yaml.IsMap() && !yaml["type"]) {
      fail(yaml, where + "has no 'type'");
    }
    return def;
  }

  const TypeTable* types_;
  std::vector<std::string> errors_;
  Budget budget_;
  std::size_t count_ = 0;  // nodes seen, so each gets the id the compiler will give it
};

}  // namespace

std::expected<TreeDef, std::vector<std::string>> from_yaml(std::string_view text,
                                                           const TypeTable& types) {
  return Parser{types}.parse(text);
}

std::expected<IoSettings, std::vector<std::string>> io_settings_from_yaml(std::string_view text) {
  IoSettings all;
  std::vector<std::string> errors;
  const auto fail = [&errors](const YAML::Node& yaml, const std::string& what) {
    errors.push_back(std::format("line {}: {}", yaml.Mark().line + 1, what));
  };
  try {
    Budget budget;
    const YAML::Node file = document(text);
    if (!file.IsMap()) {
      return std::unexpected{std::vector<std::string>{"the file is not a map of Io names"}};
    }
    for (const auto& platform : file) {
      const auto name = platform.first.as<std::string>("");
      Settings& settings = all[name];
      if (!platform.second.IsMap()) {
        fail(platform.second, "'" + name + "' is not a map of settings");
        continue;
      }
      for (const auto& entry : platform.second) {
        const auto setting = entry.first.as<std::string>("");
        const std::optional<Binding> value = read(entry.second, budget);
        if (value && std::holds_alternative<Value>(*value)) {
          settings.emplace(setting, std::get<Value>(*value));
        } else {
          fail(entry.second, std::format("{} setting '{}' is not a value", name, setting));
        }
      }
    }
  } catch (const std::exception& error) {
    errors.emplace_back(error.what());
  }
  if (errors.empty()) {
    return all;
  }
  return std::unexpected{std::move(errors)};
}

std::string to_yaml(const TreeDef& def) {
  YAML::Emitter out;
  out << YAML::BeginMap << YAML::Key << "poseidon" << YAML::Value << kFormat;
  out << YAML::Key << "tree" << YAML::Value << def.name;
  if (def.interface) {
    out << YAML::Key << "kind" << YAML::Value << "subtree";
    out << YAML::Key << "interface" << YAML::Value << YAML::BeginMap;
    for (const Port::Direction side : {Port::Direction::In, Port::Direction::Out}) {
      out << YAML::Key << (side == Port::Direction::In ? "inputs" : "outputs");
      out << YAML::Value << YAML::BeginMap;
      for (const Port& port : *def.interface) {
        if (port.direction == side) {
          emit(out, port);
        }
      }
      out << YAML::EndMap;
    }
    out << YAML::EndMap;
  }
  if (!def.keys.empty()) {
    out << YAML::Key << "blackboard" << YAML::Value << YAML::BeginMap;
    for (const auto& [name, type] : def.keys) {
      out << YAML::Key << name << YAML::Value << type_name(type);
    }
    out << YAML::EndMap;
  }
  out << YAML::Key << "root" << YAML::Value;
  emit(out, def.root);
  out << YAML::EndMap;
  return std::string{out.c_str()} + "\n";
}

}  // namespace poseidon
