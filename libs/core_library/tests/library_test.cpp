#include "poseidon/core/library.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "poseidon/core/yaml.hpp"

namespace {
using namespace poseidon;

struct Spot {
  double north = 0;
  double east = 0;
};
POSEIDON_STRUCT(Spot, "test.Spot", north, east)

struct GoTo : Action {
  In<Spot> to{this, "to", ""};
  In<double> speed{this, "speed", "", 1.0};
  In<Duration> dwell{this, "dwell", "", std::chrono::seconds{1}};
  Status on_tick(TickContext& /*ctx*/) override { return Status::Success; }
};

// The text of a mission of one node.
std::string mission(std::string_view name, std::string_view root) {
  return std::format("poseidon: 1\ntree: {}\nroot: {{ {} }}\n", name, root);
}
// A subtree `Leg` that drives at that speed.
std::string leg(std::string_view speed) {
  return std::format(
      "poseidon: 1\ntree: Leg\nkind: subtree\ninterface: {{ inputs: {{ to: test.Spot }} }}\n"
      "root: {{ type: GoTo, ports: {{ to: $to, speed: {} }} }}\n",
      speed);
}
constexpr std::string_view kUse = "type: Leg, ports: { to: { north: 5 } }";

struct LibraryTest : testing::Test {
  LibraryTest() {
    add_composites(registry);
    registry.add<GoTo>("GoTo", "");
    std::filesystem::remove_all(folder);
  }
  [[nodiscard]] Library files(const std::vector<std::string>& texts) const {
    Library library;
    for (const std::string& text : texts) {
      const TreeDef def = from_yaml(text, registry.types()).value();
      library.emplace(def.name, def);
    }
    return library;
  }
  static std::string refusal(MissionLibrary& library, const std::string& file) {
    const auto saved = library.save(file);
    return saved ? "saved" : saved.error().front();
  }

  Registry registry;
  std::filesystem::path folder = std::filesystem::path{testing::TempDir()} /
                                 testing::UnitTest::GetInstance()->current_test_info()->name();
};

// The hash is a promise to every other Core and to every store on disk: it changes with the file
// format, never by accident.
TEST_F(LibraryTest, ARevisionIsTheHashOfWhatTheMissionMeans) {
  MissionLibrary library{registry, {}, nullptr};
  const auto hash = [&](std::string_view root) {
    return library.save(mission("hop", root)).value().hash;
  };
  const std::uint64_t hop = hash("type: GoTo, ports: { to: { north: 5 }, speed: 2, dwell: 60s }");
  EXPECT_EQ(Revision({.name = "hop", .hash = hop}).key(), "hop@0126e04b6356c2a2");
  // The same mission in other words.
  EXPECT_EQ(hop,
            hash("ports: { dwell: 1min, speed: 2.0, to: { east: 0, north: 5.0 } }, type: GoTo"));
  // Another value, a port left to its default, another name.
  EXPECT_NE(hop, hash("type: GoTo, ports: { to: { north: 6 }, speed: 2, dwell: 60s }"));
  EXPECT_NE(hash("type: GoTo, ports: { to: {} }"), hash("type: GoTo, ports: { to: {}, speed: 1 }"));
  EXPECT_NE(library.save(mission("a", "type: GoTo, ports: { to: {} }"))->hash,
            library.save(mission("b", "type: GoTo, ports: { to: {} }"))->hash);
}

TEST_F(LibraryTest, AMissionKeepsTheSubtreeItWasSavedWith) {
  MissionLibrary library{registry, {}, nullptr};
  const Revision slow = library.save(leg("1")).value();
  const Revision first = library.save(mission("trip", kUse)).value();
  EXPECT_EQ(library.trees().at("trip").root.type, slow.key());

  const Revision fast = library.save(leg("3")).value();
  const auto flown = [&](const std::string& tree) {
    const TreeDef whole = expand(library.trees().at(tree), library.trees(), registry).value();
    return std::get<Value>(whole.root.ports.at("speed"));
  };
  EXPECT_EQ(flown("trip"), Value{1.0});
  // Saved again, the same text means the newer subtree, and that is another revision.
  const Revision second = library.save(mission("trip", kUse)).value();
  EXPECT_NE(first, second);
  EXPECT_EQ(flown("trip"), Value{3.0});
  EXPECT_EQ(flown(first.key()), Value{1.0});
  EXPECT_EQ(library.list(), (std::vector{fast, slow, second, first}));

  // The file of a revision is the revision, here and on a Core that holds the same subtree.
  EXPECT_EQ(library.save(library.file(first)), first);
  EXPECT_EQ(library.list(), (std::vector{fast, slow, first, second}));  // the newest again
  MissionLibrary peer{registry, {}, nullptr};
  EXPECT_NE(refusal(peer, library.file(first)).find("unknown node type"), std::string::npos);
  EXPECT_EQ(peer.save(library.file(slow)), slow);
  EXPECT_EQ(peer.save(library.file(first)), first);
}

TEST_F(LibraryTest, SavesNothingThatDoesNotCompile) {
  MissionLibrary library{registry, {}, nullptr};
  const std::vector<std::pair<std::string, std::string>> refused{
      {"tree: 5", "the file has no 'poseidon'"},
      {mission("hop", "type: Nowhere"), "unknown node type"},
      {mission("hop", "type: GoTo"), "port 'to' is required"},
      {mission("hop", "type: GoTo, ports: { to: {}, speed: fast }"), "not the float wanted"},
      {mission("../hop", "type: GoTo, ports: { to: {} }"), "is no name to save"},
      {mission("hop@1", "type: GoTo, ports: { to: {} }"), "is no name to save"},
      {leg("$pace"), "needs key 'pace'"},  // a subtree is held to it before a mission uses it
      {"poseidon: 1\ntree: Leg\nkind: subtree\nblackboard: { to: int }\ninterface: { inputs: { to: "
       "test.Spot } }\nroot: { type: GoTo, ports: { to: $to } }\n",
       "key 'to' is also a port"},
  };
  for (const auto& [file, why] : refused) {
    EXPECT_NE(refusal(library, file).find(why), std::string::npos)
        << file << refusal(library, file);
  }
  EXPECT_TRUE(library.list().empty());
}

TEST_F(LibraryTest, WhatIsSavedOutlivesTheCore) {
  FolderStore store{folder};
  std::vector<Revision> all;
  {
    MissionLibrary library{registry, {}, &store};
    EXPECT_TRUE(library.save(leg("1")));
    EXPECT_TRUE(library.save(mission("trip", kUse)));
    EXPECT_TRUE(library.save(leg("3")));
    EXPECT_TRUE(library.save(leg("1")));  // the older one again: moved, not kept twice
    all = library.list();
    ASSERT_EQ(all.size(), 3);
  }
  MissionLibrary next{registry, {}, &store};
  EXPECT_TRUE(next.troubles().empty());
  EXPECT_EQ(next.list(), all);
  EXPECT_EQ(store.names(), (std::set<std::string>{"Leg", "trip"}));
  EXPECT_EQ(store.history("Leg"), (std::vector{all[0].hash, all[1].hash}));
  EXPECT_THROW(static_cast<void>(store.get(1)), std::runtime_error);

  // More than nine revisions: the order is of numbers, not of file names.
  for (int speed = 10; speed < 22; ++speed) {
    EXPECT_TRUE(next.save(leg(std::to_string(speed))));
  }
  EXPECT_EQ((MissionLibrary{registry, {}, &store}.list()), next.list());
}

TEST_F(LibraryTest, LeavesOutAFileThatWasChangedAfterTheSave) {
  FolderStore store{folder};
  MissionLibrary library{registry, {}, &store};
  const Revision slow = library.save(leg("1")).value();
  const Revision fast = library.save(leg("3")).value();
  std::ofstream{folder / std::format("Leg.2.{:016x}.yaml", fast.hash)} << leg("9");
  std::ofstream{folder / "notes.yaml"} << "not a revision";
  const MissionLibrary next{registry, {}, &store};
  EXPECT_EQ(next.list(), std::vector{slow});
  ASSERT_EQ(next.troubles().size(), 1);
  EXPECT_EQ(next.troubles()[0].find(fast.key() + " is left out"), 0);
}

// The files are named so that the mission comes before the subtree it uses.
TEST_F(LibraryTest, SavesTheFilesPutThereByHandSubtreesFirst) {
  FolderStore store{folder};
  const std::string trip = mission("Atrip", kUse);
  const MissionLibrary first{registry, files({leg("1"), trip}), &store};
  EXPECT_TRUE(first.troubles().empty());
  const std::vector<Revision> old = first.list();
  ASSERT_EQ(old.size(), 2);
  // The same files again are nothing new. A changed subtree is, and so is what uses it.
  EXPECT_EQ((MissionLibrary{registry, files({leg("1"), trip}), &store}.list()), old);
  const MissionLibrary changed{registry, files({leg("3"), trip}), &store};
  ASSERT_EQ(changed.list().size(), 4);
  EXPECT_EQ(changed.trees().at("Atrip").root.type, changed.list()[2].key());
  // The old files do not undo that, and the library says so.
  const MissionLibrary back{registry, files({leg("1"), trip}), &store};
  EXPECT_EQ(back.list(), changed.list());
  ASSERT_EQ(back.troubles().size(), 1);  // the mission uses the newest `Leg` as before
  EXPECT_NE(back.troubles()[0].find("is an older revision"), std::string::npos);
}

TEST_F(LibraryTest, ListsAFileThatDoesNotCompileWithoutAHash) {
  const MissionLibrary library{
      registry, files({mission("slip", "type: Nowhere"), mission("user", "type: slip")}), nullptr};
  EXPECT_EQ(library.list(), (std::vector<Revision>{{.name = "slip"}, {.name = "user"}}));
  ASSERT_EQ(library.troubles().size(), 2);
  EXPECT_NE(library.troubles()[1].find("uses 'slip', which is not saved"), std::string::npos);
}
}  // namespace
