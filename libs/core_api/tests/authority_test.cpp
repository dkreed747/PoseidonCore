#include "poseidon/core/authority.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace std::chrono_literals;
using poseidon::Authority;
using poseidon::Role;
using poseidon::Roster;
using poseidon::roster_from_yaml;

constexpr const char* kFile = R"(
lease_seconds: 20
principals:
  - { name: station-1, role: operator }
  - { name: station-2, role: operator }
  - { name: station-3, role: operator }
  - { name: lead, role: supervisor }
  - { name: second-lead, role: supervisor }
  - { name: screen, role: observer }
succession: [station-2]
)";

Roster roster(const std::string& text) {
  auto read = roster_from_yaml(text);
  EXPECT_TRUE(read.has_value()) << read.error_or("");
  return read.value_or(Roster{});
}
std::string refusal(const std::string& text) { return roster_from_yaml(text).error_or(""); }
// A file with one operator, and this below it.
std::string with(const std::string& more) {
  return "principals: [{ name: a, role: operator }]\n" + more;
}

// Control of a Core with the file above, at a time the test moves on.
struct AuthorityTest : testing::Test {
  std::string take(const std::string& name) { return authority.hand(name, name, now); }
  std::string pass(const std::string& from, const std::string& next) {
    return authority.hand(from, next, now);
  }
  [[nodiscard]] bool commands(const std::string& name) const {
    return authority.refused(name, now).empty();
  }

  Authority authority{roster(kFile)};
  Authority::Time now{1h};
};

TEST(Roster, ReadsTheAuthorityFile) {
  const Roster read = roster(kFile);
  EXPECT_EQ(read.lease_seconds, 20);
  EXPECT_EQ(read.principals.size(), 6);
  EXPECT_EQ(read.principals.at("station-1"), Role::Operator);
  EXPECT_EQ(read.principals.at("lead"), Role::Supervisor);
  EXPECT_EQ(read.principals.at("screen"), Role::Observer);
  EXPECT_EQ(read.succession, std::vector<std::string>{"station-2"});

  const Roster least = roster(with(""));
  EXPECT_EQ(least.lease_seconds, 10);
  EXPECT_EQ(least.succession, std::nullopt);
}

TEST(Roster, SaysWhatIsWrongWithAFile) {
  for (const auto& [text, why] : std::vector<std::pair<std::string, std::string>>{
           {"", "is not a map with the principals. A principal is written `- { name: station-1"},
           {"[", "is no value"},
           {"- a", "holds a list"},
           {"lease_seconds: 5", "lists no operator"},
           {"principals:",
            "holds nothing, not the list<authority.Principal> wanted. A principal is"},
           {"principals: [a]", "A principal is written"},
           {"principals: [{ name: a, role: observer }]", "lists no operator"},
           {"principals: [{ name: a, role: admin }]", "gives 'a' the role 'admin'"},
           {"principals: [{ name: a }]", "gives 'a' the role ''"},
           {"principals: [{ name: a b, role: operator }]", "names a principal 'a b'"},
           {"principals: [{ role: operator }]", "names a principal ''"},
           {"principals: [{ name: 1, role: operator }]", "'principals[0].name' holds an int"},
           {"principals: [{ name: 1, role: operator }]", "Quote a name that is a number"},
           {"principals: [{ name: a.b, role: operator }]", "names a principal 'a.b'"},
           {"principals: [{ name: é, role: operator }]", "names a principal 'é'"},
           {"principals: [{ name: a, rol: operator }]", "holds a field 'rol'"},
           {"principals: [{ name: a, role: operator }, { name: a, role: observer }]",
            "lists 'a' twice"},
           {with("sucession: [a]"), "holds a field 'sucession'"},
           {with("succession: []"), "has an empty succession"},
           {with("succession:"), "has an empty succession"},
           {with("succession: ~"), "has an empty succession"},
           {with("succession: [b]"), "has 'b' in the succession"},
           {with("lease_seconds: 2.9"), "needs a lease_seconds from 3 to 3600"},
           {with("lease_seconds: 3601"), "needs a lease_seconds from 3 to 3600"},
           {with("lease_seconds: .nan"), "needs a lease_seconds from 3 to 3600"}}) {
    EXPECT_NE(refusal(text).find(why), std::string::npos) << text << ": " << refusal(text);
  }
  EXPECT_FALSE(refusal(with("lease_seconds: 10s")).contains("A principal is written"));
  EXPECT_FALSE(refusal(with("succession: b")).contains("A principal is written"));
  EXPECT_EQ(refusal("principals: [{ name: " + std::string(64, 'a') + ", role: operator }]"), "");
  EXPECT_NE(refusal("principals: [{ name: " + std::string(65, 'a') + ", role: operator }]"), "");
}

// Its only successor may be the holder that goes silent.
TEST(Roster, RefusesAFileThatLeavesNobodyToTakeOver) {
  const std::string two = "principals: [{ name: a, role: operator }, { name: b, role: operator }";
  const std::string lead = ", { name: lead, role: supervisor }";
  EXPECT_NE(refusal(two + "]\nsuccession: [b]").find("take over from 'b'"), std::string::npos);
  EXPECT_NE(refusal(two + lead + "]\nsuccession: [lead]").find("from 'lead'"), std::string::npos);
  EXPECT_EQ(refusal(two + "]\nsuccession: [a, b]"), "");
  EXPECT_EQ(refusal(two + lead + "]\nsuccession: [b]"), "");
  EXPECT_EQ(refusal(with("succession: [a]")), "");  // nobody else may command at all
}

TEST_F(AuthorityTest, NobodyCommandsBeforeTakingControl) {
  EXPECT_EQ(authority.lease(now), Authority::Lease::Unheld);
  EXPECT_EQ(authority.refused("station-1", now),
            "nobody holds control of this Core: take it first");
  EXPECT_FALSE(commands("lead"));
  EXPECT_EQ(take("station-1"), "");
  EXPECT_EQ(authority.holder(), "station-1");
  EXPECT_EQ(authority.lease(now), Authority::Lease::Held);
  EXPECT_TRUE(commands("station-1"));
}

// As `take` would be answered: a way on, not only a no.
TEST_F(AuthorityTest, ARefusalSaysHowToGetControl) {
  ASSERT_EQ(take("station-1"), "");
  EXPECT_EQ(authority.refused("station-2", now), take("station-2"));
  EXPECT_EQ(authority.refused("lead", now),
            "'station-1' holds control of this Core: take it first");
  now += 21s;
  EXPECT_EQ(authority.refused("station-2", now),
            "'station-1' holds control of this Core but has gone silent: take it first");
  EXPECT_EQ(authority.refused("station-3", now), take("station-3"));
}

TEST_F(AuthorityTest, WhoIsNoOperatorOnlyReads) {
  for (const std::string name : {"screen", "stranger", ""}) {
    EXPECT_NE(take(name), "") << name;
    EXPECT_FALSE(commands(name)) << name;
    EXPECT_EQ(authority.holder(), "") << name;
  }
  // What came off the network and is no name is not said back.
  EXPECT_EQ(
      take("a\nb"),
      "the principal of the request is not listed as an operator here, so it may read and stop "
      "only");
  ASSERT_EQ(take("station-1"), "");
  EXPECT_NE(pass("station-1", "screen"), "");
  EXPECT_NE(pass("station-1", "stranger"), "");
  EXPECT_TRUE(pass("station-1", "nobody").starts_with("the name to pass control to is not listed"));
  EXPECT_EQ(authority.holder(), "station-1");
}

TEST_F(AuthorityTest, WithoutAFileNobodyCommands) {
  authority = Authority{Roster{}};
  EXPECT_EQ(take("station-1"),
            "this Core has no authority file, so it takes reads and stops only: name one with "
            "'authority' in the 'core' map of its platform file");
  EXPECT_FALSE(commands("station-1"));
  EXPECT_FALSE(commands(""));
}

TEST_F(AuthorityTest, OnlyAHigherRoleTakesControlFromAHolderThatIsHeard) {
  ASSERT_EQ(take("station-1"), "");
  now += 20s;  // to the last moment of the lease
  EXPECT_EQ(
      take("station-2"),
      "'station-1' holds control of this Core. It can pass it on, or a supervisor can take it, "
      "or 'station-2' can take it once 'station-1' has been silent for 20 s");
  EXPECT_EQ(
      take("station-3"),
      "'station-1' holds control of this Core. It can pass it on, or a supervisor can take it");
  EXPECT_EQ(authority.holder(), "station-1");
  EXPECT_EQ(take("lead"), "");
  EXPECT_FALSE(commands("station-1"));
  EXPECT_EQ(take("station-1"), "'lead' holds control of this Core. It can pass it on");
  EXPECT_NE(take("second-lead"), "");
  EXPECT_EQ(authority.holder(), "lead");
}

TEST_F(AuthorityTest, ASuccessorTakesALapsedLease) {
  ASSERT_EQ(take("station-1"), "");
  now += 20s + 1ms;
  EXPECT_EQ(authority.lease(now), Authority::Lease::Lapsed);
  EXPECT_NE(take("station-3"), "");  // an operator, but not in the succession
  EXPECT_EQ(authority.holder(), "station-1");
  EXPECT_EQ(take("station-2"), "");
  EXPECT_EQ(authority.lease(now), Authority::Lease::Held);
  EXPECT_FALSE(commands("station-1"));
}

TEST_F(AuthorityTest, ASupervisorTakesALapsedLeaseWhateverTheSuccession) {
  ASSERT_EQ(take("lead"), "");
  now += 21s;
  EXPECT_NE(take("station-3"), "");
  EXPECT_EQ(take("second-lead"), "");
}

TEST_F(AuthorityTest, TheHolderTakesAgainAndNeverShortensItsLease) {
  ASSERT_EQ(take("station-1"), "");
  now += 10s;
  EXPECT_EQ(take("station-1"), "");  // as a client that repeats itself
  EXPECT_EQ(authority.hand("station-1", "station-1", now - 8s), "");  // answered out of order
  now += 19s;
  EXPECT_EQ(authority.lease(now), Authority::Lease::Held);
  EXPECT_NE(take("station-2"), "");
}

TEST_F(AuthorityTest, WithoutASuccessionAnyOperatorTakesALapsedLease) {
  Roster open = roster(kFile);
  open.succession.reset();
  authority = Authority{std::move(open)};
  ASSERT_EQ(take("lead"), "");
  EXPECT_NE(take("station-3"), "");
  now += 21s;
  EXPECT_NE(take("screen"), "");
  EXPECT_EQ(take("station-3"), "");
}

TEST_F(AuthorityTest, AnyRequestOfTheHolderRenewsTheLeaseAlsoALapsedOne) {
  ASSERT_EQ(take("station-1"), "");
  now += 19s;
  authority.heard("station-1", now);
  authority.heard("station-1", now - 5s);  // one that waited longer sets nothing back
  now += 19s;
  authority.heard("station-2", now);  // somebody else's
  EXPECT_EQ(authority.lease(now), Authority::Lease::Held);
  now += 2s;
  EXPECT_EQ(authority.lease(now), Authority::Lease::Lapsed);
  EXPECT_TRUE(commands("station-1"));  // still the holder: nobody else took control
  authority.heard("station-1", now);
  EXPECT_NE(take("station-2"), "");
}

TEST_F(AuthorityTest, OnlyTheHolderPassesControlOnOrGivesItUp) {
  EXPECT_EQ(pass("station-1", ""), "");  // nobody has it, which is what was asked
  ASSERT_EQ(take("station-1"), "");
  EXPECT_NE(pass("station-2", "station-3"), "");
  EXPECT_NE(pass("lead", "station-3"), "");  // it takes control first
  EXPECT_NE(pass("station-2", ""), "");
  EXPECT_NE(pass("", ""), "");
  EXPECT_EQ(authority.holder(), "station-1");

  now += 19s;
  EXPECT_EQ(pass("station-1", "station-3"), "");
  EXPECT_TRUE(commands("station-3"));
  now += 19s;
  EXPECT_EQ(authority.lease(now), Authority::Lease::Held);  // a lease of its own
  EXPECT_EQ(pass("station-3", ""), "");
  EXPECT_EQ(authority.lease(now), Authority::Lease::Unheld);
  EXPECT_FALSE(commands("station-3"));
  EXPECT_EQ(take("station-1"), "");
}
}  // namespace
