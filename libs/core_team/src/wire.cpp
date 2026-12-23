#include "poseidon/core/team/wire.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "poseidon/core/team/bytes.hpp"

namespace poseidon::team {
namespace {

std::uint64_t bits(std::int64_t number) { return std::bit_cast<std::uint64_t>(number); }
std::uint64_t bits(double number) { return std::bit_cast<std::uint64_t>(number); }

// NOLINTNEXTLINE(misc-no-recursion)
void pack(Writer& out, const Value& value, const Type& type) {
  switch (type.kind) {
    case Type::Bool:
      out.put(static_cast<std::uint8_t>(std::get<bool>(value) ? 1 : 0));
      break;
    case Type::Int:
      out.put(bits(std::get<std::int64_t>(value)));
      break;
    case Type::Float:
      out.put(bits(std::get<double>(value)));
      break;
    case Type::String:
      out.put(static_cast<std::uint32_t>(std::get<std::string>(value).size()));
      out.put(std::get<std::string>(value));
      break;
    case Type::Id:
      for (const std::uint8_t byte : std::get<Id>(value).bytes) {
        out.put(byte);
      }
      break;
    case Type::Time:
      out.put(bits(std::int64_t{std::get<Time>(value).time_since_epoch().count()}));
      break;
    case Type::Duration:
      out.put(bits(std::int64_t{std::get<Duration>(value).count()}));
      break;
    case Type::Optional: {
      const bool some = !std::holds_alternative<std::monostate>(value);
      out.put(static_cast<std::uint8_t>(some ? 1 : 0));
      if (some) {
        pack(out, value, type.item.front());
      }
      break;
    }
    case Type::List:
      out.put(static_cast<std::uint32_t>(std::get<List>(value).size()));
      for (const Value& item : std::get<List>(value)) {
        pack(out, item, type.item.front());
      }
      break;
    case Type::Struct:
      for (std::size_t field = 0; field < type.fields.size(); ++field) {
        pack(out, std::get<Record>(value).at(field).value, type.fields.at(field).type);
      }
      break;
    case Type::Enum: {
      const auto symbol = std::ranges::find(type.symbols, std::get<std::string>(value));
      out.put(static_cast<std::uint16_t>(std::distance(type.symbols.begin(), symbol)));
      break;
    }
  }
}

template <class Number>
Number number(Reader& from) {
  std::uint64_t all = 0;
  from.get(all);
  return std::bit_cast<Number>(all);
}

// NOLINTNEXTLINE(misc-no-recursion)
Value unpack(Reader& from, const Type& type) {
  std::uint8_t flag = 0;
  std::uint16_t place = 0;
  std::uint32_t count = 0;
  switch (type.kind) {
    case Type::Bool:
      from.get(flag);
      return flag != 0;
    case Type::Int:
      return number<std::int64_t>(from);
    case Type::Float:
      return number<double>(from);
    case Type::String:
      from.get(count);
      return from.text(count);
    case Type::Id: {
      Id read;
      for (std::uint8_t& byte : read.bytes) {
        from.get(byte);
      }
      return read;
    }
    case Type::Time:
      return Time{Duration{number<std::int64_t>(from)}};
    case Type::Duration:
      return Duration{number<std::int64_t>(from)};
    case Type::Optional:
      from.get(flag);
      return flag == 0 ? Value{} : unpack(from, type.item.front());
    case Type::List: {
      from.get(count);
      List list;
      for (std::uint32_t item = 0; item < count && from.good() && from.left() > 0; ++item) {
        list.push_back(unpack(from, type.item.front()));
      }
      if (list.size() != count) {
        from.fail();
      }
      return list;
    }
    case Type::Struct: {
      Record record;
      for (const FieldSpec& field : type.fields) {
        record.push_back({.name = field.name, .value = unpack(from, field.type)});
      }
      return record;
    }
    case Type::Enum:
      from.get(place);
      if (place < type.symbols.size()) {
        return type.symbols.at(place);
      }
      from.fail();
      return Value{};
  }
  return Value{};
}

// NOLINTNEXTLINE(misc-no-recursion)
std::string layout(const Type& type) {
  std::string text = type_name(type) + "(";
  for (const Type& item : type.item) {
    text += layout(item);
  }
  for (const FieldSpec& field : type.fields) {
    text += field.name + ":" + layout(field.type) + ",";
  }
  for (const std::string& symbol : type.symbols) {
    text += symbol + ",";
  }
  return text + ")";
}

}  // namespace

Bytes pack(const Value& value, const Type& type) {
  Writer out;
  pack(out, value, type);
  return out.take();
}

std::optional<Value> unpack(std::span<const std::byte> bytes, const Type& type) {
  Reader from{bytes};
  auto value = coerce(unpack(from, type), type);
  if (!from.good() || from.left() != 0 || !value) {
    return std::nullopt;
  }
  return *std::move(value);
}

std::uint32_t name_hash(std::string_view name) {
  constexpr std::uint32_t kFnvBasis = 2'166'136'261;
  constexpr std::uint32_t kFnvPrime = 16'777'619;
  std::uint32_t hash = kFnvBasis;
  for (const char letter : name) {
    hash = (hash ^ static_cast<unsigned char>(letter)) * kFnvPrime;
  }
  return hash;
}

std::uint16_t layout_hash(const Type& type) {
  const std::uint32_t hash = name_hash(layout(type));
  return static_cast<std::uint16_t>((hash >> 16U) ^ hash);
}

}  // namespace poseidon::team
