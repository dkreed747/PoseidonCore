#include "poseidon/core/library.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "poseidon/core/yaml.hpp"

namespace {
using namespace poseidon;
using namespace std::chrono_literals;

struct Spot {
  double x = 0;
  double y = 0;
};
POSEIDON_STRUCT(Spot, "test.Spot", x, y)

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
      "poseidon: 1\ntree: Leg\ninterface: {{ inputs: {{ to: test.Spot }} }}\n"
      "root: {{ type: GoTo, ports: {{ to: $to, speed: {} }} }}\n",
      speed);
}
constexpr std::string_view kUse = "type: Leg, ports: { to: { x: 5 } }";

struct LibraryTest : testing::Test {
  LibraryTest() {
    add_composites(registry);
    registry.add<GoTo>("GoTo", "");
    std::filesystem::remove_all(folder);
    std::filesystem::create_directory(folder);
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

  [[nodiscard]] std::filesystem::path revision_file(const Revision& tree) const {
    return folder / "revisions" / (hex(tree.hash) + ".yaml");
  }

  Registry registry;
  std::filesystem::path folder = std::filesystem::path{testing::TempDir()} /
                                 testing::UnitTest::GetInstance()->current_test_info()->name();
};

// The hash is a promise to every other Core and to every store on disk: it changes with the file
// format, never by accident.
TEST_F(LibraryTest, ARevisionIsTheHashOfItsWholeFile) {
  MissionLibrary library{registry, {}};
  const std::string whole =
      "poseidon: 1\ntree: Tour\nblackboard: { mark: test.Spot }\n"
      "interface: { inputs: { speed: { type: float, default: 2, description: metres }, spare: int "
      "} }\n"
      "root: { type: Sequence, children: [\n"
      "  { type: GoTo, ports: { to: { x: 5 }, speed: $speed, dwell: 60s } },\n"
      "  { type: GoTo, ports: { to: {} } }] }\n";
  const Revision tour = library.save(whole).value();
  EXPECT_EQ(tour.key(), "Tour@55ec9e088aa3674a60564a74d2b70ce413a2d5e8e2b09896ac93cb93602e9451");
  EXPECT_EQ(library.file(tour.hash).value(), to_yaml(*library.find("Tour")));
  const auto with = [&](const std::string& part, const std::string& other) {
    std::string text = whole;
    text.replace(text.find(part), part.size(), other);
    return library.save(text).value();
  };
  // The same tree in other words.
  EXPECT_EQ(with("60s", "1min"), tour);
  EXPECT_EQ(with("{ x: 5 }", "{ y: 0, x: 5.0 }"), tour);
  EXPECT_EQ(with("default: 2", "default: 2.0"), tour);
  EXPECT_EQ(with("{ type: Sequence", "{ type: Sequence, id: 1"), tour);  // as it would be given
  // Another tree, whichever part of it differs.
  const std::vector<std::pair<std::string, std::string>> parts{
      {"Tour", "Tours"},
      {"mark", "spot"},
      {"mark: test.Spot", "mark: float"},
      {"spare", "extra"},
      {"spare: int", "spare: bool"},
      {"default: 2", "default: 3"},
      {"metres", "m/s"},
      {"Sequence", "Fallback"},
      {"{ type: Sequence", "{ type: Sequence, id: 9"},
      {"x: 5", "x: 6"},
      {"dwell: 60s", "dwell: 61s"},
      {", dwell: 60s", ""},
      {"speed: $speed", "speed: 2"},
      {",\n  { type: GoTo, ports: { to: {} } }", ""}};
  std::set<std::string> keys{tour.key()};
  for (const auto& [part, other] : parts) {
    EXPECT_TRUE(keys.insert(with(part, other).key()).second) << part;
  }
}

TEST_F(LibraryTest, AMissionKeepsTheSubtreeItWasSavedWith) {
  MissionLibrary library{registry, {}};
  const Revision slow = library.save(leg("1")).value();
  const Revision first = library.save(mission("trip", kUse)).value();
  EXPECT_EQ(library.find("trip")->root.type, slow.key());

  const Revision fast = library.save(leg("3")).value();
  const auto flown = [&](const std::string& tree) {
    const TreeDef whole = expand(*library.find(tree), library.trees(), registry).value();
    return std::get<Value>(whole.root.children.at(0).ports.at("speed"));
  };
  EXPECT_EQ(flown("trip"), Value{1.0});
  // Saved again, the same text means the newer subtree, and that is another revision.
  const Revision second = library.save(mission("trip", kUse)).value();
  EXPECT_NE(first, second);
  EXPECT_EQ(flown("trip"), Value{3.0});
  EXPECT_EQ(flown(first.key()), Value{1.0});
  EXPECT_EQ(library.list(), (std::vector{fast, slow, second, first}));

  // The file of a revision is the revision, here and on a Core that holds the same subtree.
  EXPECT_EQ(library.save(library.file(first.hash).value()), first);
  EXPECT_EQ(library.list(), (std::vector{fast, slow, first, second}));  // the newest again
  MissionLibrary peer{registry, {}};
  EXPECT_NE(refusal(peer, library.file(first.hash).value())
                .find(slow.key() + " cannot be used: it is not saved here"),
            std::string::npos);
  EXPECT_EQ(peer.save(library.file(slow.hash).value()), slow);
  EXPECT_EQ(peer.save(library.file(first.hash).value()), first);

  // Six digits of a hash, as a person sees it, make a pin.
  const auto use = [](std::string_view leg) {
    return mission("trip", std::format("type: {}, ports: {{ to: {{ x: 5 }} }}", leg));
  };
  EXPECT_EQ(library.save(use(slow.key().substr(0, 10))), first);
  EXPECT_EQ(refusal(library, use("Leg@")),
            "several revisions are 'Leg@': " + fast.key() + ", " + slow.key());
  EXPECT_EQ(refusal(library, use("Leg@123456")), "no revision 'Leg@123456' is saved here");
}

TEST_F(LibraryTest, SavesNothingThatDoesNotCompile) {
  MissionLibrary library{registry, {}};
  const std::vector<std::pair<std::string, std::string>> refused{
      {"tree: 5", "the file has no 'poseidon'"},
      {mission("hop", "type: Nowhere"), "unknown node type"},
      {mission("hop", "type: GoTo"), "port 'to' is required"},
      {mission("hop", "type: GoTo, ports: { to: {}, speed: fast }"), "not the float wanted"},
      {mission("../hop", "type: GoTo, ports: { to: {} }"), "is no name for a tree"},
      {mission("hop@1", "type: GoTo, ports: { to: {} }"), "is no name for a tree"},
      {mission("GoTo", "type: GoTo, ports: { to: {} }"), "is the name of a node type"},
      {leg("$pace"), "needs key 'pace'"},  // a subtree is held to it before a mission uses it
      {"poseidon: 1\ntree: Leg\nblackboard: { to: int }\ninterface: { inputs: { to: "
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
  SavedState store{folder};
  std::vector<Revision> all;
  {
    MissionLibrary library{registry, {}, &store};
    EXPECT_TRUE(library.save(leg("1")));
    EXPECT_TRUE(library.save(mission("trip", kUse)));
    EXPECT_TRUE(library.save(leg("3")));
    EXPECT_TRUE(library.save(leg("1")));  // the older one again: moved, not kept twice
    EXPECT_EQ(std::ranges::distance(std::filesystem::directory_iterator{folder / "revisions"}), 3);
    all = library.list();
    ASSERT_EQ(all.size(), 3);
  }
  MissionLibrary next{registry, {}, &store};
  EXPECT_TRUE(next.report().empty());
  EXPECT_EQ(next.list(), all);

  // More than nine revisions: the order is of numbers, not of file names.
  for (int speed = 10; speed < 22; ++speed) {
    EXPECT_TRUE(next.save(leg(std::to_string(speed))));
  }
  EXPECT_EQ((MissionLibrary{registry, {}, &store}.list()), next.list());
}

// What a client could send. The API thread does the work, and each start does it again.
TEST_F(LibraryTest, RefusesASmallFileThatIsLargeOnceWrittenOut) {
  MissionLibrary library{registry, {}};
  const auto repeat = [](const std::string& text, int times) {
    std::string all;
    for (int time = 0; time < times; ++time) {
      all += text;
    }
    return all;
  };
  const std::string head = "poseidon: 1\ntree: trip\nroot:\n  type: Sequence\n  children:\n";
  EXPECT_TRUE(refusal(library, head + repeat("    - &n { type: GoTo, ports: { to: {} } }\n", 1) +
                                   repeat("    - *n\n", 5000))
                  .contains("more than 65536 bytes with its aliases"));
  EXPECT_TRUE(refusal(library, std::string(65537, '#')).contains("larger than 65536 bytes"));

  // A `{}` gets every field of its struct, here in 200 lists of 200.
  EXPECT_EQ(refusal(library,
                    "poseidon: 1\ntree: Spots\n"
                    "interface: { inputs: { all: { type: list<test.Spot>, default: [] } } }\n"
                    "root: { type: GoTo, ports: { to: {} } }\n"),
            "saved");
  EXPECT_TRUE(refusal(library, head + "    - &n { type: Spots, ports: { all: [" +
                                   repeat("{}, ", 200) + "] } }\n" + repeat("    - *n\n", 200))
                  .contains("more than 65536 bytes with its aliases"));

  // Every use of a subtree has keys of its own.
  std::string many = "poseidon: 1\ntree: Many\nblackboard:\n";
  for (int key = 0; key < 4000; ++key) {
    many += std::format("  k{}: int\n", key);
  }
  EXPECT_EQ(refusal(library, many + "root: { type: GoTo, ports: { to: {} } }\n"), "saved");
  EXPECT_EQ(refusal(library, head + repeat("    - { type: Many }\n", 20)), "saved");
  EXPECT_TRUE(refusal(library, head + repeat("    - { type: Many }\n", 400))
                  .contains("keys, ports, paths and faults take more than 4 MiB"));
  // One key with a long name, at each of 500 ports.
  const std::string key(10'000, 'k');
  EXPECT_EQ(refusal(library,
                    "poseidon: 1\ntree: Pace\ninterface: { inputs: { pace: float } }\n"
                    "root:\n  type: Sequence\n  children:\n"
                    "    - &n { type: GoTo, ports: { to: {}, speed: $pace } }\n" +
                        repeat("    - *n\n", 499)),
            "saved");
  EXPECT_TRUE(refusal(library, "poseidon: 1\ntree: trip\nroot: { type: Pace, ports: { pace: $" +
                                   key + " } }\n")
                  .contains("keys, ports, paths and faults take more than 4 MiB"));
  // Few keys, each of a large type.
  const std::string lists = repeat("list<", 15) + "test.Spot" + repeat(">", 15);
  std::string deep = "poseidon: 1\ntree: Deep\nblackboard:\n";
  for (int key = 0; key < 100; ++key) {
    deep += std::format("  k{}: {}\n", key, lists);
  }
  EXPECT_EQ(refusal(library, deep + "root: { type: GoTo, ports: { to: {} } }\n"), "saved");
  EXPECT_TRUE(refusal(library, head + repeat("    - { type: Deep }\n", 400))
                  .contains("keys, ports, paths and faults take more than 4 MiB"));
}

namespace later {
struct Spot {
  double x = 0;
  double y = 0;
  double z = 0;
};
POSEIDON_STRUCT(Spot, "test.Spot", x, y, z)
struct GoTo : Action {
  In<Spot> to{this, "to", ""};
  Status on_tick(TickContext& /*ctx*/) override { return Status::Success; }
};
}  // namespace later

TEST_F(LibraryTest, ReadsWhatWasSavedWithOtherPlugins) {
  SavedState store{folder};
  MissionLibrary library{registry, {}, &store};
  const Revision stay = library
                            .save(
                                "poseidon: 1\ntree: Stay\ninterface: { inputs: { at: { type: "
                                "test.Spot, default: { x: 1 } } } }\n"
                                "root: { type: GoTo, ports: { to: $at } }\n")
                            .value();
  const Revision slow = library.save(leg("1")).value();
  Registry other;
  add_composites(other);
  other.add<later::GoTo>("GoTo", "");
  other.add<later::GoTo>("Leg", "");
  MissionLibrary next{other, {}, &store};
  EXPECT_EQ(next.list(), (std::vector{slow, stay}));
  EXPECT_NE(next.find("Stay"), nullptr);
  EXPECT_EQ(next.file(stay.hash), library.file(stay.hash));
  EXPECT_TRUE(next.load(slow).error().ends_with("'Leg' is the name of a node type"));
  EXPECT_EQ(refusal(next, mission("trip", kUse)), "saved");
}

// Inside a subtree a port or a key hides a world key of its name.
TEST_F(LibraryTest, SavesASubtreeWithAPortNamedAsAWorldKey) {
  registry.add(IoManifest{.name = "Nav",
                          .description = "",
                          .telemetry = {{"example.spot", type_of<Spot>(), "", 1.0}},
                          .commands = {},
                          .make = [](Ingest&, const Settings&) { return std::unique_ptr<Io>{}; }});
  MissionLibrary library{registry, {}};
  EXPECT_EQ(refusal(library,
                    "poseidon: 1\ntree: Go\ninterface: { inputs: { "
                    "example.spot: test.Spot } }\n"
                    "root: { type: GoTo, ports: { to: $example.spot } }\n"),
            "saved");
}

// One subtree for nodes that need a value and for nodes that do not: only the use decides.
TEST_F(LibraryTest, SavesASubtreeThatPassesAnOptionalInputToAPortThatNeedsAValue) {
  MissionLibrary library{registry, {}};
  std::string file = leg("1");
  file.replace(file.find("to: test.Spot"), 13, "to: optional<test.Spot>");
  ASSERT_EQ(refusal(library, file), "saved");
  EXPECT_EQ(refusal(library, mission("trip", kUse)), "saved");
  EXPECT_EQ(refusal(library, mission("trip", "type: Leg")),
            "node 1/1 (GoTo): port 'to' is required");
}

// The files are named so that the mission comes before the subtree it uses.
TEST_F(LibraryTest, ANameMeansItsFileWhileThereIsOne) {
  SavedState store{folder};
  const std::string trip = mission("Atrip", kUse);
  std::vector<Revision> old;
  {
    MissionLibrary first{registry, files({leg("1"), trip}), &store};
    EXPECT_TRUE(first.report().empty());
    old = first.list();
    ASSERT_EQ(old.size(), 2);
    // The same files again are nothing new, also with the pins written.
    const auto pinned = files({first.file(old[0].hash).value(), first.file(old[1].hash).value()});
    EXPECT_EQ((MissionLibrary{registry, pinned}.list()), old);
    const MissionLibrary same{registry, files({leg("1"), trip}), &store};
    EXPECT_EQ(same.list(), old);
    EXPECT_TRUE(same.report().empty());
  }
  // A changed subtree is, and so is what uses it.
  const MissionLibrary changed{registry, files({leg("3"), trip}), &store};
  ASSERT_EQ(changed.list().size(), 4);
  EXPECT_EQ(changed.find("Atrip")->root.type, changed.list()[2].key());
  // The old files again are the newest again, and the library says what they replaced.
  const MissionLibrary back{registry, files({leg("1"), trip}), &store};
  EXPECT_EQ(back.list()[0], old[0]);
  EXPECT_EQ(back.list()[2], old[1]);
  ASSERT_EQ(back.report().size(), 2);
  EXPECT_EQ(back.report()[0], std::format("'Leg' is {} now, as its file is. It was {}",
                                          old[1].key(), changed.list()[2].key()));
  // One that does not compile does not fly what was saved before it.
  const MissionLibrary slip{registry, files({mission("Atrip", "type: Nowhere")}), &store};
  EXPECT_EQ(slip.list()[0], (Revision{.name = "Atrip", .hash = {}}));
  EXPECT_EQ(slip.list()[1], old[0]);
  EXPECT_EQ(slip.find("Atrip")->root.type, "Nowhere");
}

// Else the name would mean the revision of the start before, and the mission grow with each start.
TEST_F(LibraryTest, AFileThatUsesItselfIsRefusedWhateverWasSavedBefore) {
  SavedState store{folder};
  const std::string leg_there = "{ type: GoTo, ports: { to: {} } }";
  const auto tree = [&leg_there](const std::string& name, const std::string& uses) {
    return mission(name, "type: Sequence, children: [" + leg_there + ", { type: " + uses + " }]");
  };
  const std::vector<Revision> old =
      MissionLibrary{registry, files({mission("one", kUse), mission("two", kUse), leg("1")}),
                     &store}
          .list();
  ASSERT_EQ(old.size(), 3);
  for (int start = 0; start < 2; ++start) {
    for (const auto& changed :
         {files({tree("one", "one")}), files({tree("one", "two"), tree("two", "one")})}) {
      const MissionLibrary library{registry, changed, &store};
      EXPECT_EQ(library.list().size(), old.size() + changed.size());
      EXPECT_TRUE(
          library.find("one")->refused.value_or(Refused{}).why.starts_with("it uses itself"));
    }
  }
  // By its hash it is a tree like any other.
  const MissionLibrary library{registry, files({tree("one", old[1].key())}), &store};
  EXPECT_FALSE(library.find("one")->refused);
  EXPECT_TRUE(expand(*library.find("one"), library.trees(), registry));
}

// `save` is how a client changes a mission that has a file. The file is the older one, until
// someone changes it.
TEST_F(LibraryTest, WhatIsSavedOverAFileStaysTheNewestUntilTheFileChanges) {
  SavedState store{folder};
  const auto put_there =
      files({leg("1"), mission("Atrip", kUse), mission("slip", "type: Nowhere")});
  MissionLibrary library{registry, put_there, &store};
  const Revision by_hand = library.list()[0];
  const Revision trip =
      library.save(mission("Atrip", "type: Sequence, children: [{ " + std::string{kUse} + " }]"))
          .value();
  const Revision slip = library.save(mission("slip", "type: GoTo, ports: { to: {} }")).value();
  const Revision slow = library.list()[2];
  const Revision fast = library.save(leg("3")).value();

  const MissionLibrary next{registry, put_there, &store};
  EXPECT_EQ(next.list(), (std::vector{trip, by_hand, fast, slow, slip}));
  ASSERT_EQ(next.report().size(), 3);
  EXPECT_EQ(next.report()[1],
            "'Atrip' stays " + trip.key() + ", saved over its file. Change the file to fly it");

  // The file of Leg changes, and is flown again. Atrip's did not, so what was saved over it stays.
  const auto changed = files({leg("5"), mission("Atrip", kUse)});
  {
    const MissionLibrary after{registry, changed, &store};
    EXPECT_EQ(after.find("Leg")->root.ports.at("speed"), Binding{Value{5.0}});
    EXPECT_EQ(after.list()[0], trip);
  }
  // Put back, it is flown again too, though it was once saved over.
  EXPECT_EQ((MissionLibrary{registry, put_there, &store}.find("Leg")->root.ports.at("speed")),
            Binding{Value{1.0}});
  // Saved over itself, the file is what flies, and there is nothing to report.
  const auto says_nothing_of_leg = [](const MissionLibrary& start) {
    return std::ranges::none_of(start.report(),
                                [](const auto& line) { return line.contains("Leg"); });
  };
  {
    MissionLibrary after{registry, changed, &store};
    EXPECT_TRUE(after.save(leg("5")));
  }
  EXPECT_TRUE(says_nothing_of_leg(MissionLibrary{registry, files({leg("5")}), &store}));
  // Saving the very revision the file made is saving over it as well.
  {
    MissionLibrary after{registry, changed, &store};
    EXPECT_EQ(after.save(leg("1")), slow);
  }
  EXPECT_EQ((MissionLibrary{registry, changed, &store}.find("Leg")->root.ports.at("speed")),
            Binding{Value{1.0}});
}

// The first error says too little: the file may have changed anywhere else.
TEST_F(LibraryTest, WhatIsSavedOverABrokenFileStaysTheNewestUntilAnythingInItChanges) {
  SavedState store{folder};
  const auto broken = [](const std::string& text) {
    return Library{{"trip", TreeDef{.name = "trip",
                                    .keys = {},
                                    .root = {},
                                    .refused = Refused{.why = "unknown 'roots'", .text = text}}}};
  };
  const Revision trip = MissionLibrary{registry, broken("roots: 1"), &store}
                            .save(mission("trip", "type: GoTo, ports: { to: {} }"))
                            .value();
  EXPECT_EQ((MissionLibrary{registry, broken("roots: 1"), &store}.list()), std::vector{trip});

  const MissionLibrary changed{registry, broken("roots: 2"), &store};
  EXPECT_EQ(changed.list(), (std::vector<Revision>{{.name = "trip", .hash = {}}, trip}));
  const auto flown = expand(*changed.find("trip"), changed.trees(), registry);
  ASSERT_FALSE(flown);
  EXPECT_EQ(flown.error(), std::vector<std::string>{"unknown 'roots'"});
}

TEST_F(LibraryTest, ANameGoesWithItsFileAndItsRevisionsStay) {
  SavedState store{folder};
  const auto both = files({leg("1"), mission("trip", kUse)});
  const std::vector<Revision> all = MissionLibrary{registry, both, &store}.list();
  ASSERT_EQ(all.size(), 2);
  {
    MissionLibrary library{registry, both, &store};
    EXPECT_TRUE(library.by_hand(all[0]));
    EXPECT_THROW(library.remove("trip"), NotNow);
  }
  // An empty folder, as when it is not mounted.
  MissionLibrary bare{registry, {}, &store};
  EXPECT_EQ(bare.list(), all);
  EXPECT_FALSE(bare.newest(all[1]));
  EXPECT_EQ(bare.find("trip"), nullptr);
  ASSERT_EQ(bare.report().size(), 2);
  EXPECT_EQ(bare.report()[1], "the file of 'trip' is gone, and so is the name. Use " +
                                  all[1].key() + ", or delete 'trip'");
  // A mission still in its folder uses a subtree whose file is not.
  MissionLibrary half{registry, files({mission("trip", kUse)}), &store};
  EXPECT_TRUE(half.gone(half.find("trip")->root).starts_with("the name 'Leg' is gone"));
  EXPECT_EQ(half.gone(bare.find(all[1].key())->root), "");  // pinned by its hash
  EXPECT_TRUE(half.undeletable("Leg").starts_with("the hand-written file of 'trip' uses 'Leg'"));
  EXPECT_THROW(half.remove("Leg"), NotNow);
  // The file is back, and so is the name.
  const MissionLibrary back{registry, both, &store};
  EXPECT_TRUE(back.newest(all[1]));
  EXPECT_TRUE(back.report().empty());

  // What a client saved over a file is no file's: it keeps the name when the file goes.
  MissionLibrary library{registry, both, &store};
  const Revision saved = library.save(mission("trip", "type: GoTo, ports: { to: {} }")).value();
  EXPECT_FALSE(library.by_hand(saved));
  EXPECT_TRUE(library.by_hand(all[1]));
  const MissionLibrary after{registry, files({leg("1")}), &store};
  EXPECT_TRUE(after.newest(saved));
  // A name without a file can be deleted.
  EXPECT_TRUE((MissionLibrary{registry, files({leg("1")}), &store}.remove("trip")));
}

// `save` of what `get` of the file's own mission gives, to drop its edits.
TEST_F(LibraryTest, SavingWhatTheFileHoldsLeavesTheNameToTheFile) {
  SavedState store{folder};
  const auto both = files({leg("1"), mission("trip", kUse)});
  MissionLibrary library{registry, both, &store};
  const Revision trip = library.list()[1];
  EXPECT_TRUE(library.save(mission("trip", "type: GoTo, ports: { to: {} }")));
  EXPECT_EQ(library.save(library.file(trip.hash).value()), trip);
  EXPECT_TRUE((MissionLibrary{registry, both, &store}.newest(trip)));
  EXPECT_FALSE((MissionLibrary{registry, files({leg("1")}), &store}.newest(trip)));
}

TEST_F(LibraryTest, ADeleteTakesTheNameAndWhatIsPinnedToItsRevisionsStillFlies) {
  SavedState store{folder};
  MissionLibrary library{registry, {}, &store};
  EXPECT_FALSE(library.remove("Leg"));
  const Revision slow = library.save(leg("1")).value();
  const Revision trip = library.save(mission("trip", kUse)).value();
  const Revision fast = library.save(leg("3")).value();
  EXPECT_TRUE(library.remove("Leg"));

  const auto check = [&](MissionLibrary& now) {
    EXPECT_EQ(now.list(), std::vector{trip});
    EXPECT_EQ(now.find("Leg"), nullptr);
    EXPECT_TRUE(expand(*now.find("trip"), now.trees(), registry));
    EXPECT_FALSE(now.save(mission("other", kUse)));
    EXPECT_EQ(sha256(now.file(fast.hash).value()), fast.hash);
  };
  check(library);
  MissionLibrary next{registry, {}, &store};
  EXPECT_TRUE(next.report().empty());
  check(next);
  EXPECT_EQ(next.save(next.file(fast.hash).value()), fast);
  EXPECT_EQ(next.list(), (std::vector{fast, trip}));
}

TEST_F(LibraryTest, ANameWhoseNewestRevisionCannotBeUsedMeansNoOlderOne) {
  SavedState store{folder};
  MissionLibrary library{registry, {}, &store};
  const Revision slow = library.save(leg("1")).value();
  const Revision trip = library.save(mission("trip", kUse)).value();
  const Revision fast = library.save(leg("3")).value();
  std::ofstream{revision_file(fast)} << leg("9");
  std::filesystem::remove(revision_file(slow));
  MissionLibrary next{registry, {}, &store};
  EXPECT_EQ(next.list(), (std::vector{fast, slow, trip}));
  EXPECT_EQ(next.find("Leg"), nullptr);
  EXPECT_TRUE(next.load(fast).error().starts_with(fast.key() + " cannot be used: "));
  EXPECT_TRUE(next.load(fast).error().ends_with("was changed after the save"));
  EXPECT_TRUE(next.load(trip).error().starts_with(trip.key() + " cannot be used: " + slow.key()));
  EXPECT_TRUE(refusal(next, mission("other", kUse)).contains("was changed after the save"));

  EXPECT_EQ(next.save(leg("1")), slow);
  EXPECT_NE(next.find("trip"), nullptr);
  EXPECT_EQ(next.save(leg("3")), fast);
  EXPECT_NE((MissionLibrary{registry, {}, &store}.find("trip")), nullptr);
}

TEST_F(LibraryTest, FliesTheFilesWhenWhatIsSavedCannotBeRead) {
  std::ofstream{folder / "names"} << "no folder";
  SavedState store{folder};
  MissionLibrary library{registry, files({leg("1")}), &store};
  EXPECT_EQ(library.list().size(), 1);
  EXPECT_NE(library.find("Leg"), nullptr);
  EXPECT_EQ(library.report().size(), 2);
  EXPECT_THROW(refusal(library, leg("3")), NotNow);
  EXPECT_THROW(library.remove("other"), NotNow);
  EXPECT_EQ(library.list().size(), 1);
}

TEST_F(LibraryTest, ADamagedNameIsLeftAloneUntilItIsDeleted) {
  SavedState before{folder};
  const Revision slow = MissionLibrary{registry, {}, &before}.save(leg("1")).value();
  std::ofstream{folder / "names" / "Leg"} << "from client\nsubtree 12";
  SavedState store{folder};
  {
    MissionLibrary flown{registry, files({leg("2")}), &store};
    EXPECT_NE(flown.find("Leg"), nullptr);
    EXPECT_EQ(flown.report().size(), 2);
    EXPECT_EQ(flown.list().size(), 1);
  }
  MissionLibrary library{registry, {}, &store};
  ASSERT_EQ(library.list(), (std::vector{Revision{.name = "Leg", .hash = ""}}));
  EXPECT_EQ(library.load(library.list()[0]).error(), library.report()[0]);
  EXPECT_THROW(refusal(library, leg("1")), NotNow);
  EXPECT_TRUE(refusal(library, mission("trip", kUse)).contains("names/Leg is damaged"));
  EXPECT_EQ(refusal(library, mission("hop", "type: GoTo, ports: { to: {} }")), "saved");
  EXPECT_TRUE(library.remove("Leg"));
  EXPECT_EQ(library.save(leg("1")), slow);
}

TEST_F(LibraryTest, ChangesNothingThatItDidNotSeeAtTheStart) {
  SavedState store{folder};
  MissionLibrary late{registry, {}, &store};
  SavedState other{folder};
  const Revision slow = MissionLibrary{registry, {}, &other}.save(leg("1")).value();
  EXPECT_THROW(refusal(late, leg("2")), NotNow);
  EXPECT_THROW(late.remove("Leg"), NotNow);
  SavedState again{folder};
  EXPECT_EQ((MissionLibrary{registry, {}, &again}.list()), std::vector{slow});
}

TEST_F(LibraryTest, AFullDiskRefusesASaveAndNothingChanges) {
  SavedState store{folder};
  const Revision slow = MissionLibrary{registry, {}, &store}.save(leg("1")).value();
  SavedState full{folder, std::chrono::minutes{1}, std::filesystem::space(folder).capacity + 1};
  MissionLibrary library{registry, files({mission("hop", "type: GoTo, ports: { to: {} }")}), &full};
  EXPECT_NE(library.find("hop"), nullptr);
  ASSERT_EQ(library.report().size(), 1);
  EXPECT_TRUE(library.report()[0].contains("is not saved: the disk of the"));
  const std::vector<Revision> before = library.list();
  EXPECT_THROW(refusal(library, leg("2")), NotNow);
  EXPECT_EQ(library.list(), before);
  EXPECT_EQ((MissionLibrary{registry, {}, &store}.list()), std::vector{slow});
}

TEST_F(LibraryTest, SaysThatTheFolderOfAnOlderCoreIsNotReadWhileItIsThere) {
  const std::filesystem::path old = folder / "library";
  std::filesystem::create_directory(old);
  SavedState store{folder};
  MissionLibrary library{registry, {}, &store};
  ASSERT_EQ(library.report().size(), 1);
  EXPECT_TRUE(library.report()[0].starts_with(old.string() + " is from an older Core"));
  const Revision slow = library.save(leg("1")).value();
  std::filesystem::remove(old);
  std::filesystem::create_directory_symlink("library", old);
  SavedState again{folder};
  const MissionLibrary next{registry, {}, &again};
  EXPECT_TRUE(next.report().empty());
  EXPECT_EQ(next.list(), std::vector{slow});
}

TEST_F(LibraryTest, ListsWhatANodeMayUseWithoutReadingAMissionAndStopsInTime) {
  SavedState store{folder};
  {
    MissionLibrary library{registry, {}, &store};
    EXPECT_TRUE(library.save(leg("1")));
    EXPECT_TRUE(library.save(mission("trip", kUse)));
  }
  const MissionLibrary next{registry, {}, &store};
  const auto now = std::chrono::steady_clock::now();
  EXPECT_FALSE(next.interfaces(now - 1s));
  const auto all = next.interfaces(now + 1h).value_or(std::map<std::string, std::vector<Port>>{});
  EXPECT_EQ(all.at("Leg"), next.find("Leg")->interface);
  EXPECT_TRUE(all.at("trip").empty());
  EXPECT_EQ(next.trees().size(), 1);
}

TEST_F(LibraryTest, AStartReadsNoRevision) {
  SavedState store{folder};
  std::vector<Revision> legs;
  {
    MissionLibrary library{registry, {}, &store};
    for (int speed = 1; speed <= 300; ++speed) {
      legs.push_back(library.save(leg(std::to_string(speed))).value());
    }
  }
  MissionLibrary next{registry, {}, &store};
  EXPECT_EQ(next.list().size(), 300);
  EXPECT_TRUE(next.trees().empty());
  EXPECT_EQ(next.find(legs[7].key().substr(0, 14))->root.ports.at("speed"), Binding{Value{8.0}});
  EXPECT_EQ(next.trees().size(), 1);
}

TEST_F(LibraryTest, ErasesOnlyWhatNoNameNoFileAndNoEditNeeds) {
  SavedState store{folder};
  std::vector<Revision> legs;
  {
    MissionLibrary library{registry, {}, &store};
    for (int speed = 1; speed <= 250; ++speed) {
      legs.push_back(library.save(leg(std::to_string(speed))).value());
    }
    EXPECT_TRUE(library.save(mission("trip", kUse)));
    legs.push_back(library.save(leg("251")).value());
  }
  const auto use = [&legs](std::size_t which) {
    return mission("by-hand", "type: '" + legs[which].key().substr(0, 14) +
                                  "', ports: { to: { x: 3, y: 4 } }");
  };
  const std::string refused_text = "type: '" + legs[2].key().substr(0, 14) + "'\n  broken: [";
  MissionLibrary library{registry, files({use(1)}), &store, {{"broken.yaml", refused_text}}};
  EXPECT_NE(library.find(legs[7].key()), nullptr);
  const std::set<std::string> edited{hex(legs[3].hash)};
  EXPECT_EQ(library.unneeded(edited).size(), 246);
  EXPECT_EQ(library.list().size(), 253);

  EXPECT_EQ(library.erase({legs[7].hash, legs[3].hash, legs[250].hash}, edited).size(), 1);
  EXPECT_EQ(library.unneeded(edited).size(), 245);
  std::vector<std::string> all;
  all.reserve(legs.size());
  for (const Revision& tree : legs) {
    all.push_back(tree.hash);
  }
  EXPECT_EQ(library.erase(all, edited).size(), 245);
  EXPECT_TRUE(library.unneeded(edited).empty());

  const std::vector<Revision> left{legs[250], legs[249], legs[3], legs[2], legs[1]};
  const auto check = [&](const MissionLibrary& core) {
    EXPECT_EQ(core.find(legs[7].key()), nullptr);
    std::vector<Revision> listed = core.list();
    std::erase_if(listed, [](const Revision& tree) { return tree.name != "Leg"; });
    EXPECT_EQ(listed, left);
    EXPECT_TRUE(std::ranges::all_of(
        left, [&core](const Revision& tree) { return core.load(tree).has_value(); }));
    EXPECT_TRUE(core.load(core.list()[6]).has_value());
  };
  check(library);
  check(MissionLibrary{registry, files({use(1)}), &store});
}

TEST_F(LibraryTest, ErasesNothingWhileItCannotKnowWhatIsNeeded) {
  {
    SavedState store{folder};
    const MissionLibrary library{registry, {}, &store, {{"a trip.yaml", ""}}};
    EXPECT_THROW(std::ignore = library.unneeded({}), NotNow);
  }
  std::ofstream{folder / "names"} << "no folder";
  SavedState store{folder};
  const MissionLibrary library{registry, {}, &store};
  EXPECT_THROW(std::ignore = library.unneeded({}), NotNow);
}

TEST_F(LibraryTest, KeepsWhatAHandWrittenFileUsesThatAClientSavedOver) {
  SavedState store{folder};
  MissionLibrary legs{registry, {}, &store};
  const Revision old = legs.save(leg("1")).value();
  EXPECT_TRUE(legs.save(leg("2")));
  const auto file = mission("trip", "type: '" + old.key() + "', ports: { to: { x: 3, y: 4 } }");
  EXPECT_TRUE((MissionLibrary{registry, files({file}), &store}.save(mission("trip", kUse))));
  const MissionLibrary library{registry, files({file}), &store};
  EXPECT_TRUE(std::ranges::none_of(library.unneeded({}), [&old](const SavedFiles::Unneeded& tree) {
    return tree.hash == old.hash;
  }));
}

TEST_F(LibraryTest, ErasesNoLastRevisionThoughTheFileOverItCouldNotBeSaved) {
  std::vector<Revision> legs;
  {
    SavedState store{folder};
    MissionLibrary library{registry, {}, &store};
    legs.push_back(library.save(leg("1")).value());
    legs.push_back(library.save(leg("2")).value());
  }
  SavedState full{folder, 1min, std::filesystem::space(folder).capacity + 1};
  MissionLibrary library{registry, files({leg("3")}), &full};
  ASSERT_EQ(library.list().size(), 3);
  for (int times = 0; times < 2; ++times) {
    library.erase({legs[0].hash, legs[1].hash, library.list()[0].hash}, {});
    EXPECT_EQ(SavedFiles{folder}.name("Leg"),
              (NameRecord{.over = {}, .newest_first = {{.hash = legs[1].hash, .subtree = true}}}));
    EXPECT_TRUE(SavedFiles{folder}.revision(legs[1].hash));
  }
  EXPECT_EQ(library.list().size(), 2);
  SavedState again{folder};
  EXPECT_EQ((MissionLibrary{registry, {}, &again}.list()), std::vector{legs[1]});
}

struct Wind {
  double speed = 0;
};
POSEIDON_STRUCT(Wind, "test.Wind", speed)

struct Sail : Action {
  In<Wind> wind{this, "wind", "", Wind{}};
  Status on_tick(TickContext& /*ctx*/) override { return Status::Success; }
};

struct MissingPluginTest : LibraryTest {
  MissingPluginTest() {
    add_composites(plugged);
    plugged.add<GoTo>("GoTo", "");
    plugged.add<Sail>("Sail", "");
  }
  static std::string windy(const std::string& uses) {
    return "poseidon: 1\ntree: trip\nblackboard: { wind: test.Wind }\nroot: { type: " + uses +
           ", ports: { to: {} } }\n";
  }
  Registry plugged;
  SavedState store{folder};
};

TEST_F(MissingPluginTest, ASavedMissionIsWholeAgainOnceThePluginIsBack) {
  Revision trip;
  {
    MissionLibrary library{plugged, {}, &store};
    EXPECT_TRUE(library.save(leg("1")));
    EXPECT_TRUE(library.save(mission("trip", kUse)));
    trip = library.save(windy("Leg")).value();
  }
  {
    MissionLibrary library{registry, {}, &store};
    EXPECT_EQ(library.find("trip"), nullptr);
    EXPECT_TRUE(library.load(trip).error().contains("'test.Wind' is not"));
    EXPECT_TRUE(library.save(leg("2")));
    EXPECT_TRUE(library.remove("Leg"));
  }
  MissionLibrary next{plugged, {}, &store};
  EXPECT_NE(next.find("trip"), nullptr);
  EXPECT_TRUE(expand(*next.find("trip"), next.trees(), plugged));
  EXPECT_TRUE((MissionLibrary{registry, {}, &store}.remove("trip")));
}

TEST_F(MissingPluginTest, ANameThatABrokenHandWrittenFileUsesIsNotDeleted) {
  const Revision slow = MissionLibrary{registry, {}, &store}.save(leg("1")).value();
  const std::string short_key = slow.key().substr(0, 10);
  for (const std::string& text : {windy("Leg"), windy(slow.key()), windy(short_key), std::string{},
                                  std::string{"L\0e\0g\0", 6}}) {
    MissionLibrary library{registry, {}, &store, {{"a trip.yaml", text}}};
    EXPECT_TRUE(library.undeletable("Leg").starts_with(
        "the hand-written file 'a trip.yaml' was refused when the Core started, and may use 'Leg'"))
        << text;
    EXPECT_THROW(library.remove("Leg"), NotNow);
  }
}

TEST_F(LibraryTest, ListsAFileThatDoesNotCompileWithoutAHash) {
  registry.add(IoManifest{.name = "Nav",
                          .description = "",
                          .telemetry = {{"a#b", type_of<Spot>(), "", 1.0}},
                          .commands = {},
                          .make = [](Ingest&, const Settings&) { return std::unique_ptr<Io>{}; }});
  MissionLibrary library{registry,
                         files({mission("slip", "type: Nowhere"), mission("user", "type: slip")})};
  EXPECT_EQ(library.list(),
            (std::vector<Revision>{{.name = "slip", .hash = {}}, {.name = "user", .hash = {}}}));
  EXPECT_EQ(library.report().size(), 2);
  const std::string odd = "poseidon: 1\ntree: Odd\nroot: { type: GoTo, ports: { to: $a#b } }\n";
  MissionLibrary uses{registry, files({odd})};
  EXPECT_EQ(uses.list(), (std::vector<Revision>{{.name = "Odd", .hash = {}}}));
  EXPECT_EQ(refusal(uses, mission("trip", "type: Odd")), "it uses 'Odd', which is not saved");
  const Revision mended = library.save(mission("slip", "type: GoTo, ports: { to: {} }")).value();
  // A running mission may be the unsaved one, with edits, so it stays until the Core restarts.
  EXPECT_EQ(
      library.list(),
      (std::vector<Revision>{mended, {.name = "slip", .hash = {}}, {.name = "user", .hash = {}}}));
  EXPECT_EQ(library.find("slip")->root.type, "GoTo");
}
}  // namespace
