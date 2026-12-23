#include "poseidon/triton/values.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>

namespace poseidon::triton {
namespace {
// https://www.unicode.org/versions/Unicode16.0.0/core-spec/chapter-3/#G27506
std::size_t character_length(std::string_view text) {
  const auto byte = [text](std::size_t place) {
    return place < text.size() ? static_cast<unsigned char>(text[place]) : 0U;
  };
  const unsigned first = byte(0);
  if (first < 0x80) {
    return 1;
  }
  const unsigned pair = first << 8U | byte(1);
  const bool overlong = (pair >= 0xE080 && pair < 0xE0A0) || (pair >= 0xF080 && pair < 0xF090);
  const bool surrogate = pair >= 0xEDA0 && pair < 0xEE00;
  if (first < 0xC2 || overlong || surrogate || pair >= 0xF490) {
    return 0;
  }
  const auto length = static_cast<std::size_t>(std::countl_one(static_cast<unsigned char>(first)));
  for (std::size_t place = 1; place < length; ++place) {
    if ((byte(place) & 0xC0U) != 0x80) {
      return 0;
    }
  }
  return length;
}

template <class... Each>
struct Overloaded : Each... {
  using Each::operator()...;
};

// What an optional holds, or the type itself. An optional of an optional is no type.
const Type& held(const Type& type) {
  // NOLINTNEXTLINE(bugprone-return-const-ref-from-parameter): no caller passes a temporary
  return type.kind == Type::Optional && !type.item.empty() ? type.item.front() : type;
}
// The type of a list's items, and of a struct's field `place`. A type that has none reads as a
// bool, so that coerce is the one to say so.
const Type& none() {
  static const Type kNone{Type::Bool};
  return kNone;
}
const Type& item_of(const Type& type) { return type.item.empty() ? none() : type.item.front(); }
const Type& field_of(const Type& type, std::size_t place) {
  return place < type.fields.size() ? type.fields.at(place).type : none();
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

bool is_utf8(std::string_view text) {
  while (!text.empty()) {
    const std::size_t length = character_length(text);
    if (length == 0) {
      return false;
    }
    text.remove_prefix(length);
  }
  return true;
}

std::string as_utf8(std::string text) {
  if (!is_utf8(text)) {
    std::ranges::replace_if(text, [](unsigned char byte) { return byte >= 0x80; }, '?');
  }
  return text;
}

void to_wire(const Type& type, v1::TypeRef& sent) {
  sent.set_kind(kKinds.at(std::to_underlying(type.kind)));
  sent.set_name(type.name);
  if (type.kind == Type::Optional || type.kind == Type::List) {
    to_wire(item_of(type), *sent.mutable_element());
  }
}

void to_wire(const Type& type, v1::TypeDescriptor& sent) {
  sent.set_name(type.name);
  sent.set_kind(type.kind == Type::Enum ? v1::TYPE_KIND_ENUM : v1::TYPE_KIND_STRUCT);
  sent.set_hash(type_hash(type));
  if (type.kind == Type::Enum) {
    sent.mutable_labels()->Assign(type.symbols.begin(), type.symbols.end());
    return;
  }
  for (const FieldSpec& field : type.fields) {
    v1::FieldSpec& spec = *sent.add_fields();
    spec.set_name(field.name);
    to_wire(field.type, *spec.mutable_type());
    to_wire(field.fallback, field.type, *spec.mutable_default_value());
  }
}

bool to_wire(const Value& value, const Type& type, v1::Value& sent, std::size_t& room) {
  const auto spend = [&room](std::size_t bytes) {
    const bool enough = bytes <= room;
    room -= enough ? bytes : room;
    return enough;
  };
  constexpr std::size_t kItem = 2;
  bool fits = true;
  const Type& inner = held(type);
  std::visit(
      Overloaded{
          [](std::monostate /*nothing*/) {},
          [&sent](bool flag) { sent.set_bool_value(flag); },
          [&sent](std::int64_t whole) { sent.set_int_value(whole); },
          [&sent](double number) { sent.set_float_value(number); },
          [&](const std::string& text) {
            // A text that is no symbol of the enum is sent as the text it is.
            const auto symbol = std::ranges::find(inner.symbols, text);
            if (symbol != inner.symbols.end()) {
              sent.set_enum_value(static_cast<std::uint32_t>(symbol - inner.symbols.begin()));
            } else if (text.size() > room) {
              fits = false;
            } else {
              sent.set_string_value(as_utf8(text));
            }
          },
          [&sent](const Id& uuid) {
            sent.set_id_value(std::string{uuid.bytes.begin(), uuid.bytes.end()});
          },
          [&sent](const Time& time) { sent.set_time_ns(time.time_since_epoch().count()); },
          [&sent](const Duration& length) { sent.set_duration_ns(length.count()); },
          [&](const List& list) {
            v1::ValueList& items = *sent.mutable_list_value();
            fits = std::ranges::all_of(list, [&](const Value& item) {
              return spend(kItem) && to_wire(item, item_of(inner), *items.add_items(), room);
            });
          },
          [&](const Record& record) {
            v1::ValueList& fields = *sent.mutable_struct_value();
            for (std::size_t place = 0; fits && place < record.size(); ++place) {
              fits = spend(kItem) && to_wire(record.at(place).value, field_of(inner, place),
                                             *fields.add_items(), room);
            }
          },
      },
      static_cast<const detail::Shapes&>(value));
  const bool holds_items = sent.has_list_value() || sent.has_struct_value();
  return fits && (holds_items || spend(sent.ByteSizeLong()));
}

void to_wire(const Value& value, const Type& type, v1::Value& sent) {
  std::size_t room = std::numeric_limits<std::size_t>::max();
  std::ignore = to_wire(value, type, sent, room);
}

namespace {
std::expected<Value, std::string> list_from(const v1::ValueList& sent, const Type& type) {
  List list;
  for (const v1::Value& item : sent.items()) {
    auto read = from_wire(item, item_of(type));
    if (!read) {
      return std::unexpected{detail::in_field(std::format("[{}]", list.size()), read.error())};
    }
    list.push_back(*std::move(read));
  }
  return list;
}
std::expected<Value, std::string> struct_from(const v1::ValueList& sent, const Type& type) {
  if (std::cmp_greater(sent.items_size(), type.fields.size())) {
    return std::unexpected{std::format("holds {} fields, and {} has {}", sent.items_size(),
                                       type.name, type.fields.size())};
  }
  Record record;
  for (std::size_t place = 0; std::cmp_less(place, sent.items_size()); ++place) {
    const v1::Value& item = sent.items(static_cast<int>(place));
    const FieldSpec& field = type.fields.at(place);
    if (item.kind_case() == v1::Value::KIND_NOT_SET && field.type.kind != Type::Optional) {
      continue;  // left to its default
    }
    auto read = from_wire(item, field.type);
    if (!read) {
      return std::unexpected{detail::in_field(field.name, read.error())};
    }
    record.push_back({.name = field.name, .value = *std::move(read)});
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
      if (sent.enum_value() >= inner.symbols.size()) {
        return std::unexpected{std::format("holds enum value {}, and {} has {}, from 0",
                                           sent.enum_value(), inner.name, inner.symbols.size())};
      }
      return inner.symbols.at(sent.enum_value());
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
    return Type{kind, *std::move(inner)};
  }
  return std::to_underlying(kind) < kKinds.size() ? std::optional<Type>{kind} : std::nullopt;
}

namespace {
// The type, once the table has every type its fields name.
std::optional<Type> made(const v1::TypeDescriptor& sent, const TypeTable& types) {
  if (sent.kind() == v1::TYPE_KIND_ENUM) {
    return Type::enumeration(sent.name(), {sent.labels().begin(), sent.labels().end()});
  }
  if (sent.kind() != v1::TYPE_KIND_STRUCT) {
    return std::nullopt;
  }
  std::vector<FieldSpec> fields;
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
    fields.push_back({.name = field.name(), .type = *held, .fallback = *fallback});
  }
  return Type::structure(sent.name(), std::move(fields));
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
