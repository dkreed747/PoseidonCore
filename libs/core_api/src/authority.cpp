#include "poseidon/core/authority.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <utility>
#include <variant>

#include "poseidon/core/yaml.hpp"
#include "poseidon/value.hpp"

namespace poseidon {
namespace authority {

// The file as it is written. A role is a string here, as `operator` can be no symbol of a C++ enum.
struct Listed {
  std::string name;
  std::string role;
};
POSEIDON_STRUCT(Listed, "authority.Principal", name, role)
struct File {
  double lease_seconds = Roster{}.lease_seconds;
  std::vector<Listed> principals;
  std::optional<std::vector<std::string>> succession;
};
POSEIDON_STRUCT(File, "authority.File", lease_seconds, principals, succession)

}  // namespace authority

namespace {
using authority::File;

constexpr std::size_t kMaxName = 64;
constexpr double kLeastLease = 3;  // seconds: a client renews with each summary, one a second
constexpr double kMostLease = 3600;
constexpr std::array<std::pair<std::string_view, Role>, 3> kRoles{
    {{"observer", Role::Observer}, {"operator", Role::Operator}, {"supervisor", Role::Supervisor}}};

bool is_name(std::string_view text) {
  constexpr std::string_view kLetters =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-";
  return !text.empty() && text.size() <= kMaxName &&
         text.find_first_not_of(kLetters) == std::string_view::npos;
}

// What is wrong with a file whose fields all have their types, or nothing. Fills in the roster.
std::string fill(Roster& roster, File file) {
  if (std::clamp(file.lease_seconds, kLeastLease, kMostLease) != file.lease_seconds) {  // NaN too
    return std::format("needs a lease_seconds from {} to {}", kLeastLease, kMostLease);
  }
  roster.lease_seconds = file.lease_seconds;
  for (const auto& [name, role] : file.principals) {
    if (!is_name(name)) {
      return std::format("names a principal '{}': a name is 1 to {} letters, digits, _ and -", name,
                         kMaxName);
    }
    const auto* const known = std::ranges::find(kRoles, role, &decltype(kRoles)::value_type::first);
    if (known == kRoles.end()) {
      return std::format("gives '{}' the role '{}', not observer, operator or supervisor", name,
                         role);
    }
    if (!roster.principals.emplace(name, known->second).second) {
      return std::format("lists '{}' twice", name);
    }
  }
  const auto commands = [&roster](const std::string& name) {
    const auto found = roster.principals.find(name);
    return found != roster.principals.end() && found->second >= Role::Operator;
  };
  if (std::ranges::none_of(roster.principals,
                           [&](const auto& each) { return commands(each.first); })) {
    return "lists no operator and no supervisor, so nobody could command";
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
  roster.succession = std::move(file.succession);
  return {};
}

}  // namespace

std::expected<Roster, std::string> roster_from_yaml(std::string_view text) {
  const auto read = binding_from_yaml(text);
  if (!read) {
    return std::unexpected{read.error()};
  }
  const auto* written = std::get_if<Value>(&*read);
  if (written == nullptr) {
    return std::unexpected{"is not a map with the principals"};
  }
  const auto fitted = coerce(*written, type_of<File>());
  if (!fitted) {
    return std::unexpected{fitted.error()};
  }
  Roster roster;
  if (std::string wrong = fill(roster, from_value<File>(*fitted)); !wrong.empty()) {
    return std::unexpected{std::move(wrong)};
  }
  return roster;
}

Role Authority::role(std::string_view name) const {
  const auto found = roster_.principals.find(name);
  return found == roster_.principals.end() ? Role::Observer : found->second;
}

std::string Authority::barred(std::string_view name) const {
  if (role(name) >= Role::Operator) {
    return {};
  }
  if (roster_.principals.empty()) {
    return "this Core has no authority file, so it takes reads and stops only";
  }
  if (name.empty()) {
    return "the request names no principal, so it may read and stop only";
  }
  return std::format("'{}' is not listed as an operator here, so it may read and stop only", name);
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

std::string Authority::refused(std::string_view name) const {
  if (std::string why = barred(name); !why.empty()) {
    return why;
  }
  if (holder_.empty()) {
    return "nobody holds control of this Core: take it first";
  }
  return holder_ == name ? std::string{} : std::format("'{}' holds control of this Core", holder_);
}

std::string Authority::kept_from(std::string_view name, Time now) const {
  if (holder_.empty() || holder_ == name || role(name) > role(holder_)) {
    return {};
  }
  if (lease(now) != Lease::Lapsed) {
    return std::format(
        "'{}' holds control of this Core. It can pass it on, and a higher role can take it",
        holder_);
  }
  if (roster_.succession && !std::ranges::contains(*roster_.succession, name)) {
    return std::format("'{}' has gone silent, and '{}' is not in the succession of this Core",
                       holder_, name);
  }
  return {};
}

std::string Authority::hand(std::string_view from, std::string_view next, Time now) {
  std::string why = barred(from);
  if (why.empty() && from == next) {
    why = kept_from(from, now);
  } else if (why.empty() && holder_ != from && !(next.empty() && holder_.empty())) {
    why = "only the holder passes control on or gives it up";
  } else if (why.empty() && !next.empty()) {
    why = barred(next);
  }
  if (why.empty()) {
    holder_ = next;
    heard_ = now;
  }
  return why;
}

}  // namespace poseidon
