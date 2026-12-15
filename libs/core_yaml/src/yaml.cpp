#include "poseidon/core/yaml.hpp"

#include <yaml-cpp/yaml.h>

#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <utility>
#include <variant>

namespace poseidon {
namespace {

constexpr int kFormat = 1;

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

void emit(YAML::Emitter& out, const Binding& binding) {
  const Overloaded literal{
      [&out](const std::string& text) {
        out << YAML::DoubleQuoted << (text.starts_with('$') ? "$" + text : text);
      },
      [&out](double number) { emit(out, number); },
      [&out](const Vec& vec) {
        out << YAML::Flow << YAML::BeginSeq;
        for (const double item : vec) {
          emit(out, item);
        }
        out << YAML::EndSeq;
      },
      [&out](auto other) { out << other; },
  };
  std::visit(Overloaded{
                 [&out](Unbound /*unbound*/) { out << YAML::Null; },
                 [&out](const Ref& ref) { out << "$" + ref.key; },
                 [&literal](const Value& value) { std::visit(literal, value); },
             },
             binding);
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

// What a port's YAML means, or nothing if it is not a port value. A plain scalar is the first of
// bool, int, float and string that reads it. A quoted one is a string.
std::optional<Binding> read(const YAML::Node& yaml) {
  if (yaml.IsNull()) {
    return Unbound{};
  }
  if (yaml.IsSequence()) {
    Vec vec;
    for (const YAML::Node& item : yaml) {
      if (double number = 0; item.IsScalar() && YAML::convert<double>::decode(item, number)) {
        vec.push_back(number);
      } else {
        return std::nullopt;
      }
    }
    return Value{std::move(vec)};
  }
  if (!yaml.IsScalar()) {
    return std::nullopt;
  }
  const std::string& text = yaml.Scalar();
  if (text.starts_with("$$")) {
    return Value{text.substr(1)};
  }
  if (text.starts_with('$')) {
    return Ref{text.substr(1)};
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

class Parser {
 public:
  std::expected<TreeDef, std::vector<std::string>> parse(std::string_view text) {
    TreeDef def;
    try {
      def = file(YAML::Load(std::string{text}));
    } catch (const YAML::Exception& error) {
      errors_.emplace_back(error.what());  // a syntax error, with its line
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

  // Calls visit(field, value) for each entry of a map.
  void each(const YAML::Node& yaml, const std::string& what, const auto& visit) {
    if (!yaml.IsMap()) {
      fail(yaml, what + "is not a map");
      return;
    }
    for (const auto& entry : yaml) {
      visit(entry.first.as<std::string>(""), entry.second);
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
      } else if (field == "blackboard") {
        each(value, "blackboard ", [&](const std::string& key, const YAML::Node& type) {
          if (const auto known = type_from_name(type.as<std::string>(""))) {
            def.keys.emplace(key, *known);
          } else {
            fail(type, "key '" + key + "' needs a type: bool, int, float, string or vec");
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
    return def;
  }

  NodeDef node(const YAML::Node& yaml) {
    NodeDef def;
    def.type = yaml.IsMap() ? yaml["type"].as<std::string>("") : "";
    const std::string where = std::format("node {} ({}): ", count_++, def.type);
    each(yaml, where, [&](const std::string& field, const YAML::Node& value) {
      if (field == "ports") {
        each(value, where + "ports ", [&](const std::string& port, const YAML::Node& bound) {
          if (auto binding = read(bound)) {
            def.ports.emplace(port, *std::move(binding));
          } else {
            fail(bound, where + "port '" + port + "' is not a value, a list of numbers or a $key");
          }
        });
      } else if (field == "children" && value.IsSequence()) {
        for (const YAML::Node& child : value) {
          def.children.push_back(node(child));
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

  std::vector<std::string> errors_;
  std::size_t count_ = 0;  // nodes seen, so each gets the id the compiler will give it
};

}  // namespace

std::expected<TreeDef, std::vector<std::string>> from_yaml(std::string_view text) {
  return Parser{}.parse(text);
}

std::expected<IoSettings, std::vector<std::string>> io_settings_from_yaml(std::string_view text) {
  IoSettings all;
  std::vector<std::string> errors;
  const auto fail = [&errors](const YAML::Node& yaml, const std::string& what) {
    errors.push_back(std::format("line {}: {}", yaml.Mark().line + 1, what));
  };
  try {
    const YAML::Node file = YAML::Load(std::string{text});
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
        const std::optional<Binding> value = read(entry.second);
        if (value && std::holds_alternative<Value>(*value)) {
          settings.emplace(setting, std::get<Value>(*value));
        } else {
          fail(entry.second, std::format("{} setting '{}' is not a value", name, setting));
        }
      }
    }
  } catch (const YAML::Exception& error) {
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
  if (!def.keys.empty()) {
    out << YAML::Key << "blackboard" << YAML::Value << YAML::BeginMap;
    for (const auto& [name, type] : def.keys) {
      out << YAML::Key << name << YAML::Value << std::string{type_name(type)};
    }
    out << YAML::EndMap;
  }
  out << YAML::Key << "root" << YAML::Value;
  emit(out, def.root);
  out << YAML::EndMap;
  return std::string{out.c_str()} + "\n";
}

}  // namespace poseidon
