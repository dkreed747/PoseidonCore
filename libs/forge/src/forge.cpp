#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <expected>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "poseidon/registry.hpp"
#include "poseidon/version.hpp"

namespace poseidon {

std::string_view version() { return POSEIDON_VERSION; }

namespace {
// In the order of Type::Kind.
constexpr std::array<std::string_view, 9> kKindNames{"bool", "int",      "float",    "string", "id",
                                                     "time", "duration", "optional", "list"};

// Letters, digits and underscores, not starting with a digit.
bool identifier(std::string_view name) {
  constexpr std::string_view kDigits = "0123456789";
  constexpr std::string_view kLetters =
      "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789";
  return !name.empty() && !kDigits.contains(name.front()) &&
         name.find_first_not_of(kLetters) == std::string_view::npos;
}
// `namespace.Name`: two identifiers or more, joined by dots.
bool qualified(std::string_view name) {
  const std::size_t dot = name.find('.');
  return dot != std::string_view::npos &&
         std::ranges::all_of(std::views::split(name, '.'),
                             [](auto part) { return identifier(std::string_view{part}); });
}
// Identifiers, each once only.
bool distinct(std::vector<std::string> names) {
  std::ranges::sort(names);
  return std::ranges::adjacent_find(names) == names.end() && std::ranges::all_of(names, identifier);
}

std::vector<std::string> field_names(const Type& type) {
  std::vector<std::string> names;
  names.reserve(type.fields.size());
  for (const FieldSpec& field : type.fields) {
    names.push_back(field.name);
  }
  return names;
}

// "one, two" from {"one", "two"}.
std::string joined(const std::vector<std::string>& names, std::string_view with) {
  std::string all;
  for (const std::string& name : names) {
    all += all.empty() ? "" : with;
    all += name;
  }
  return all;
}

void require(bool holds, const std::string& what) {
  if (!holds) {
    throw std::invalid_argument(what);
  }
}

// Each check rejects a manifest the engine could never use, so the mistake surfaces at load.
void check(const NodeManifest& manifest) {
  require(!manifest.name.empty() && manifest.make, "node manifest needs a name and a factory");
  std::set<std::string_view> names;
  for (const Port& port : manifest.ports) {
    const std::string where = manifest.name + "." + port.name;
    require(names.insert(port.name).second, where + ": duplicate port");
    require(malformed(port.type).empty(), where + ": " + std::string{malformed(port.type)});
    if (const auto* literal = std::get_if<Value>(&port.fallback)) {
      const auto typed = coerce(*literal, port.type);
      require(typed.has_value(), where + ": default " + typed.error_or(""));
      const std::string_view wanted = typed ? unmet(port, *typed) : "";
      require(wanted.empty(), where + ": default must be " + std::string{wanted});
    }
  }
}

void check(const IoManifest& manifest) {
  require(!manifest.name.empty() && manifest.make, "io manifest needs a name and a factory");
  std::set<std::string_view> names;
  for (const auto* keys : {&manifest.telemetry, &manifest.commands}) {
    for (const Key& key : *keys) {
      const std::string where = manifest.name + ": key '" + key.name + "'";
      require(names.insert(key.name).second, where + " is declared twice");
      require(malformed(key.type).empty(), where + ": " + std::string{malformed(key.type)});
      require(!key.name.starts_with(kPeer), where + " has the name of another robot's key");
      require(key.max_age_s >= 0, where + " needs a max age of zero or more");  // false for NaN
    }
  }
  for (const Key& key : manifest.commands) {
    require(std::isfinite(key.max_age_s),
            manifest.name + ": command '" + key.name + "' needs a max age, in seconds");
  }
}
}  // namespace

std::string type_name(const Type& type) {
  if (type.kind == Type::Struct || type.kind == Type::Enum) {
    return type.name;
  }
  const std::string kind{kKindNames.at(std::to_underlying(type.kind))};
  return type.item.empty() ? kind : kind + "<" + type_name(type.item.front()) + ">";
}

namespace {
// `room` is how many more wrappers a name may nest. A type is walked by recursion, so a name
// nested without end must not become one.
std::optional<Type> named(std::string_view name, const TypeTable& types, std::size_t room) {
  for (const Type::Kind kind : {Type::Optional, Type::List}) {
    const std::string open = std::string{kKindNames.at(std::to_underlying(kind))} + "<";
    if (name.starts_with(open) && name.ends_with('>')) {
      name = name.substr(open.size(), name.size() - open.size() - 1);
      auto inner = room == 0 ? std::nullopt : named(name, types, room - 1);
      if (!inner || (kind == Type::Optional && inner->kind == Type::Optional)) {
        return std::nullopt;
      }
      return Type{kind, *std::move(inner)};
    }
  }
  if (const auto found = types.find(name); found != types.end()) {
    return found->second;
  }
  const auto scalar = std::ranges::find(kKindNames, name) - kKindNames.begin();
  if (std::cmp_greater(scalar, std::to_underlying(Type::Duration))) {
    return std::nullopt;
  }
  return static_cast<Type::Kind>(scalar);
}
}  // namespace

std::optional<Type> type_from_name(std::string_view name, const TypeTable& types) {
  return named(name, types, 16);
}

std::string_view shape_name(const Value& value) {
  static constexpr std::array<std::string_view, 10> kShapes{
      "nothing", "a bool", "an int",     "a float", "a string",
      "an id",   "a time", "a duration", "a list",  "a struct"};
  return kShapes.at(value.index());
}

std::string_view malformed(const Type& type) {
  const bool named = type.kind == Type::Struct || type.kind == Type::Enum;
  const bool wraps = type.kind == Type::Optional || type.kind == Type::List;
  if (named ? !qualified(type.name) : !type.name.empty()) {
    return "a struct or enum, and nothing else, is named `namespace.Name`";
  }
  if (type.item.size() != (wraps ? 1 : 0)) {
    return "an optional and a list wrap one type, and nothing else does";
  }
  if (type.fields.empty() == (type.kind == Type::Struct) ||
      type.symbols.empty() == (type.kind == Type::Enum) || !distinct(field_names(type)) ||
      !distinct(type.symbols)) {
    return "a struct needs fields and an enum symbols, each an identifier, once";
  }
  if (type.kind == Type::Optional && type.item.front().kind == Type::Optional) {
    return "an optional of an optional is an optional";
  }
  for (const FieldSpec& field : type.fields) {
    if (const std::string_view wrong = malformed(field.type); !wrong.empty()) {
      return wrong;
    }
    if (coerce(field.fallback, field.type).transform(to_text) != to_text(field.fallback)) {
      return "a default is in its field's own form: 1.0 for a float, every field of a struct";
    }
  }
  return wraps ? malformed(type.item.front()) : "";
}

bool Type::operator==(const Type& other) const {
  return kind == other.kind && item == other.item && name == other.name && fields == other.fields &&
         symbols == other.symbols;
}
bool FieldSpec::operator==(const FieldSpec& other) const {
  return name == other.name && type == other.type && to_text(fallback) == to_text(other.fallback);
}

namespace {
// Never out of bounds, so a malformed type can be shown too.
void describe(std::string& out, const Type& type) {
  const bool named = type.kind == Type::Struct || type.kind == Type::Enum;
  out += named ? type.name : kKindNames.at(std::to_underlying(type.kind));
  if (type.kind == Type::Enum) {
    out += "(" + joined(type.symbols, ",") + ")";
  } else if (type.kind == Type::Struct) {
    out += '{';
    for (const FieldSpec& field : type.fields) {
      out += (&field == &type.fields.front() ? "" : ",") + field.name + ":";
      describe(out, field.type);
      out += "=" + to_text(field.fallback);
    }
    out += '}';
  } else if (!type.item.empty()) {
    out += '<';
    describe(out, type.item.front());
    out += '>';
  }
}
}  // namespace

std::string described(const Type& type) {
  std::string out;
  describe(out, type);
  return out;
}

namespace {
std::uint64_t fnv1a(std::string_view text) {
  constexpr std::uint64_t kBasis = 14695981039346656037U;
  constexpr std::uint64_t kPrime = 1099511628211U;
  std::uint64_t hash = kBasis;
  for (const char byte : text) {
    hash = (hash ^ static_cast<std::uint8_t>(byte)) * kPrime;
  }
  return hash;
}
}  // namespace

std::uint64_t type_hash(const Type& type) { return fnv1a(described(type)); }

std::uint64_t type_hash(const TypeTable& types) {
  std::string all;
  for (const auto& [name, type] : types) {
    all += described(type) + '\n';
  }
  return fnv1a(all);
}

std::vector<std::string> detail::split_names(std::string_view listed) {
  std::vector<std::string> names;
  for (const auto part : std::views::split(listed, ',')) {
    const std::string_view name{part};
    const std::size_t from = name.find_first_not_of(' ');
    names.emplace_back(name.substr(from, name.find_last_not_of(' ') + 1 - from));
  }
  return names;
}

std::string detail::out_of_range(std::int64_t held, const Type& type) {
  return std::format("holds {}, not an int from {} to {}", held, type.least, type.most);
}

std::string detail::in_field(std::string_view name, std::string_view what) {
  // The innermost one says whether the whole path names a field or an item.
  for (const std::string_view inner : {"field '", "item '"}) {
    if (what.starts_with(inner)) {
      what.remove_prefix(inner.size());
      return std::format("{}{}{}{}", inner, name, what.starts_with('[') ? "" : ".", what);
    }
  }
  return std::format("{} '{}' {}", name.starts_with('[') ? "item" : "field", name, what);
}

namespace {
template <class... Fn>
struct Overloaded : Fn... {
  using Fn::operator()...;
};

// A duration's units, longest first, in nanoseconds.
constexpr std::array<std::pair<std::string_view, std::int64_t>, 6> kUnits{{
    {"h", 3'600'000'000'000},
    {"min", 60'000'000'000},
    {"s", 1'000'000'000},
    {"ms", 1'000'000},
    {"us", 1'000},
    {"ns", 1},
}};
constexpr std::string_view kDigits = "0123456789";

// The number a text of digits is, with a sign in front if `sign` is set.
std::optional<std::int64_t> whole(std::string_view text, bool sign = false) {
  std::int64_t number = 0;
  const std::string_view digits = text.substr(sign && text.starts_with('-') ? 1 : 0);
  if (digits.empty() || digits.find_first_not_of(kDigits) != std::string_view::npos ||
      std::from_chars(std::to_address(text.begin()), std::to_address(text.end()), number).ec !=
          std::errc{}) {
    return std::nullopt;
  }
  return number;
}

// The longest unit that counts it whole: 90s, not 1min and a half.
std::string text_of(Duration length) {
  const auto* unit = std::ranges::find_if(
      kUnits, [&](const auto& each) { return length.count() % each.second == 0; });
  return length.count() == 0 ? "0s"
                             : std::format("{}{}", length.count() / unit->second, unit->first);
}
std::optional<Duration> duration_from(std::string_view text) {
  const std::size_t digits = text.find_first_not_of(kDigits, text.starts_with('-') ? 1 : 0);
  const auto* unit = std::ranges::find(kUnits, text.substr(std::min(digits, text.size())),
                                       &std::pair<std::string_view, std::int64_t>::first);
  const std::optional<std::int64_t> count = whole(text.substr(0, digits), true);
  if (unit == kUnits.end() || !count) {
    return std::nullopt;
  }
  // Every count a Duration can hold, its least included.
  if (*count > Duration::max().count() / unit->second ||
      *count < Duration::min().count() / unit->second) {
    return std::nullopt;
  }
  return Duration{*count * unit->second};
}

// A time as whole seconds since 1970 and the nanoseconds after them. Its least and its most are
// compared in this form, where no sum can overflow.
constexpr std::int64_t kSecond = 1'000'000'000;
std::pair<std::int64_t, std::int64_t> split(Time time) {
  const std::int64_t count = time.time_since_epoch().count();
  const std::int64_t after = ((count % kSecond) + kSecond) % kSecond;
  return {(count / kSecond) - (count % kSecond < 0 ? 1 : 0), after};
}

// Seconds are written with as many decimals as they have, up to nine. Worked from the split
// form: the library's own formatting overflows at the least time.
std::string text_of(Time time) {
  constexpr std::int64_t kDay = 86'400;
  const auto [since, nanos] = split(time);
  const std::int64_t clock = ((since % kDay) + kDay) % kDay;  // seconds into its day
  using namespace std::chrono;
  const year_month_day date{sys_days{days{static_cast<int>((since - clock) / kDay)}}};
  std::string text =
      std::format("{:04}-{:02}-{:02}T{:02}:{:02}:{:02}.{:09}", static_cast<int>(date.year()),
                  static_cast<unsigned>(date.month()), static_cast<unsigned>(date.day()),
                  clock / 3600, clock / 60 % 60, clock % 60, nanos);
  text.erase(text.find_last_not_of('0') + 1);
  text.erase(text.find_last_not_of('.') + 1);
  return text + "Z";
}
std::optional<Time> time_from(std::string_view text) {
  constexpr std::string_view kLayout = "0000-00-00T00:00:00";
  constexpr std::size_t kMostDecimals = 9;
  std::string layout{text.substr(0, kLayout.size())};
  std::ranges::replace_if(layout, [](char each) { return kDigits.contains(each); }, '0');
  std::string_view decimals = text.substr(std::min(kLayout.size(), text.size()));
  if (layout != kLayout || !decimals.ends_with('Z')) {
    return std::nullopt;
  }
  decimals.remove_suffix(1);
  std::int64_t nanos = 0;
  if (!decimals.empty()) {
    const std::optional<std::int64_t> given = whole(decimals.substr(1));
    if (decimals.front() != '.' || decimals.size() > kMostDecimals + 1 || !given) {
      return std::nullopt;
    }
    nanos = *given;
    for (std::size_t place = decimals.size() - 1; place < kMostDecimals; ++place) {
      nanos *= 10;
    }
  }
  const auto part = [&](std::size_t from, std::size_t count) {
    return static_cast<unsigned>(whole(text.substr(from, count)).value_or(0));
  };
  using namespace std::chrono;
  const year_month_day date{year{static_cast<int>(part(0, 4))}, month{part(5, 2)}, day{part(8, 2)}};
  const std::array clock{part(11, 2), part(14, 2), part(17, 2)};
  if (!date.ok() || clock[0] > 23 || clock[1] > 59 || clock[2] > 59) {
    return std::nullopt;
  }
  // Nanoseconds in 64 bits reach from 1677-09-21 to 2262-04-11, to the nanosecond.
  const sys_seconds second =
      sys_days{date} + hours{clock[0]} + minutes{clock[1]} + seconds{clock[2]};
  const std::int64_t since = second.time_since_epoch().count();
  if (const std::pair given{since, nanos};
      given < split(Time::min()) || given > split(Time::max())) {
    return std::nullopt;
  }
  // Before 1970 the sum is taken from the second after, or its first step could overflow.
  return Time{Duration{since < 0 ? ((since + 1) * kSecond) + (nanos - kSecond)
                                 : (since * kSecond) + nanos}};
}

std::string text_of(const Id& uuid) {
  std::string text;
  for (std::size_t at = 0; at < uuid.bytes.size(); ++at) {
    text += std::format("{}{:02x}", at == 4 || at == 6 || at == 8 || at == 10 ? "-" : "",
                        uuid.bytes.at(at));
  }
  return text;
}
std::optional<Id> id_from(std::string_view text) {
  constexpr std::string_view kLayout = "00000000-0000-0000-0000-000000000000";
  constexpr std::string_view kHex = "0123456789abcdefABCDEF";
  std::string digits;
  for (std::size_t at = 0; at < text.size() && text.size() == kLayout.size(); ++at) {
    if (kLayout.at(at) == '0' && kHex.contains(text.at(at))) {
      digits += text.at(at);
    } else if (kLayout.at(at) != text.at(at)) {
      return std::nullopt;
    }
  }
  Id uuid;
  if (digits.size() != 2 * uuid.bytes.size()) {
    return std::nullopt;
  }
  for (std::size_t at = 0; at < uuid.bytes.size(); ++at) {
    uuid.bytes.at(at) = static_cast<std::uint8_t>(std::stoi(digits.substr(2 * at, 2), nullptr, 16));
  }
  return uuid;
}

std::string text_of(double number) {
  if (std::isnan(number)) {
    return ".nan";
  }
  if (std::isinf(number)) {
    return number < 0 ? "-.inf" : ".inf";
  }
  const std::string text = std::format("{}", number);
  return text.find_first_of(".e") == std::string::npos ? text + ".0" : text;
}
std::string text_of(const std::string& text) {
  std::string quoted = "\"";
  for (const char each : text) {
    constexpr std::string_view kBreaks = "\n\r\t";
    constexpr std::array<std::string_view, 3> kEscapes{"\\n", "\\r", "\\t"};
    if (const std::size_t found = kBreaks.find(each); found != std::string_view::npos) {
      quoted += kEscapes.at(found);
    } else {
      quoted += each == '"' || each == '\\' ? std::format("\\{}", each) : std::string{each};
    }
  }
  return quoted + "\"";
}
}  // namespace

std::string to_text(const Value& value) {
  return std::visit(Overloaded{
                        [](std::monostate /*nothing*/) -> std::string { return "~"; },
                        [](bool flag) -> std::string { return flag ? "true" : "false"; },
                        [](std::int64_t number) -> std::string { return std::to_string(number); },
                        [](const List& list) -> std::string {
                          std::string items;
                          for (const Value& item : list) {
                            items += (items.empty() ? "" : ", ") + to_text(item);
                          }
                          return "[" + items + "]";
                        },
                        [](const Record& record) -> std::string {
                          std::string fields;
                          for (const Field& field : record) {
                            fields += (fields.empty() ? "" : ", ") + field.name + ": " +
                                      to_text(field.value);
                          }
                          return "{" + fields + "}";
                        },
                        [](const std::string& text) -> std::string {
                          return text_of(text.starts_with('$') ? "$" + text : text);
                        },
                        [](const auto& scalar) -> std::string { return text_of(scalar); },
                    },
                    static_cast<const detail::Shapes&>(value));
}

namespace {
// Each of these makes a value the type's own form where it is, and returns why it cannot, or
// nothing. A value that does not fit may be left half changed.
std::string fit(Value& value, const Type& type);

// A text is quoted back, and a struct that got another shape is told its fields.
std::string wrong_shape(const Value& value, const Type& type) {
  const auto* text = std::get_if<std::string>(&value);
  return std::format(
      "holds {}, not the {} wanted{}", text != nullptr ? text_of(*text) : shape_name(value),
      type_name(type),
      type.kind == Type::Struct ? ": its fields are " + joined(field_names(type), ", ") : "");
}

std::string fit(List& list, const Type& item) {
  for (std::size_t at = 0; at < list.size(); ++at) {
    if (const std::string wrong = fit(list[at], item); !wrong.empty()) {
      return detail::in_field(std::format("[{}]", at), wrong);
    }
  }
  return "";
}

// Why a record with a field too many does not fit: a field the type lacks, or one given twice.
std::string stray(const Record& record, const Type& type) {
  for (const Field& field : record) {
    if (!std::ranges::contains(type.fields, field.name, &FieldSpec::name)) {
      return std::format("holds a field '{}', not one of {}: {}", field.name, type.name,
                         joined(field_names(type), ", "));
    }
    if (std::ranges::count(record, field.name, &Field::name) > 1) {
      return std::format("holds field '{}' twice", field.name);
    }
  }
  return "holds a field too many";
}

std::string required(const Value& fallback) {
  if (const auto* number = std::get_if<double>(&fallback)) {
    return std::isnan(*number) ? "is required" : "";
  }
  if (const auto* record = std::get_if<Record>(&fallback)) {
    for (const Field& field : *record) {
      if (const std::string missing = required(field.value); !missing.empty()) {
        return detail::in_field(field.name, missing);
      }
    }
  }
  return "";
}

// The type's fields in their order, each as given or else its default.
std::string fit(Record& record, const Type& type) {
  if (!std::ranges::equal(record, type.fields, {}, &Field::name, &FieldSpec::name)) {
    Record ordered;
    ordered.reserve(type.fields.size());
    std::size_t used = 0;
    std::string missing;
    for (const FieldSpec& field : type.fields) {
      ordered.push_back({.name = field.name, .value = {}});
      if (const auto given = std::ranges::find(record, field.name, &Field::name);
          given != record.end()) {
        ordered.back().value = std::move(given->value);
        ++used;
      } else {
        ordered.back().value = field.fallback;
        if (const std::string wanted = required(field.fallback);
            missing.empty() && !wanted.empty()) {
          missing = detail::in_field(field.name, wanted);
        }
      }
    }
    // A field that does not fit is told before one too many.
    std::string wrong = fit(ordered, type);
    if (wrong.empty() && used != record.size()) {
      wrong = stray(record, type);
    }
    if (wrong.empty()) {
      wrong = std::move(missing);
    }
    record = std::move(ordered);
    return wrong;
  }
  for (std::size_t at = 0; at < record.size(); ++at) {
    if (const std::string wrong = fit(record[at].value, type.fields[at].type); !wrong.empty()) {
      return detail::in_field(record[at].name, wrong);
    }
  }
  return "";
}

// What an id, a time or a duration looks like, to say to whoever wrote something else.
std::string_view like(Type::Kind kind) {
  if (kind == Type::Id) {
    return "an id such as 123e4567-e89b-12d3-a456-426614174000";
  }
  return kind == Type::Time ? "a time in UTC that ends in Z, such as 2026-12-16T05:19:17Z"
                            : "a duration such as 90s: a whole count and ns, us, ms, s, min or h";
}
// An id, a time or a duration, which may have come as its text.
std::string fit_text(Value& value, Type::Kind kind) {
  if (value.index() == std::to_underlying(kind) + 1U) {
    return "";
  }
  const auto* text = std::get_if<std::string>(&value);
  if (text == nullptr) {  // 90, for a duration
    return std::format("holds {}, not {}", shape_name(value), like(kind));
  }
  Value read;
  if (kind == Type::Id) {
    read = id_from(*text);
  } else if (kind == Type::Time) {
    read = time_from(*text);
  } else {
    read = duration_from(*text);
  }
  if (read.index() == 0) {
    return std::format("holds {}, not {}", text_of(*text), like(kind));
  }
  value = std::move(read);
  return "";
}

std::string fit(Value& value, const Type& type) {
  const bool wraps = type.kind == Type::Optional || type.kind == Type::List;
  if (wraps && type.item.empty()) {
    return "is of a malformed type";
  }
  switch (type.kind) {
    case Type::Int:
      if (const auto* number = std::get_if<std::int64_t>(&value);
          number != nullptr && (*number < type.least || *number > type.most)) {
        return detail::out_of_range(*number, type);
      }
      break;
    case Type::Float:  // which may be written without its point
      if (const auto* number = std::get_if<std::int64_t>(&value)) {
        value = static_cast<double>(*number);
      }
      break;
    case Type::Id:
    case Type::Time:
    case Type::Duration:
      return fit_text(value, type.kind);
    case Type::Optional:
      return value.index() == 0 ? "" : fit(value, type.item.front());
    case Type::List: {
      auto* list = std::get_if<List>(&value);
      return list != nullptr ? fit(*list, type.item.front()) : wrong_shape(value, type);
    }
    case Type::Struct: {
      auto* record = std::get_if<Record>(&value);
      return record != nullptr ? fit(*record, type) : wrong_shape(value, type);
    }
    case Type::Enum: {
      const auto* text = std::get_if<std::string>(&value);
      if (text == nullptr) {
        return wrong_shape(value, type);
      }
      return std::ranges::contains(type.symbols, *text)
                 ? ""
                 : std::format("holds {}, not one of {}: {}", text_of(*text), type.name,
                               joined(type.symbols, ", "));
    }
    default:
      break;
  }
  // A scalar is held as the alternative after monostate, in the order of Type::Kind.
  return value.index() == std::to_underlying(type.kind) + 1U ? "" : wrong_shape(value, type);
}
}  // namespace

std::expected<Value, std::string> coerce(Value value, const Type& type) {
  if (std::string wrong = fit(value, type); !wrong.empty()) {
    return std::unexpected{std::move(wrong)};
  }
  return value;
}

namespace {
// The type as a file names it: an int in it, however deep, has all 64 bits. Plugins that share a
// struct's name may differ in an int's width, and which loaded first must not matter.
Type unranged(Type type) {
  const Type whole = Type::Int;
  type.least = whole.least;
  type.most = whole.most;
  std::ranges::transform(type.item, type.item.begin(), unranged);
  for (FieldSpec& field : type.fields) {
    field.type = unranged(std::move(field.type));
  }
  return type;
}

// A struct's fields or an enum's symbols, each as a refusal shows it.
std::vector<std::string> parts(const Type& type) {
  std::vector<std::string> shown = type.symbols;
  for (const FieldSpec& field : type.fields) {
    shown.push_back(
        std::format("{}: {} = {}", field.name, type_name(field.type), to_text(field.fallback)));
  }
  return shown;
}

// Where two types of one name first differ: "field 3 is 'down: float = 0.0', not 'depth: ...'".
std::string difference(const Type& known, const Type& type) {
  if (known.kind != type.kind) {
    return known.kind == Type::Struct ? "it is a struct, not an enum"
                                      : "it is an enum, not a struct";
  }
  const std::vector<std::string> before = parts(known);
  const std::vector<std::string> now = parts(type);
  const auto place =
      static_cast<std::size_t>(std::ranges::mismatch(before, now).in1 - before.begin());
  const std::string which =
      std::format("{} {}", type.kind == Type::Struct ? "field" : "symbol", place + 1);
  if (place == before.size()) {
    return std::format("there is no {}, and this one has '{}'", which, now[place]);
  }
  if (place == now.size()) {
    return std::format("{} is '{}', and this one has no {}", which, before[place], which);
  }
  return std::format("{} is '{}', not '{}'", which, before[place], now[place]);
}

// Adds the structs and enums a type uses. One name is one description, whoever declares it. The
// inner ones go first, so a clash is told of the type that has it and not of one around it.
void learn(TypeTable& types, const Type& type) {
  for (const Type& item : type.item) {
    learn(types, item);
  }
  for (const FieldSpec& field : type.fields) {
    learn(types, field.type);
  }
  if (!type.name.empty()) {
    const Type& known = types.emplace(type.name, unranged(type)).first->second;
    if (known != type) {
      throw std::invalid_argument(std::format("type '{}' is already registered, where {}",
                                              type.name, difference(known, type)));
    }
  }
}
}  // namespace

void Registry::add(NodeManifest manifest) {
  check(manifest);
  require(find_node(manifest.name) == nullptr,
          "node '" + manifest.name + "' is already registered");
  TypeTable types = types_;
  for (const Port& port : manifest.ports) {
    learn(types, port.type);
  }
  nodes_.push_back(std::move(manifest));
  types_ = std::move(types);
}

void Registry::add(IoManifest manifest) {
  check(manifest);
  require(!std::ranges::contains(ios_, manifest.name, &IoManifest::name),
          "io '" + manifest.name + "' is already registered");
  TypeTable types = types_;
  for (const auto* keys : {&manifest.telemetry, &manifest.commands}) {
    for (const Key& key : *keys) {
      learn(types, key.type);
    }
  }
  ios_.push_back(std::move(manifest));
  types_ = std::move(types);
}

void Registry::add(LinkManifest manifest) {
  require(!manifest.name.empty() && manifest.make, "link manifest needs a name and a factory");
  require(!std::ranges::contains(links_, manifest.name, &LinkManifest::name),
          "link '" + manifest.name + "' is already registered");
  links_.push_back(std::move(manifest));
}

std::string_view unmet(const Port& port, const Value& value) {
  if (port.check == nullptr || value.index() == 0) {
    return "";
  }
  try {
    return port.check(value);
  } catch (const std::exception&) {
    return "a value its check can read: the check threw";
  }
}

std::string detail::no_value(const Port& port, const Reading& reading) {
  std::string why = std::format("input port '{}' has no value", port.name);
  if (reading.key != nullptr) {
    why += std::format(": key '{}' ", reading.key->name);
    why += reading.tick == 0 ? "was never written"
                             : std::format("was written {:.2f} s ago and is good for {} s",
                                           reading.age, reading.key->max_age_s);
  }
  return why;
}

const NodeManifest* Registry::find_node(std::string_view name) const {
  const auto found = std::ranges::find(nodes_, name, &NodeManifest::name);
  return found == nodes_.end() ? nullptr : &*found;
}

}  // namespace poseidon
