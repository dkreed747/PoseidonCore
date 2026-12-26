#include "poseidon/core/authority.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <ranges>
#include <utility>
#include <variant>

#include "poseidon/core/yaml.hpp"
#include "poseidon/triton/principal.hpp"
#include "poseidon/triton/proof.hpp"
#include "poseidon/value.hpp"

namespace poseidon {
namespace authority {

struct Listed {
  std::string name;
  std::string role;
  std::optional<std::int64_t> number;
  std::optional<std::string> key;
};
POSEIDON_STRUCT(Listed, "authority.Principal", name, role, number, key)
struct File {
  double lease_seconds = Roster{}.lease_seconds;
  std::vector<Listed> principals;
  std::optional<std::vector<std::string>> succession;
  bool trust_names = false;
};
POSEIDON_STRUCT(File, "authority.File", lease_seconds, principals, succession, trust_names)

}  // namespace authority

namespace {
using authority::File;

constexpr double kLeastLease = 3;
constexpr double kMostLease = 3600;
constexpr std::int64_t kLeastNumber = 1;
constexpr std::int64_t kMostNumber = 254;
constexpr std::array<std::pair<std::string_view, Role>, 3> kRoles{
    {{"observer", Role::Observer}, {"operator", Role::Operator}, {"supervisor", Role::Supervisor}}};

constexpr std::string_view kExample =
    ". A principal is written `- { name: station-1, role: operator, key: ... }`, under "
    "`principals:`. "
    "Quote a name that is a number";

constexpr std::string_view kAsker = "the principal of the request";

Role role_in(const Roster& roster, std::string_view name) {
  const auto found = roster.principals.find(name);
  return found == roster.principals.end() ? Role::Observer : found->second;
}
bool succeeds(const Roster& roster, std::string_view name) {
  const Role role = role_in(roster, name);
  return role == Role::Supervisor ||
         (role == Role::Operator &&
          (!roster.succession || std::ranges::contains(*roster.succession, name)));
}

std::string unprovable(Roster& roster, bool trust_names) {
  roster.trust_names = trust_names;
  const auto wrong = std::ranges::find(roster.keys, "", &decltype(roster.keys)::value_type::second);
  if (wrong != roster.keys.end()) {
    return std::format("gives '{}' a key that is not {}", wrong->first, triton::kKeyRule);
  }
  if (trust_names) {
    return roster.keys.empty()
               ? std::string{}
               : std::format(
                     "says trust_names and gives '{}' a key, which nobody would then have to prove",
                     roster.keys.begin()->first);
  }
  const auto names = std::views::keys(roster.principals);
  const auto keyless = std::ranges::find_if(names, [&roster](const std::string& name) {
    return role_in(roster, name) >= Role::Operator && !roster.keys.contains(name);
  });
  return keyless == names.end()
             ? std::string{}
             : std::format(
                   "lists '{}' without a key, so nobody could prove that name. `poseidon key` "
                   "makes one. Or write `trust_names: true`, and whoever reaches this Core "
                   "commands "
                   "it under any name",
                   *keyless);
}

std::string fill(Roster& roster, File file) {
  if (std::clamp(file.lease_seconds, kLeastLease, kMostLease) != file.lease_seconds) {
    return std::format("needs a lease_seconds from {} to {}", kLeastLease, kMostLease);
  }
  roster.lease_seconds = file.lease_seconds;
  for (const auto& [name, role, number, key] : file.principals) {
    if (!triton::is_principal(name)) {
      return std::format("names a principal '{}': a name is {}", name, triton::kPrincipalRule);
    }
    const auto* const known = std::ranges::find(kRoles, role, &decltype(kRoles)::value_type::first);
    if (known == kRoles.end()) {
      return std::format("gives '{}' the role '{}', not observer, operator or supervisor", name,
                         role);
    }
    if (!roster.principals.emplace(name, known->second).second) {
      return std::format("lists '{}' twice", name);
    }
    if (key) {
      roster.keys.emplace(name, triton::key_from(*key).value_or(""));
    }
    if (!number) {
      continue;
    }
    if (std::clamp(*number, kLeastNumber, kMostNumber) != *number) {
      return std::format("gives '{}' the number {}, not one from {} to {}", name, *number,
                         kLeastNumber, kMostNumber);
    }
    const auto same =
        std::ranges::find(roster.numbers, *number, &decltype(roster.numbers)::value_type::second);
    if (same != roster.numbers.end()) {
      return std::format("gives '{}' and '{}' the number {}", same->first, name, *number);
    }
    roster.numbers.emplace(name, static_cast<std::uint8_t>(*number));
  }
  const auto commands = [&roster](const std::string& name) {
    return role_in(roster, name) >= Role::Operator;
  };
  const auto names = std::views::keys(roster.principals);
  const auto commanders = std::ranges::count_if(names, commands);
  if (commanders == 0) {
    return std::format("lists no operator and no supervisor, so nobody could command{}", kExample);
  }
  if (file.succession) {
    if (file.succession->empty()) {
      return "has an empty succession: leave it out to let any operator take a lapsed lease";
    }
    if (const auto stray = std::ranges::find_if_not(*file.succession, commands);
        stray != file.succession->end()) {
      return std::format(
          "has '{}' in the succession, who is not listed as an operator or a "
          "supervisor",
          *stray);
    }
  }
  if (std::string why = unprovable(roster, file.trust_names); !why.empty()) {
    return why;
  }
  roster.succession = std::move(file.succession);
  const auto follows = [&roster](const std::string& name) { return succeeds(roster, name); };
  if (commanders > 1 && std::ranges::count_if(names, follows) == 1) {
    return std::format(
        "lets nobody take over from '{}' once it has gone silent: name another in the succession",
        *std::ranges::find_if(names, follows));
  }
  return {};
}

}  // namespace

std::expected<Roster, std::string> roster_from_yaml(std::string_view text) {
  auto read = binding_from_yaml(text);
  if (!read) {
    return std::unexpected{read.error()};
  }
  auto* written = std::get_if<Value>(&*read);
  if (written == nullptr) {
    return std::unexpected{std::format("is not a map with the principals{}", kExample)};
  }
  if (auto* fields = std::get_if<Record>(written)) {
    for (auto& [name, value] : *fields) {
      if (name == "succession" && std::holds_alternative<std::monostate>(value)) {
        value = List{};
      }
    }
  }
  const auto fitted = coerce(*written, type_of<File>());
  if (!fitted) {
    const std::string& why = fitted.error();
    const bool elsewhere = why.contains("'lease_seconds'") || why.contains("'succession'");
    return std::unexpected{why + (elsewhere ? "" : std::string{kExample})};
  }
  Roster roster;
  if (std::string wrong = fill(roster, from_value<File>(*fitted)); !wrong.empty()) {
    return std::unexpected{std::move(wrong)};
  }
  return roster;
}

std::string Authority::barred(std::string_view name, std::string_view other) const {
  if (role_in(roster_, name) >= Role::Operator) {
    return {};
  }
  if (roster_.principals.empty()) {
    return "this Core has no authority file, so it takes reads and stops only: name one with "
           "'authority' in the 'core' map of its platform file";
  }
  if (name.empty()) {
    return "the request names no principal, so it may read and stop only";
  }
  return std::format("{} is not listed as an operator here, so it may read and stop only",
                     triton::is_principal(name) ? std::format("'{}'", name) : other);
}

void Authority::heard(std::string_view name, Time now) {
  if (name == holder_) {
    heard_ = std::max(heard_, now);
  }
}

Authority::Lease Authority::lease(Time now) const {
  if (holder_.empty()) {
    return Lease::Unheld;
  }
  return now - heard_ > lease_length() ? Lease::Lapsed : Lease::Held;
}

std::string Authority::refused(std::string_view name, Time now) const {
  if (std::string why = barred(name, kAsker); !why.empty()) {
    return why;
  }
  if (holder_.empty()) {
    return "nobody holds control of this Core: take it first";
  }
  if (holder_ == name) {
    return {};
  }
  if (std::string why = kept_from(name, now); !why.empty()) {
    return why;
  }
  return std::format("'{}' holds control of this Core{}: take it first", holder_,
                     lease(now) == Lease::Lapsed ? " but has gone silent" : "");
}

std::string Authority::kept_from(std::string_view name, Time now) const {
  const Role holds = role_in(roster_, holder_);
  if (holder_.empty() || holder_ == name || role_in(roster_, name) > holds) {
    return {};
  }
  const bool next = succeeds(roster_, name);
  if (lease(now) == Lease::Lapsed) {
    return next
               ? std::string{}
               : std::format("'{}' has gone silent, and '{}' is not in the succession of this Core",
                             holder_, name);
  }
  return std::format("'{}' holds control of this Core. It can pass it on{}{}", holder_,
                     holds == Role::Operator ? ", or a supervisor can take it" : "",
                     next ? std::format(", or '{}' can take it once '{}' has been silent for {} s",
                                        name, holder_, roster_.lease_seconds)
                          : "");
}

std::string Authority::hand(std::string_view from, std::string_view next, Time now) {
  std::string why = barred(from, kAsker);
  if (!why.empty()) {
    return why;
  }
  if (next.empty() && holder_.empty()) {
    return {};
  }
  if (from != next && from != holder_) {
    return "only the holder passes control on or gives it up";
  }
  if (from == next) {
    why = kept_from(from, now);
  } else if (!next.empty()) {
    why = barred(next, "the name to pass control to");
  }
  if (!why.empty()) {
    return why;
  }
  heard_ = holder_ == next ? std::max(heard_, now) : now;
  holder_ = next;
  return {};
}

}  // namespace poseidon
