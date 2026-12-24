#include "poseidon/core/team/wire.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "poseidon/core/team/bytes.hpp"

namespace poseidon::team {
namespace {

std::uint64_t bits(std::int64_t number) { return std::bit_cast<std::uint64_t>(number); }
std::uint64_t bits(double number) { return std::bit_cast<std::uint64_t>(number); }

constexpr double kExact = 9'007'199'254'740'992;  // 2^53
constexpr unsigned kSevenBits = 7;
constexpr std::uint8_t kMore = 0x80;

double ten_to(std::uint8_t decimals) {
  double power = 1;
  for (; decimals > 0; --decimals) {
    power *= 10;
  }
  return power;
}

void put_varint(Writer& out, std::uint64_t number) {
  for (; number >= kMore; number >>= kSevenBits) {
    out.put(static_cast<std::uint8_t>(number | kMore));
  }
  out.put(static_cast<std::uint8_t>(number));
}
std::uint64_t get_varint(Reader& from) {
  std::uint64_t number = 0;
  std::uint8_t byte = kMore;
  for (unsigned shift = 0; (byte & kMore) != 0; shift += kSevenBits) {
    from.get(byte);
    const std::uint64_t seven = byte & ~kMore;
    if (!from.good() || shift >= 64 || (seven << shift) >> shift != seven) {
      from.fail();
      return 0;
    }
    number |= seven << shift;
  }
  return number;
}

std::uint64_t zigzag(std::int64_t whole) {
  const std::uint64_t twice = bits(whole) << 1U;
  return whole < 0 ? ~twice : twice;
}
std::int64_t unzigzag(std::uint64_t number) {
  const std::uint64_t half = number >> 1U;
  return std::bit_cast<std::int64_t>((number & 1U) != 0 ? ~half : half);
}

void put_float(Writer& out, double number, std::optional<std::uint8_t> decimals) {
  if (!decimals) {
    out.put(bits(number));
    return;
  }
  const double count = std::round(number * ten_to(*decimals));
  if (std::abs(count) < kExact) {
    put_varint(out, zigzag(static_cast<std::int64_t>(count)) + 1);
  } else {
    out.put(std::uint8_t{0}, bits(number));
  }
}

// NOLINTNEXTLINE(misc-no-recursion)
void pack(Writer& out, const Value& value, const Type& type,
          std::optional<std::uint8_t> decimals = std::nullopt) {
  switch (type.kind) {
    case Type::Bool:
      out.put(static_cast<std::uint8_t>(std::get<bool>(value) ? 1 : 0));
      break;
    case Type::Int:
      put_varint(out, zigzag(std::get<std::int64_t>(value)));
      break;
    case Type::Float:
      put_float(out, std::get<double>(value), decimals);
      break;
    case Type::String:
      out.put(static_cast<std::uint32_t>(std::get<std::string>(value).size()));
      out.put(std::get<std::string>(value));
      break;
    case Type::Id:
      out.put(std::get<Id>(value));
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
        pack(out, value, type.item.front(), decimals);
      }
      break;
    }
    case Type::List:
      out.put(static_cast<std::uint32_t>(std::get<List>(value).size()));
      for (const Value& item : std::get<List>(value)) {
        pack(out, item, type.item.front(), decimals);
      }
      break;
    case Type::Struct:
      for (std::size_t field = 0; field < type.fields.size(); ++field) {
        pack(out, std::get<Record>(value).at(field).value, type.fields.at(field).type,
             type.fields.at(field).decimals);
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

double get_float(Reader& from, std::optional<std::uint8_t> decimals) {
  if (!decimals) {
    return number<double>(from);
  }
  const std::uint64_t code = get_varint(from);
  return code == 0 ? number<double>(from)
                   : static_cast<double>(unzigzag(code - 1)) / ten_to(*decimals);
}

bool flag(Reader& from) {
  std::uint8_t byte = 0;
  from.get(byte);
  if (byte > 1) {
    from.fail();
  }
  return byte == 1;
}

// NOLINTNEXTLINE(misc-no-recursion)
Value unpack(Reader& from, const Type& type, std::optional<std::uint8_t> decimals = std::nullopt) {
  std::uint16_t place = 0;
  std::uint32_t count = 0;
  switch (type.kind) {
    case Type::Bool:
      return flag(from);
    case Type::Int:
      return unzigzag(get_varint(from));
    case Type::Float:
      return get_float(from, decimals);
    case Type::String:
      from.get(count);
      return from.text(count);
    case Type::Id: {
      Id read;
      from.get(read);
      return read;
    }
    case Type::Time:
      return Time{Duration{number<std::int64_t>(from)}};
    case Type::Duration:
      return Duration{number<std::int64_t>(from)};
    case Type::Optional:
      return flag(from) ? unpack(from, type.item.front(), decimals) : Value{};
    case Type::List: {
      from.get(count);
      List list;
      for (std::uint32_t item = 0; item < count && from.good() && from.left() > 0; ++item) {
        list.push_back(unpack(from, type.item.front(), decimals));
      }
      if (list.size() != count) {
        from.fail();
      }
      return list;
    }
    case Type::Struct: {
      Record record;
      for (const FieldSpec& field : type.fields) {
        record.push_back({.name = field.name, .value = unpack(from, field.type, field.decimals)});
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

std::uint16_t short_type_hash(const Type& type) {
  const std::uint64_t hash = type_hash(type);
  return static_cast<std::uint16_t>((hash >> 48U) ^ (hash >> 32U) ^ (hash >> 16U) ^ hash);
}

}  // namespace poseidon::team
