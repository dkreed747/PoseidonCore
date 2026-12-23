#pragma once

#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace poseidon {

// What a principal may do. Each may do what those before it may.
enum class Role : std::uint8_t {
  Observer,   // read, as everyone may
  Operator,   // hold control, and then start and edit
  Supervisor  // take control from an operator at any time
};

// Who may command this Core, as the authority file says. The shortest one:
//
//   principals:
//     - { name: station-1, role: operator }
//
// And one with everything:
//
//   lease_seconds: 10            # control lapses after this long without a word from its holder
//   principals:
//     - { name: station-1, role: operator }
//     - { name: station-2, role: operator }
//     - { name: lead, role: supervisor }
//   succession: [station-2]      # the operators who may take lapsed control. Left out: all
//
// A supervisor may always take lapsed control. A file is refused if it leaves nobody to take over
// from one of its principals, unless that is the only one that may command.
//
// A name is 1 to 64 letters, digits, `_` and `-`, and not `nobody`. Nothing proves it yet: a client
// that says it is `lead` is taken for `lead`.
struct Roster {
  double lease_seconds = 10;
  std::map<std::string, Role, std::less<>> principals;
  std::optional<std::vector<std::string>> succession;
};
// The roster, or why the text is not one, in words that follow the file's name.
std::expected<Roster, std::string> roster_from_yaml(std::string_view text);

// Who holds control of this Core, by the rules of ADR 0003. One principal at a time, for as long as
// it is heard from. A holder whose lease has lapsed still has control until another takes it, and
// any request of its own renews the lease. A stop asks nothing here: anyone may stop, always.
//
// It reads no clock: `now` is what the caller says.
class Authority {
 public:
  using Time = std::chrono::steady_clock::time_point;
  enum class Lease : std::uint8_t { Unheld, Held, Lapsed };

  // An empty roster, of a Core without an authority file, lets nobody command.
  explicit Authority(Roster roster) : roster_{std::move(roster)} {}

  // This principal sent a request at that time. Before a call with a `now`, tell all that arrived
  // by then, also what still waits for its answer. Else control is taken from a holder that did
  // speak in time.
  void heard(std::string_view name, Time now);
  // Why this principal may not start, edit, save or delete now, or nothing if it may.
  [[nodiscard]] std::string refused(std::string_view name, Time now) const;
  // Gives control to `next` at the word of `from`: to itself is to take it, to another to pass it
  // on, and to nobody, which is empty, to give it up. Returns why not, or nothing once it is done.
  std::string hand(std::string_view from, std::string_view next, Time now);

  // Empty: nobody.
  [[nodiscard]] const std::string& holder() const { return holder_; }
  [[nodiscard]] Lease lease(Time now) const;
  [[nodiscard]] std::chrono::duration<double> lease_length() const {
    return std::chrono::duration<double>{roster_.lease_seconds};
  }

 private:
  // Why this principal may never hold control, or nothing. A name that breaks the rules for names
  // is not repeated, for it comes off the network: `other` stands for it.
  [[nodiscard]] std::string barred(std::string_view name, std::string_view other) const;
  // Why it may not take control for itself now, or nothing.
  [[nodiscard]] std::string kept_from(std::string_view name, Time now) const;

  Roster roster_;
  std::string holder_;
  Time heard_;  // the last request of the holder
};

}  // namespace poseidon
