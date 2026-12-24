#include "poseidon/core/yaml.hpp"

#include <yaml-cpp/eventhandler.h>
#include <yaml-cpp/yaml.h>

#include <charconv>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <variant>

namespace poseidon {
namespace {

constexpr int kFormat = 1;

struct Budget {
  std::size_t most = kMaxText;
  std::size_t left = most;
  void spend(std::size_t bytes) {
    if (bytes > left) {
      throw std::length_error(std::format(
          "the file, or what is wrong with it, is more than {} bytes with its aliases written out",
          most));
    }
    left -= bytes;
  }
};

class OneDocument final : public YAML::EventHandler {
 public:
  void OnDocumentStart(const YAML::Mark& mark) override {
    if (ended_) {
      throw YAML::Exception(
          mark, "a stray character or a second document after the end: one file is one document");
    }
  }
  void OnDocumentEnd() override { ended_ = true; }
  void OnNull(const YAML::Mark& /*mark*/, YAML::anchor_t /*anchor*/) override {}
  void OnAlias(const YAML::Mark& /*mark*/, YAML::anchor_t /*anchor*/) override {}
  void OnScalar(const YAML::Mark& /*mark*/, const std::string& /*tag*/, YAML::anchor_t /*anchor*/,
                const std::string& /*value*/) override {}
  void OnSequenceStart(const YAML::Mark& /*mark*/, const std::string& /*tag*/,
                       YAML::anchor_t /*anchor*/, YAML::EmitterStyle::value /*style*/) override {}
  void OnSequenceEnd() override {}
  void OnMapStart(const YAML::Mark& /*mark*/, const std::string& /*tag*/, YAML::anchor_t /*anchor*/,
                  YAML::EmitterStyle::value /*style*/) override {}
  void OnMapEnd() override {}

 private:
  bool ended_ = false;
};

YAML::Node document(std::string_view text, std::size_t most = kMaxText) {
  if (text.size() > most) {
    throw std::length_error(std::format("the file is larger than {} bytes", most));
  }
  const std::string file{text};
  std::istringstream stream{file};
  YAML::Parser parser{stream};
  OneDocument only;
  while (parser.HandleNextDocument(only)) {
  }
  return YAML::Load(file);
}

template <class... Fn>
struct Overloaded : Fn... {
  using Fn::operator()...;
};

void emit(YAML::Emitter& out, double number) {
  if (!std::isfinite(number)) {
    out << number;
    return;
  }
  const std::string text = std::format("{}", number);
  out << (text.find_first_of(".e") == std::string::npos ? text + ".0" : text);
}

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
          [&](const Id& /*uuid*/) { out << YAML::DoubleQuoted << to_text(value); },
          [&](const Time& /*rfc3339*/) { out << YAML::DoubleQuoted << to_text(value); },
          [&](const Duration& /*count_and_unit*/) { out << YAML::DoubleQuoted << to_text(value); },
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

void emit(YAML::Emitter& out, const NodeDef& node, const std::string& inside = "") {
  const std::string path = inside + std::to_string(node.id);
  out << YAML::BeginMap << YAML::Key << "type" << YAML::Value << node.type;
  if (node.id != 0) {
    out << YAML::Key << "id" << YAML::Value << path;
  }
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
      emit(out, child, node.subtree ? path + "/" : inside);
    }
    out << YAML::EndSeq;
  }
  out << YAML::EndMap;
}

using Literal = std::expected<Value, std::string>;
Literal literal(const YAML::Node& yaml, Budget& budget, std::size_t depth = 1);

bool is_ref(std::string_view text) { return text.starts_with('$') && !text.starts_with("$$"); }

Value scalar(const YAML::Node& yaml) {
  const std::string text = yaml.Scalar().substr(yaml.Scalar().starts_with('$') ? 1 : 0);
  if (yaml.Tag() == "!") {
    return Value{text};
  }
  if (text == "true" || text == "false") {
    return Value{text == "true"};
  }
  std::string_view digits{text};
  digits.remove_prefix(digits.starts_with('+') && !digits.starts_with("+-") ? 1 : 0);
  const char* const end = std::to_address(digits.end());
  if (std::int64_t whole = 0; std::from_chars(std::to_address(digits.begin()), end, whole) ==
                              std::from_chars_result{.ptr = end, .ec = std::errc{}}) {
    return Value{whole};
  }
  if (double number = 0; YAML::convert<double>::decode(yaml, number)) {
    return Value{number};
  }
  return Value{text};
}
Literal items(const YAML::Node& yaml, Budget& budget, std::size_t depth) {
  List list;
  for (const YAML::Node& item : yaml) {
    budget.spend(item.Scalar().size());
    Literal value = literal(item, budget, depth);
    if (!value) {
      return value;
    }
    list.push_back(*std::move(value));
  }
  return list;
}
Literal fields(const YAML::Node& yaml, Budget& budget, std::size_t depth) {
  Record record;
  for (const auto& entry : yaml) {
    budget.spend(entry.first.Scalar().size() + entry.second.Scalar().size());
    Literal value = literal(entry.second, budget, depth);
    if (!entry.first.IsScalar()) {
      return std::unexpected{"has a field whose name is not a word"};
    }
    if (!value) {
      return value;
    }
    record.push_back({.name = entry.first.Scalar(), .value = *std::move(value)});
  }
  return record;
}
Literal literal(const YAML::Node& yaml, Budget& budget, std::size_t depth) {
  if (depth > kMaxDepth) {
    throw std::length_error(std::format("a value is more than {} deep", kMaxDepth));
  }
  if (yaml.IsNull()) {
    return Value{};
  }
  if (yaml.IsScalar()) {
    if (is_ref(yaml.Scalar())) {
      return std::unexpected{std::format(
          "has {} inside a list or a map. A $key binds a whole port, not a field or an item of "
          "one. A string that starts with $ is written $$",
          yaml.Scalar())};
    }
    return scalar(yaml);
  }
  budget.spend(yaml.size());
  return yaml.IsMap() ? fields(yaml, budget, depth + 1) : items(yaml, budget, depth + 1);
}

std::expected<Binding, std::string> read(const YAML::Node& yaml, Budget& budget) {
  if (yaml.IsNull()) {
    return Unbound{};
  }
  if (yaml.IsScalar() && is_ref(yaml.Scalar())) {
    return Ref{yaml.Scalar().substr(1)};
  }
  Literal value = literal(yaml, budget);
  if (!value) {
    return std::unexpected{std::move(value).error()};
  }
  return *std::move(value);
}

constexpr std::string_view kTypes =
    "bool, int, float, string, id, time, duration, optional<T>, list<T>, or a struct or enum that "
    "a plugin declares";

class Parser {
 public:
  Parser(const TypeTable& types, std::size_t most)
      : types_{&types}, budget_{.most = most}, said_{.most = most} {}

  std::expected<TreeDef, std::vector<std::string>> parse(std::string_view text) {
    TreeDef def;
    try {
      def = file(document(text, budget_.most));
    } catch (const std::exception& error) {
      errors_.emplace_back(error.what());
    }
    if (errors_.empty()) {
      return def;
    }
    return std::unexpected{std::move(errors_)};
  }

 private:
  void fail(const YAML::Node& yaml, const std::string& what) {
    said_.spend(what.size());
    const int line = yaml.Mark().line + 1;
    errors_.push_back(line > 0 ? std::format("line {}: {}", line, what) : what);
  }

  void each(const YAML::Node& yaml, const std::string& what, const auto& visit) {
    each(yaml, what, "", visit);
  }

  void each(const YAML::Node& yaml, const std::string& what, std::string_view kind,
            const auto& visit) {
    if (!yaml.IsMap()) {
      fail(yaml, what + "is not a map");
      return;
    }
    budget_.spend(yaml.size());
    std::set<std::string, std::less<>> seen;
    for (const auto& entry : yaml) {
      budget_.spend(entry.first.Scalar().size() + entry.second.Scalar().size());
      const auto field = entry.first.as<std::string>("");
      if (!kind.empty() && !named(kind, field, entry.first)) {
        continue;
      }
      if (seen.insert(field).second) {
        visit(field, entry.second);
      } else {
        fail(entry.second, std::format("{}has '{}' twice", what, field));
      }
    }
  }

  TreeDef file(const YAML::Node& yaml) {
    TreeDef def;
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
      } else if (field == "role") {
        def.role = role(value);
      } else if (field == "fallback") {
        def.wants_fallback = false;
        if (!value.IsScalar() || value.Scalar() != "none") {
          fail(value, where +
                          "has a bad 'fallback': `none` is all it can say. The platform file names "
                          "the fallback tree");
        }
      } else if (field == "interface") {
        def.interface = interface(value);
      } else if (field == "blackboard") {
        def.keys = keys(value);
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
    if (number(def.root) > kMaxId) {
      fail(yaml["root"], std::format("a node without an id gets the next above the largest, which "
                                     "is past {}. Give it one",
                                     kMaxId));
    }
    return def;
  }

  std::string role(const YAML::Node& yaml) {
    std::string role = yaml.IsScalar() ? yaml.Scalar() : "";
    if (!is_name(role)) {
      fail(yaml, "the file has a bad 'role': it is 1 to 64 letters, digits, '_' and '-'");
    }
    return role;
  }

  bool named(std::string_view kind, const std::string& name, const YAML::Node& where) {
    std::string plain = name;
    std::ranges::replace(plain, '.', '_');
    if (!is_name(plain)) {
      fail(where, "a port or key has a bad name: it is 1 to 64 letters, digits, '_', '-' and '.'");
      return false;
    }
    if (name.starts_with(kPeer)) {
      fail(where, std::format("{} '{}' starts with '{}', which names a key of another robot", kind,
                              name, kPeer));
      return false;
    }
    return true;
  }

  std::map<std::string, Type, std::less<>> keys(const YAML::Node& yaml) {
    std::map<std::string, Type, std::less<>> keys;
    each(yaml, "blackboard ", "key", [&](const std::string& key, const YAML::Node& type) {
      if (const auto known = type_from_name(type.as<std::string>(""), *types_)) {
        keys.emplace(key, *known);
      } else {
        fail(type, std::format("key '{}' {}", key, no_type(type.as<std::string>(""))));
      }
    });
    return keys;
  }

  std::vector<Port> interface(const YAML::Node& yaml) {
    std::vector<Port> ports;
    each(yaml, "interface ", [&](const std::string& side, const YAML::Node& listed) {
      if (side != "inputs" && side != "outputs") {
        fail(listed, "interface has a bad field '" + side + "'");
        return;
      }
      each(listed, side + " ", "port", [&](const std::string& name, const YAML::Node& spec) {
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

  [[nodiscard]] std::string no_type(const std::string& written) const {
    if (written == "vec") {
      return "needs a type: `vec` is now written list<float>";
    }
    std::string declared;
    for (const auto& entry : *types_) {
      declared += (declared.empty() ? ": " : ", ") + entry.first;
    }
    return std::format("needs a type{}: {}{}",
                       written.empty() ? "" : ", which '" + written + "' is not", kTypes, declared);
  }

  std::optional<Port> port(bool input, const std::string& name, const YAML::Node& spec) {
    const std::string where = "port '" + name + "' ";
    Port port = input ? in(name, Type::Bool, "") : out(name, Type::Bool, "");
    std::string named = spec.IsScalar() ? spec.Scalar() : "";
    if (spec.IsMap()) {
      each(spec, where, [&](const std::string& field, const YAML::Node& value) {
        if (field == "type") {
          named = value.as<std::string>("");
        } else if (field == "description" && value.IsScalar()) {
          port.description = value.Scalar();
        } else if (field != "default" || !input) {
          fail(value, where + "has a bad field '" + field + "'");
        } else if (const auto given = read(value, budget_);
                   given && std::holds_alternative<Value>(*given)) {
          port.fallback = *given;
        } else {
          fail(value, where + "default " + (given ? "is not a value" : given.error()));
        }
      });
    }
    const std::optional<Type> type = type_from_name(named, *types_);
    if (!type) {
      fail(spec, where + no_type(named));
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

  std::uint32_t id(const YAML::Node& yaml, const std::string& where) {
    const std::string& digits = yaml.Scalar();
    std::uint32_t given = 0;
    const char* end = std::to_address(digits.end());
    const auto read = std::from_chars(std::to_address(digits.begin()), end, given);
    if (read.ptr != end || read.ec != std::errc{} || given == 0 || given > kMaxId) {
      fail(yaml, std::format("{}its id is not a whole number from 1 to {}", where, kMaxId));
      return 0;
    }
    if (const auto [first, added] = lines_.emplace(given, yaml.Mark().line + 1); !added) {
      fail(yaml, std::format("{}id {} is also on line {}. Leave the id out of the new one", where,
                             given, first->second));
    }
    return given;
  }

  NodeDef node(const YAML::Node& yaml, std::size_t depth = 1) {
    NodeDef def;
    def.type = yaml.IsMap() ? yaml["type"].as<std::string>("") : "";
    if (count_ == kMaxNodes || depth > kMaxDepth) {
      throw std::length_error(std::format(
          "the file has more than {} nodes, or is more than {} deep", kMaxNodes, kMaxDepth));
    }
    if (def.type.size() > kMaxType) {
      throw std::length_error(std::format("a node's type is longer than {} bytes", kMaxType));
    }
    ++count_;
    const std::string where = std::format("node ({}): ", def.type);
    each(yaml, where, [&](const std::string& field, const YAML::Node& value) {
      if (field == "ports") {
        each(value, where + "ports ", [&](const std::string& port, const YAML::Node& bound) {
          if (auto binding = read(bound, budget_)) {
            def.ports.emplace(port, *std::move(binding));
          } else {
            fail(bound, std::format("{}port '{}' {}", where, port, binding.error()));
          }
        });
      } else if (field == "children" && value.IsSequence()) {
        for (const YAML::Node& child : value) {
          def.children.push_back(node(child, depth + 1));
        }
      } else if (field == "id") {
        def.id = id(value, where);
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
  Budget said_;
  std::size_t count_ = 0;
  std::map<std::uint32_t, int> lines_;
};

}  // namespace

std::expected<TreeDef, std::vector<std::string>> from_yaml(std::string_view text,
                                                           const TypeTable& types,
                                                           std::size_t most) {
  return Parser{types, most}.parse(text);
}

std::string name_from_yaml(std::string_view text) {
  try {
    const YAML::Node file = document(text);
    return file.IsMap() ? file["tree"].as<std::string>("") : "";
  } catch (const std::exception&) {
    return "";
  }
}

std::expected<Binding, std::string> binding_from_yaml(std::string_view text) {
  try {
    Budget budget;
    return read(document(text), budget).transform_error([](const std::string& why) {
      return "is no value: it " + why;
    });
  } catch (const std::exception& error) {
    return std::unexpected{std::format("is no value: {}", error.what())};
  }
}

std::expected<Argument, std::string> argument_from_yaml(std::string_view word) {
  const std::size_t equals = word.find('=');
  if (equals == std::string_view::npos) {
    return std::unexpected{std::format("'{}' is no argument: input=value", word)};
  }
  Argument argument{.input = std::string{word.substr(0, equals)}, .value = {}};
  auto bound = binding_from_yaml(word.substr(equals + 1));
  if (!bound) {
    return std::unexpected{std::format("input '{}' {}", argument.input, bound.error())};
  }
  if (std::holds_alternative<Ref>(*bound)) {
    return std::unexpected{
        std::format("input '{}' takes a value at a start, not a key. Write a string that starts "
                    "with $ as $$",
                    argument.input)};
  }
  if (auto* literal = std::get_if<Value>(&*bound)) {
    argument.value = std::move(*literal);
  }
  return argument;
}

std::expected<Value, std::string> value_from_yaml(std::string_view text) {
  constexpr std::size_t kAnySize = std::numeric_limits<std::size_t>::max();
  try {
    Budget budget{.most = kAnySize};
    return literal(document(text, kAnySize), budget);
  } catch (const std::exception& error) {
    return std::unexpected{error.what()};
  }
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
      const auto [found, first] = all.try_emplace(name);
      Settings& settings = found->second;
      if (!first) {
        fail(platform.second, "the file has '" + name + "' twice");
        continue;
      }
      if (!platform.second.IsMap()) {
        fail(platform.second, "'" + name + "' is not a map of settings");
        continue;
      }
      for (const auto& entry : platform.second) {
        const auto setting = entry.first.as<std::string>("");
        const auto value = read(entry.second, budget);
        if (!value || !std::holds_alternative<Value>(*value)) {
          fail(entry.second, std::format("{} setting '{}' is not a value", name, setting));
        } else if (!settings.emplace(setting, std::get<Value>(*value)).second) {
          fail(entry.second, std::format("'{}' has '{}' twice", name, setting));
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

std::string to_yaml(const Value& value) {
  YAML::Emitter out;
  emit(out, value);
  return std::string{out.c_str()} + "\n";
}

std::string to_yaml(const TreeDef& def) {
  YAML::Emitter out;
  out << YAML::BeginMap << YAML::Key << "poseidon" << YAML::Value << kFormat;
  out << YAML::Key << "tree" << YAML::Value << def.name;
  if (!def.role.empty()) {
    out << YAML::Key << "role" << YAML::Value << def.role;
  }
  if (!def.wants_fallback) {
    out << YAML::Key << "fallback" << YAML::Value << "none";
  }
  if (!def.interface.empty()) {
    out << YAML::Key << "interface" << YAML::Value << YAML::BeginMap;
    for (const Port::Direction side : {Port::Direction::In, Port::Direction::Out}) {
      out << YAML::Key << (side == Port::Direction::In ? "inputs" : "outputs");
      out << YAML::Value << YAML::BeginMap;
      for (const Port& port : def.interface) {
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
