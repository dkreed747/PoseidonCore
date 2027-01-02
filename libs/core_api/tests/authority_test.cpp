#include "poseidon/core/authority.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "poseidon/triton/proof.hpp"

namespace {
using namespace std::chrono_literals;
using poseidon::Authority;
using poseidon::Role;
using poseidon::Roster;
using poseidon::roster_from_yaml;

constexpr const char* kFile = R"(
trust_names: true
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

constexpr const char* kWithAgent = R"(
trust_names: true
lease_seconds: 20
alone_after_seconds: 60
principals:
  - { name: station-1, role: operator }
  - { name: agent, role: observer, act: [library/save], act_alone: [tree/edit, execution/start] }
)";

Roster roster(const std::string& text) {
  auto read = roster_from_yaml(text);
  EXPECT_TRUE(read.has_value()) << read.error_or("");
  return read.value_or(Roster{});
}
std::string refusal(const std::string& text) { return roster_from_yaml(text).error_or(""); }
std::string with(const std::string& more) {
  return "trust_names: true\nprincipals: [{ name: a, role: operator }]\n" + more;
}

struct AuthorityTest : testing::Test {
  std::string take(const std::string& name) { return authority.hand(name, name, now); }
  std::string pass(const std::string& from, const std::string& next) {
    return authority.hand(from, next, now);
  }
  [[nodiscard]] bool commands(const std::string& name) const {
    return authority.refused(name, now).empty();
  }

  void with_agent() { authority = Authority{roster(kWithAgent), now}; }
  [[nodiscard]] bool agent_may(const std::string& operation) const {
    return authority.refused("agent", now, operation).empty();
  }

  Authority::Time now{1h};
  Authority authority{roster(kFile), now};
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

TEST(Roster, APrincipalMayHaveANumber) {
  const Roster read = roster(
      "trust_names: true\nprincipals: [{ name: a, role: operator, number: 254 }, { name: b, role: "
      "operator }, "
      "{ name: c, role: observer, number: 1 }]");
  EXPECT_EQ(read.numbers, (decltype(read.numbers){{"a", 254}, {"c", 1}}));
}

TEST(Roster, WhoMayCommandHasAKeyOrTheFileTrustsNames) {
  const std::string key = poseidon::triton::key_text(std::string(32, 'k'));
  const std::string one = "principals: [{ name: a, role: operator";
  EXPECT_EQ(roster(one + ", key: '" + key + "' }, { name: b, role: observer }]").keys,
            (decltype(Roster{}.keys){{"a", std::string(32, 'k')}}));
  EXPECT_TRUE(refusal(one + " }]").starts_with("lists 'a' without a key"));
  EXPECT_TRUE(refusal(one + ", key: '" + key + "' }]\ntrust_names: true").contains("trust_names"));
  EXPECT_TRUE(refusal(one + ", key: '" + key.substr(1) + "' }]").contains("gives 'a' a key"));
  EXPECT_TRUE(
      refusal(one + ", key: '" + key + "' }, { name: b, role: supervisor, key: '" + key + "' }]")
          .contains("the same key"));
}

TEST(Roster, WhoHasARightNeedsAKeyToo) {
  const std::string lead = "principals: [{ name: a, role: operator, key: " + std::string(64, 'a') +
                           " }, { name: b, role: observer, ";
  EXPECT_TRUE(refusal(lead + "act: [tree/edit] }]").starts_with("lists 'b' without a key"));
  EXPECT_TRUE(refusal("alone_after_seconds: 60\n" + lead + "act_alone: [execution/start] }]")
                  .starts_with("lists 'b' without a key"));
}

TEST(Roster, APrincipalMayHaveRights) {
  const Roster read = roster(kWithAgent);
  EXPECT_EQ(read.alone_after_seconds, 60);
  ASSERT_EQ(read.rights.size(), 1);
  EXPECT_EQ(read.rights.at("agent").act, std::vector<std::string>{"library/save"});
  EXPECT_EQ(read.rights.at("agent").act_alone,
            (std::vector<std::string>{"tree/edit", "execution/start"}));
  EXPECT_TRUE(roster(with("")).rights.empty());
  EXPECT_TRUE(
      roster("trust_names: true\nprincipals: [{ name: a, role: operator, act: [], act_alone: [] }]")
          .rights.empty());
}

TEST(Roster, SaysWhatIsWrongWithRights) {
  const auto agent = [](const std::string& rights, const std::string& more = "") {
    return refusal(
        "trust_names: true\nprincipals: [{ name: a, role: operator }, { name: b, role: observer, " +
        rights + " }]\n" + more);
  };
  const std::string wait = "alone_after_seconds: 60";
  EXPECT_EQ(agent("act: [tree/edit]"), "");
  EXPECT_EQ(agent("act_alone: [tree/edit]", wait), "");
  for (const std::string operation : {"execution/stop", "authority/control", "tree/get", "edit"}) {
    EXPECT_EQ(agent("act: [" + operation + "]"),
              "gives 'b' a right to '" + operation +
                  "', not one of execution/start, library/clean, library/delete, library/save, "
                  "tree/edit");
  }
  EXPECT_EQ(agent("act: [tree/edit, tree/edit]"), "gives 'b' a right to tree/edit twice");
  EXPECT_EQ(agent("act: [tree/edit], act_alone: [tree/edit]", wait),
            "gives 'b' a right to tree/edit twice");
  EXPECT_TRUE(agent("act: tree/edit").ends_with("not the list<string> wanted"));
  EXPECT_TRUE(agent("act_alone: [tree/edit]", "alone_after_seconds: 120s").ends_with("wanted"));
  const std::string needs =
      "lets 'b' act alone, so its alone_after_seconds has to be over lease_seconds, 10, and at "
      "most 86400";
  for (const std::string more :
       {"", "alone_after_seconds: 10", "alone_after_seconds: 86401", "alone_after_seconds: .nan"}) {
    EXPECT_EQ(agent("act_alone: [tree/edit]", more), needs) << more;
  }
  EXPECT_EQ(agent("act_alone: [tree/edit]", "alone_after_seconds: 10.1"), "");
  EXPECT_EQ(agent("act: [tree/edit]", wait),
            "has alone_after_seconds, but gives nobody a right in act_alone");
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
           {"principals: [{ name: a, role: operator, number: 0 }]",
            "gives 'a' the number 0, not one from 1 to 254"},
           {"principals: [{ name: a, role: operator, number: 255 }]", "gives 'a' the number 255"},
           {"principals: [{ name: a, role: operator, number: -1 }]", "gives 'a' the number -1"},
           {"principals: [{ name: a, role: operator, number: one }]", "'principals[0].number'"},
           {"principals: [{ name: a, role: operator, number: 7 }, { name: b, role: observer, "
            "number: 7 }]",
            "gives 'a' and 'b' the number 7"},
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
  EXPECT_EQ(refusal("trust_names: true\nprincipals: [{ name: " + std::string(64, 'a') +
                    ", role: operator }]"),
            "");
  EXPECT_NE(refusal("principals: [{ name: " + std::string(65, 'a') + ", role: operator }]"), "");
}

TEST(Roster, RefusesAFileThatLeavesNobodyToTakeOver) {
  const std::string two =
      "trust_names: true\nprincipals: [{ name: a, role: operator }, { name: b, role: operator }";
  const std::string lead = ", { name: lead, role: supervisor }";
  EXPECT_NE(refusal(two + "]\nsuccession: [b]").find("take over from 'b'"), std::string::npos);
  EXPECT_NE(refusal(two + lead + "]\nsuccession: [lead]").find("from 'lead'"), std::string::npos);
  EXPECT_EQ(refusal(two + "]\nsuccession: [a, b]"), "");
  EXPECT_EQ(refusal(two + lead + "]\nsuccession: [b]"), "");
  EXPECT_EQ(refusal(with("succession: [a]")), "");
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
  authority = Authority{Roster{}, now};
  EXPECT_EQ(take("station-1"),
            "this Core has no authority file, so it takes reads and stops only: name one with "
            "'authority' in the 'core' map of its platform file");
  EXPECT_FALSE(commands("station-1"));
  EXPECT_FALSE(commands(""));
}

TEST_F(AuthorityTest, OnlyAHigherRoleTakesControlFromAHolderThatIsHeard) {
  ASSERT_EQ(take("station-1"), "");
  now += 20s;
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
  EXPECT_NE(take("station-3"), "");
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
  EXPECT_EQ(take("station-1"), "");
  EXPECT_EQ(authority.hand("station-1", "station-1", now - 8s), "");
  now += 19s;
  EXPECT_EQ(authority.lease(now), Authority::Lease::Held);
  EXPECT_NE(take("station-2"), "");
}

TEST_F(AuthorityTest, WithoutASuccessionAnyOperatorTakesALapsedLease) {
  Roster open = roster(kFile);
  open.succession.reset();
  authority = Authority{std::move(open), now};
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
  authority.heard("station-1", now - 5s);
  now += 19s;
  authority.heard("station-2", now);
  EXPECT_EQ(authority.lease(now), Authority::Lease::Held);
  now += 2s;
  EXPECT_EQ(authority.lease(now), Authority::Lease::Lapsed);
  EXPECT_TRUE(commands("station-1"));
  authority.heard("station-1", now);
  EXPECT_NE(take("station-2"), "");
}

TEST_F(AuthorityTest, OnlyTheHolderPassesControlOnOrGivesItUp) {
  EXPECT_EQ(pass("station-1", ""), "");
  ASSERT_EQ(take("station-1"), "");
  EXPECT_NE(pass("station-2", "station-3"), "");
  EXPECT_NE(pass("lead", "station-3"), "");
  EXPECT_NE(pass("station-2", ""), "");
  EXPECT_NE(pass("", ""), "");
  EXPECT_EQ(authority.holder(), "station-1");

  now += 19s;
  EXPECT_EQ(pass("station-1", "station-3"), "");
  EXPECT_TRUE(commands("station-3"));
  now += 19s;
  EXPECT_EQ(authority.lease(now), Authority::Lease::Held);
  EXPECT_EQ(pass("station-3", ""), "");
  EXPECT_EQ(authority.lease(now), Authority::Lease::Unheld);
  EXPECT_FALSE(commands("station-3"));
  EXPECT_EQ(take("station-1"), "");
}

TEST_F(AuthorityTest, ARightToActNeedsNoControl) {
  with_agent();
  for (const bool held : {false, true}) {
    EXPECT_EQ(authority.holder().empty(), !held);
    EXPECT_TRUE(agent_may("library/save"));
    EXPECT_FALSE(agent_may("library/delete"));
    EXPECT_FALSE(agent_may("tree/edit"));
    EXPECT_NE(authority.refused("station-2", now, "library/save"), "");
    ASSERT_EQ(take("station-1"), "");
  }
  EXPECT_TRUE(authority.refused("station-1", now, "library/delete").empty());
  EXPECT_NE(take("agent"), "");
}

TEST_F(AuthorityTest, AnOperatorMayHaveARightToo) {
  authority =
      Authority{roster("trust_names: true\nprincipals: [{ name: station-1, role: operator }, "
                       "{ name: station-2, role: operator, act: [library/save] }]"),
                now};
  ASSERT_EQ(take("station-1"), "");
  EXPECT_EQ(authority.refused("station-2", now, "library/save"), "");
  EXPECT_NE(authority.refused("station-2", now, "library/delete"), "");
}

TEST_F(AuthorityTest, ARefusalNamesTheRightsThereAre) {
  with_agent();
  EXPECT_EQ(
      authority.refused("agent", now, "library/delete"),
      "'agent' is not listed as an operator here. It may read and stop, do library/save at any "
      "time, do tree/edit, execution/start once nobody has been in control for 60 s");
}

TEST_F(AuthorityTest, ARightToActAloneWaitsUntilNobodyHasBeenInControl) {
  with_agent();
  now += 60s;
  EXPECT_FALSE(agent_may("tree/edit"));
  now += 1ms;
  EXPECT_TRUE(agent_may("tree/edit"));
  EXPECT_FALSE(agent_may("library/delete"));

  ASSERT_EQ(take("station-1"), "");
  EXPECT_FALSE(agent_may("tree/edit"));
  now += 60s;
  EXPECT_EQ(authority.lease(now), Authority::Lease::Lapsed);
  EXPECT_FALSE(agent_may("tree/edit"));
  now += 1ms;
  EXPECT_TRUE(agent_may("tree/edit"));
  authority.heard("station-1", now);
  EXPECT_FALSE(agent_may("tree/edit"));

  ASSERT_EQ(pass("station-1", ""), "");
  now += 60s;
  EXPECT_FALSE(agent_may("tree/edit"));
  now += 1ms;
  EXPECT_TRUE(agent_may("tree/edit"));
}

TEST_F(AuthorityTest, AStopStartsTheWaitAgainAndARequestWithoutANameDoesNot) {
  with_agent();
  now += 61s;
  authority.heard("", now);
  EXPECT_TRUE(agent_may("execution/start"));
  authority.alone_from(now);
  EXPECT_FALSE(agent_may("execution/start"));
  EXPECT_TRUE(agent_may("library/save"));
  now += 61s;
  authority.alone_from(now - 61s);
  EXPECT_TRUE(agent_may("execution/start"));
}
}  // namespace
