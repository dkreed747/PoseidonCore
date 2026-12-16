#include "poseidon/triton/values.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <utility>
#include <variant>

namespace poseidon::triton {
namespace {
template <class... Each>
struct Overloaded : Each... {
  using Each::operator()...;
};

// What an optional holds, or the type itself. An optional of an optional is no type.
const Type& held(const Type& type) {
  // NOLINTNEXTLINE(bugprone-return-const-ref-from-parameter): no caller passes a temporary
  return type.kind == Type::Optional && !type.args.empty() ? type.args.front() : type;
}
// The type of item or field `place`. A type that has none is malformed, and reads as a bool, so
// that coerce is the one to say so.
const Type& part(const Type& type, std::size_t place) {
  static const Type kNone{Type::Bool};
  return place < type.args.size() ? type.args.at(place) : kNone;
}
std::unexpected<std::string> wrong(std::string_view shape, const Type& type) {
  return std::unexpected{std::format("holds {}, not the {} wanted", shape, type_name(type))};
}
constexpr std::array kKinds{
    v1::TYPE_KIND_BOOL, v1::TYPE_KIND_INTEGER, v1::TYPE_KIND_FLOAT,    v1::TYPE_KIND_STRING,
    v1::TYPE_KIND_ID,   v1::TYPE_KIND_TIME,    v1::TYPE_KIND_DURATION, v1::TYPE_KIND_OPTIONAL,
    v1::TYPE_KIND_LIST, v1::TYPE_KIND_STRUCT,  v1::TYPE_KIND_ENUM};  // in the order of Type::Kind
static_assert(kKinds.size() == std::to_underlying(Type::Enum) + 1, "a kind was added");
}  // namespace

void to_wire(const Type& type, v1::TypeRef& sent) {
  sent.set_kind(kKinds.at(std::to_underlying(type.kind)));
  sent.set_name(type.name);
  if (type.kind == Type::Optional || type.kind == Type::List) {
    to_wire(part(type, 0), *sent.mutable_element());
  }
}

void to_wire(const Type& type, v1::TypeDescriptor& sent) {
  sent.set_name(type.name);
  sent.set_kind(type.kind == Type::Enum ? v1::TYPE_KIND_ENUM : v1::TYPE_KIND_STRUCT);
  sent.set_hash(type_hash(type));
  if (type.kind == Type::Enum) {
    sent.mutable_labels()->Assign(type.names.begin(), type.names.end());
    return;
  }
  for (std::size_t place = 0; place < type.defaults.size(); ++place) {
    v1::FieldSpec& field = *sent.add_fields();
    field.set_name(type.names.at(place));
    to_wire(part(type, place), *field.mutable_type());
    to_wire(type.defaults.at(place), part(type, place), *field.mutable_default_value());
  }
}

void to_wire(const Value& value, const Type& type, v1::Value& sent) {
  const Type& inner = held(type);
  std::visit(Overloaded{
                 [](std::monostate /*nothing*/) {},
                 [&sent](bool flag) { sent.set_bool_value(flag); },
                 [&sent](std::int64_t whole) { sent.set_int_value(whole); },
                 [&sent](double number) { sent.set_float_value(number); },
                 [&](const std::string& text) {
                   // A text that is no symbol of the enum is sent as the text it is.
                   const auto symbol = std::ranges::find(inner.names, text);
                   if (inner.kind == Type::Enum && symbol != inner.names.end()) {
                     sent.set_enum_value(static_cast<std::uint32_t>(symbol - inner.names.begin()));
                   } else {
                     sent.set_string_value(text);
                   }
                 },
                 [&sent](const Id& uuid) {
                   sent.set_id_value(std::string{uuid.bytes.begin(), uuid.bytes.end()});
                 },
                 [&sent](const Time& time) { sent.set_time_ns(time.time_since_epoch().count()); },
                 [&sent](const Duration& length) { sent.set_duration_ns(length.count()); },
                 [&](const List& list) {
                   v1::ValueList& items = *sent.mutable_list_value();
                   for (const Value& item : list) {
                     to_wire(item, part(inner, 0), *items.add_items());
                   }
                 },
                 [&](const Record& record) {
                   v1::ValueList& fields = *sent.mutable_struct_value();
                   for (std::size_t place = 0; place < record.size(); ++place) {
                     to_wire(record.at(place).value, part(inner, place), *fields.add_items());
                   }
                 },
             },
             static_cast<const detail::Shapes&>(value));
}

namespace {
std::expected<Value, std::string> list_from(const v1::ValueList& sent, const Type& type) {
  List list;
  for (const v1::Value& item : sent.items()) {
    auto read = from_wire(item, part(type, 0));
    if (!read) {
      return read;
    }
    list.push_back(*std::move(read));
  }
  return list;
}
std::expected<Value, std::string> struct_from(const v1::ValueList& sent, const Type& type) {
  if (std::cmp_greater(sent.items_size(), type.names.size())) {
    return std::unexpected{std::format("holds {} fields, and {} has {}", sent.items_size(),
                                       type.name, type.names.size())};
  }
  Record record;
  for (std::size_t place = 0; std::cmp_less(place, sent.items_size()); ++place) {
    const v1::Value& item = sent.items(static_cast<int>(place));
    const Type& field = part(type, place);
    if (item.kind_case() == v1::Value::KIND_NOT_SET && field.kind != Type::Optional) {
      continue;  // left to its default
    }
    auto read = from_wire(item, field);
    if (!read) {
      return std::unexpected{std::format("field '{}' {}", type.names.at(place), read.error())};
    }
    record.push_back({.name = type.names.at(place), .value = *std::move(read)});
  }
  return record;
}
}  // namespace

std::expected<Value, std::string> from_wire(const v1::Value& sent, const Type& type) {
  const Type& inner = held(type);
  switch (sent.kind_case()) {
    case v1::Value::kBoolValue:
      return sent.bool_value();
    case v1::Value::kIntValue:
      return std::int64_t{sent.int_value()};
    case v1::Value::kFloatValue:
      return sent.float_value();
    case v1::Value::kStringValue:
      return sent.string_value();
    case v1::Value::kDurationNs:
      return Duration{sent.duration_ns()};
    case v1::Value::kTimeNs:
      return Time{Duration{sent.time_ns()}};
    case v1::Value::kIdValue: {
      Id uuid;
      if (sent.id_value().size() != uuid.bytes.size()) {
        return std::unexpected{
            std::format("holds an id of {} bytes, not 16", sent.id_value().size())};
      }
      std::ranges::copy(sent.id_value(), uuid.bytes.begin());
      return uuid;
    }
    case v1::Value::kEnumValue:
      if (inner.kind != Type::Enum) {
        return wrong(std::format("enum value {}", sent.enum_value()), type);
      }
      if (sent.enum_value() >= inner.names.size()) {
        return std::unexpected{std::format("holds enum value {}, and {} has {}, from 0",
                                           sent.enum_value(), inner.name, inner.names.size())};
      }
      return inner.names.at(sent.enum_value());
    case v1::Value::kListValue:
      return inner.kind == Type::List ? list_from(sent.list_value(), inner) : wrong("a list", type);
    case v1::Value::kStructValue:
      return inner.kind == Type::Struct ? struct_from(sent.struct_value(), inner)
                                        : wrong("a struct", type);
    case v1::Value::KIND_NOT_SET:
      break;
  }
  return Value{};
}

std::optional<Type> from_wire(const v1::TypeRef& sent, const TypeTable& types) {
  const auto kind =
      static_cast<Type::Kind>(std::ranges::find(kKinds, sent.kind()) - kKinds.begin());
  if (kind == Type::Struct || kind == Type::Enum) {
    const auto named = types.find(sent.name());
    return named != types.end() && named->second.kind == kind ? std::optional{named->second}
                                                              : std::nullopt;
  }
  if (kind == Type::Optional || kind == Type::List) {
    auto inner = from_wire(sent.element(), types);
    if (!inner || (kind == Type::Optional && inner->kind == Type::Optional)) {
      return std::nullopt;
    }
    return Type{kind, {*std::move(inner)}};
  }
  return std::to_underlying(kind) < kKinds.size() ? std::optional<Type>{kind} : std::nullopt;
}

namespace {
// The type, once the table has every type its fields name.
std::optional<Type> made(const v1::TypeDescriptor& sent, const TypeTable& types) {
  if (sent.kind() == v1::TYPE_KIND_ENUM) {
    return Type{Type::Enum, {}, sent.name(), {sent.labels().begin(), sent.labels().end()}};
  }
  if (sent.kind() != v1::TYPE_KIND_STRUCT) {
    return std::nullopt;
  }
  Type type{Type::Struct, {}, sent.name()};
  for (const v1::FieldSpec& field : sent.fields()) {
    const std::optional<Type> held = from_wire(field.type(), types);
    if (!held) {
      return std::nullopt;
    }
    const auto fallback =
        from_wire(field.default_value(), *held).and_then([&held](const Value& read) {
          return coerce(read, *held);
        });
    if (!fallback) {
      return std::nullopt;
    }
    type.names.push_back(field.name());
    type.args.push_back(*held);
    type.defaults.push_back(*fallback);
  }
  return type;
}
}  // namespace

TypeTable from_wire(const google::protobuf::RepeatedPtrField<v1::TypeDescriptor>& sent) {
  TypeTable types;
  // A struct can name one listed after it, so the list is read until a pass adds nothing.
  for (bool grew = true; std::exchange(grew, false);) {
    for (const v1::TypeDescriptor& described : sent) {
      if (auto type = types.contains(described.name()) ? std::nullopt : made(described, types)) {
        grew = types.emplace(described.name(), *std::move(type)).second;
      }
    }
  }
  return types;
}

}  // namespace poseidon::triton
