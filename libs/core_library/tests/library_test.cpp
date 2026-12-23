#include "poseidon/core/library.hpp"

#include <gtest/gtest.h>
#include <sys/stat.h>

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
#include <vector>

#include "poseidon/core/yaml.hpp"

namespace {
using namespace poseidon;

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
  EXPECT_EQ(library.file(tour), to_yaml(*library.find("Tour")));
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
  EXPECT_EQ(library.save(library.file(first)), first);
  EXPECT_EQ(library.list(), (std::vector{fast, slow, first, second}));  // the newest again
  MissionLibrary peer{registry, {}};
  EXPECT_NE(refusal(peer, library.file(first)).find("no tree '" + slow.key()), std::string::npos);
  EXPECT_EQ(peer.save(library.file(slow)), slow);
  EXPECT_EQ(peer.save(library.file(first)), first);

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
  FolderStore store{folder};
  std::vector<Revision> all;
  {
    MissionLibrary library{registry, {}, &store};
    EXPECT_TRUE(library.save(leg("1")));
    EXPECT_TRUE(library.save(mission("trip", kUse)));
    EXPECT_TRUE(library.save(leg("3")));
    EXPECT_TRUE(library.save(leg("1")));  // the older one again: moved, not kept twice
    EXPECT_EQ(std::ranges::distance(std::filesystem::directory_iterator{folder}), 3);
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
                  .contains("keys, ports and paths take more than 4 MiB"));
  // One key with a long name, at each of 500 ports.
  const std::string key(10'000, 'k');
  EXPECT_EQ(refusal(library,
                    "poseidon: 1\ntree: Pace\ninterface: { inputs: { pace: float } }\n"
                    "root:\n  type: Sequence\n  children:\n"
                    "    - &n { type: GoTo, ports: { to: {}, speed: $pace } }\n" +
                        repeat("    - *n\n", 499)),
            "saved");
  EXPECT_TRUE(refusal(library, "poseidon: 1\ntree: trip\nblackboard:\n  ? " + key +
                                   "\n  : float\nroot: { type: Pace, ports: { pace: $" + key +
                                   " } }\n")
                  .contains("keys, ports and paths take more than 4 MiB"));
  // Few keys, each of a large type.
  const std::string lists = repeat("list<", 15) + "test.Spot" + repeat(">", 15);
  std::string deep = "poseidon: 1\ntree: Deep\nblackboard:\n";
  for (int key = 0; key < 100; ++key) {
    deep += std::format("  k{}: {}\n", key, lists);
  }
  EXPECT_EQ(refusal(library, deep + "root: { type: GoTo, ports: { to: {} } }\n"), "saved");
  EXPECT_TRUE(refusal(library, head + repeat("    - { type: Deep }\n", 400))
                  .contains("keys, ports and paths take more than 4 MiB"));
}

// The store may hold anything after a crash, or once someone has edited it.
TEST_F(LibraryTest, LeavesOutWhatTheStoreCannotGiveBackUntilItIsSavedAgain) {
  FolderStore store{folder};
  MissionLibrary library{registry, {}, &store};
  const Revision slow = library.save(leg("1")).value();
  const Revision fast = library.save(leg("3")).value();
  const auto path = [&](int place, const Revision& leg) {
    return folder / std::format("Leg.{}.{}.yaml", place, hex(leg.hash));
  };
  std::ofstream{path(2, fast)} << leg("9");
  ASSERT_TRUE(
      std::filesystem::create_directory(path(3, {.name = "Leg", .hash = std::string(32, '7')})));
  std::ofstream{folder / "notes.yaml"} << "not a revision";
  std::filesystem::copy(path(1, slow), folder / ("Arm.1." + hex(slow.hash) + ".yaml"));
  ASSERT_EQ(mkfifo((folder / ("Arm.2." + hex(fast.hash) + ".yaml")).c_str(), 0600), 0);
  const auto loop = folder / ("Arm.3." + hex(slow.hash) + ".yaml");
  std::filesystem::create_symlink(loop, loop);
  std::ofstream{path(1, slow)} << "";
  MissionLibrary next{registry, {}, &store};
  EXPECT_TRUE(next.list().empty());
  const auto told = [&next](const std::string& what) {
    return std::ranges::any_of(next.report(),
                               [&what](const auto& line) { return line.contains(what); });
  };
  EXPECT_EQ(next.report().size(), 6);
  EXPECT_TRUE(told(slow.key() + " is left out"));
  EXPECT_TRUE(told("its file is of 'Leg'"));

  EXPECT_EQ(next.save(leg("1")), slow);
  EXPECT_EQ(next.save(leg("3")), fast);
  EXPECT_EQ((MissionLibrary{registry, {}, &store}.list()), (std::vector{fast, slow}));
}

TEST_F(LibraryTest, FliesTheFilesWhenTheStoreCannotBeReadOrWritten) {
  std::ofstream{folder} << "no folder";
  FolderStore store{folder};
  MissionLibrary library{registry, files({leg("1")}), &store};
  EXPECT_EQ(library.list().size(), 1);
  EXPECT_NE(library.find("Leg"), nullptr);
  EXPECT_EQ(library.report().size(), 2);  // the read and the write
  EXPECT_THROW(refusal(library, leg("3")), std::runtime_error);
  EXPECT_EQ(library.list().size(), 1);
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

// A plugin changed since the save. A file still has its hash, and a new node keeps its name.
TEST_F(LibraryTest, ReadsWhatWasSavedWithOtherPlugins) {
  FolderStore store{folder};
  MissionLibrary library{registry, {}, &store};
  const Revision stay = library
                            .save(
                                "poseidon: 1\ntree: Stay\ninterface: { inputs: { at: { type: "
                                "test.Spot, default: { x: 1 } } } }\n"
                                "root: { type: GoTo, ports: { to: $at } }\n")
                            .value();
  EXPECT_TRUE(library.save(leg("1")));
  Registry other;
  add_composites(other);
  other.add<later::GoTo>("GoTo", "");
  other.add<later::GoTo>("Leg", "");
  MissionLibrary next{other, {}, &store};
  EXPECT_EQ(next.list(), std::vector{stay});
  EXPECT_EQ(next.file(stay), library.file(stay));
  ASSERT_EQ(next.report().size(), 1);
  EXPECT_NE(next.report()[0].find("'Leg' is the name of a node type"), std::string::npos);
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
  FolderStore store{folder};
  const std::string trip = mission("Atrip", kUse);
  std::vector<Revision> old;
  {
    MissionLibrary first{registry, files({leg("1"), trip}), &store};
    EXPECT_TRUE(first.report().empty());
    old = first.list();
    ASSERT_EQ(old.size(), 2);
    // The same files again are nothing new, also with the pins written.
    const auto pinned = files({first.file(old[0]), first.file(old[1])});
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
  FolderStore store{folder};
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
  FolderStore store{folder};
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
  MissionLibrary after{registry, changed, &store};
  EXPECT_EQ(after.find("Leg")->root.ports.at("speed"), Binding{Value{5.0}});
  EXPECT_EQ(after.list()[0], trip);
  // Put back, it is flown again too, though it was once saved over.
  EXPECT_EQ((MissionLibrary{registry, put_there, &store}.find("Leg")->root.ports.at("speed")),
            Binding{Value{1.0}});
  // Saved over itself, the file is what flies, and there is nothing to report.
  EXPECT_TRUE(after.save(leg("5")));
  EXPECT_TRUE(std::ranges::none_of(MissionLibrary{registry, files({leg("5")}), &store}.report(),
                                   [](const auto& line) { return line.contains("Leg"); }));
  // Saving the very revision the file made is saving over it as well.
  EXPECT_EQ(after.save(leg("1")), slow);
  EXPECT_EQ((MissionLibrary{registry, changed, &store}.find("Leg")->root.ports.at("speed")),
            Binding{Value{1.0}});
}

// The first error says too little: the file may have changed anywhere else.
TEST_F(LibraryTest, WhatIsSavedOverABrokenFileStaysTheNewestUntilAnythingInItChanges) {
  FolderStore store{folder};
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

TEST_F(LibraryTest, DeletesANameButForTheRevisionsOtherTreesArePinnedTo) {
  FolderStore store{folder};
  MissionLibrary library{registry, {}, &store};
  EXPECT_TRUE(library.remove("Leg").gone.empty());
  const Revision slow = library.save(leg("1")).value();
  const Revision trip = library.save(mission("trip", kUse)).value();
  const Revision fast = library.save(leg("3")).value();
  const Revision old = library.save(mission("hop", "type: GoTo, ports: { to: {} }")).value();
  const Revision hop = library.save(mission("hop", "type: GoTo, ports: { to: { x: 2 } }")).value();

  const auto hops = library.remove("hop");
  EXPECT_EQ(hops.gone, (std::vector{hop, old}));
  const auto legs = library.remove("Leg");
  EXPECT_EQ(legs.gone, std::vector{fast});
  EXPECT_EQ(legs.pinned, (std::map<std::string, Revision>{{slow.key(), trip}}));
  EXPECT_EQ(library.remove("Leg").pinned, legs.pinned);  // again: nothing more to do

  const auto check = [&](MissionLibrary& now) {
    EXPECT_EQ(now.list(), (std::vector{slow, trip}));
    EXPECT_EQ(now.newest().size(), 1);
    EXPECT_EQ(now.find("Leg"), nullptr);
    EXPECT_TRUE(expand(*now.find("trip"), now.trees(), registry));
    EXPECT_TRUE(refusal(now, mission("other", kUse)).contains("the name 'Leg' is gone"));
  };
  check(library);
  MissionLibrary next{registry, {}, &store};
  check(next);
  // Saved again, the name means something again. And without what is pinned to it, all of it goes.
  EXPECT_EQ(next.save(leg("1")), slow);
  EXPECT_TRUE((MissionLibrary{registry, {}, &store}.newest(slow)));
  next.remove("trip");
  EXPECT_EQ(next.remove("Leg").gone, std::vector{slow});
  EXPECT_TRUE(std::filesystem::is_empty(folder));
}

// One revision of a name may use another, and it stays for as long as that one does.
TEST_F(LibraryTest, KeepsWhatAPinnedRevisionIsPinnedTo) {
  MissionLibrary library{registry, {}};
  const Revision slow = library.save(leg("1")).value();
  const Revision nested =
      library.save("poseidon: 1\ntree: Leg\nroot: { type: Leg, ports: { to: {} } }\n").value();
  const Revision trip = library.save(mission("trip", "type: Leg")).value();
  EXPECT_EQ(library.remove("Leg").pinned,
            (std::map<std::string, Revision>{{slow.key(), nested}, {nested.key(), trip}}));
  library.remove("trip");
  EXPECT_EQ(library.remove("Leg").gone.size(), 2);
}

TEST_F(LibraryTest, ANameGoesWithItsFileAndItsRevisionsStay) {
  FolderStore store{folder};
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
  EXPECT_EQ((MissionLibrary{registry, files({leg("1")}), &store}.remove("trip").gone),
            (std::vector{saved, all[1]}));
}

// A store from before a file was told from a save.
TEST_F(LibraryTest, LearnsFromTheFileThatANameInAnOldStoreIsTheFiles) {
  FolderStore store{folder};
  const Revision slow = MissionLibrary{registry, {}, &store}.save(leg("1")).value();
  EXPECT_TRUE((MissionLibrary{registry, files({leg("1")}), &store}.newest(slow)));
  EXPECT_FALSE((MissionLibrary{registry, {}, &store}.newest(slow)));
}

// `save` of what `get` of the file's own mission gives, to drop its edits.
TEST_F(LibraryTest, SavingWhatTheFileHoldsLeavesTheNameToTheFile) {
  FolderStore store{folder};
  const auto both = files({leg("1"), mission("trip", kUse)});
  MissionLibrary library{registry, both, &store};
  const Revision trip = library.list()[1];
  EXPECT_TRUE(library.save(mission("trip", "type: GoTo, ports: { to: {} }")));
  EXPECT_EQ(library.save(library.file(trip)), trip);
  EXPECT_TRUE((MissionLibrary{registry, both, &store}.newest(trip)));
  EXPECT_FALSE((MissionLibrary{registry, files({leg("1")}), &store}.newest(trip)));
}

// What a start could not read, for a plugin that is missing or a damaged file.
TEST_F(LibraryTest, ADeletedNameDoesNotComeBackWithWhatWasLeftOut) {
  FolderStore store{folder};
  MissionLibrary library{registry, {}, &store};
  EXPECT_TRUE(library.save(mission("hop", "type: GoTo, ports: { to: {} }")));
  const Revision lost = library.save(mission("hop", "type: GoTo, ports: { to: { x: 2 } }")).value();
  store.put({.revision = lost, .text = "", .over = {}});
  EXPECT_EQ((MissionLibrary{registry, {}, &store}.remove("hop").gone.size()), 1);
  EXPECT_TRUE(std::filesystem::is_empty(folder));

  // One that a tree needs is not deleted unseen.
  const Revision slow = library.save(leg("1")).value();
  EXPECT_TRUE(library.save(mission("trip", kUse)));
  EXPECT_TRUE(library.save(leg("2")));
  store.put({.revision = slow, .text = "", .over = {}});
  MissionLibrary next{registry, {}, &store};
  EXPECT_THROW(next.remove("Leg"), NotNow);
  // The mark of a deleted name counts, though its file is damaged.
  store.put({.revision = slow, .text = "", .over = {}, .namer = Store::Namer::Nobody});
  EXPECT_EQ((MissionLibrary{registry, {}, &store}.find("Leg")), nullptr);
}

// The library knows nothing of the trees in it, nor what they are pinned to.
TEST_F(LibraryTest, AStoreThatThisStartCouldNotReadLosesNothing) {
  FolderStore store{folder};
  const std::filesystem::path aside = folder.string() + ".aside";
  std::filesystem::remove_all(aside);
  Revision slow;
  {
    MissionLibrary library{registry, {}, &store};
    slow = library.save(leg("1")).value();
    EXPECT_TRUE(library.save(mission("trip", kUse)));
  }
  std::filesystem::rename(folder, aside);
  std::ofstream{folder} << "no folder";
  MissionLibrary library{registry, {}, &store};
  ASSERT_EQ(library.report().size(), 1);
  std::filesystem::remove(folder);
  std::filesystem::rename(aside, folder);

  EXPECT_TRUE(library.save(leg("2")));
  EXPECT_TRUE(library.undeletable("Leg").contains("Start the Core again first"));
  EXPECT_THROW(library.remove("Leg"), NotNow);
  // Nor does a save take it, once it is the oldest here and there is no room for one more.
  EXPECT_EQ(library.save(leg("1")), slow);
  for (std::size_t number = 2; number < kMaxKept; ++number) {
    EXPECT_TRUE(library.save(leg(std::to_string(number + 1))));
  }
  EXPECT_THROW(refusal(library, leg("0")), NotNow);
  EXPECT_EQ(library.list().size(), kMaxKept);
  EXPECT_TRUE(library.save(leg("2")));  // which needs no room

  MissionLibrary next{registry, {}, &store};
  EXPECT_NE(next.find("trip"), nullptr);
  EXPECT_NE(next.find(slow.key()), nullptr);
  EXPECT_TRUE(next.remove("Leg").pinned.contains(slow.key()));
}

struct Wind {
  double speed = 0;
};
POSEIDON_STRUCT(Wind, "test.Wind", speed)

struct Sail : Action {
  In<Wind> wind{this, "wind", "", Wind{}};
  Status on_tick(TickContext& /*ctx*/) override { return Status::Success; }
};

// A mission with a key of a plugin's type, on a start without the plugin. Its file is left alone.
struct LeftOutTest : LibraryTest {
  LeftOutTest() {
    add_composites(plugged);
    plugged.add<GoTo>("GoTo", "");
    plugged.add<Sail>("Sail", "");
    MissionLibrary library{plugged, {}, &store};
    slow = library.save(leg("1")).value();
    std::string other = leg("1");
    other.replace(other.find("Leg"), 3, "Leg-2");
    slow2 = library.save(other).value();
    trip = library
               .save(
                   "poseidon: 1\ntree: trip\nblackboard: { wind: test.Wind }\n"
                   "root: { type: Sequence, children: [{ " +
                   std::string{kUse} + " }, { type: Leg-2, ports: { to: {} } }] }\n")
               .value();
  }
  void expect_kept() {
    const MissionLibrary next{plugged, {}, &store};
    EXPECT_NE(next.find(trip.key()), nullptr);
    EXPECT_NE(next.find(slow.key()), nullptr);
    EXPECT_NE(next.find(slow2.key()), nullptr);
  }

  Registry plugged;
  FolderStore store{folder};
  Revision slow;
  Revision slow2;
  Revision trip;
};

TEST_F(LeftOutTest, ADeleteKeepsWhatItIsPinnedTo) {
  MissionLibrary library{registry, {}, &store};
  EXPECT_EQ(library.find("trip"), nullptr);
  const Revision fast = library.save(leg("2")).value();
  const auto deleted = library.remove("Leg");
  EXPECT_EQ(deleted.gone, std::vector{fast});
  EXPECT_EQ(deleted.pinned, (std::map<std::string, Revision>{{slow.key(), trip}}));
  EXPECT_TRUE(library.remove("Leg-2").gone.empty());
  expect_kept();
}

TEST_F(LeftOutTest, ASaveIntoAFullLibraryKeepsWhatItIsPinnedTo) {
  MissionLibrary library{registry, {}, &store};
  for (std::size_t number = 1; number <= kMaxKept; ++number) {
    EXPECT_TRUE(library.save(leg(std::to_string(number + 1))));
  }
  EXPECT_EQ(library.list().size(), kMaxKept);
  expect_kept();
}

TEST_F(LeftOutTest, TheCutAtAStartKeepsWhatItIsPinnedTo) {
  MissionLibrary other{registry, {}};
  for (std::size_t number = 1; number <= kMaxKept; ++number) {
    const Revision tree = other.save(leg(std::to_string(number + 1))).value();
    store.put({.revision = tree, .text = other.file(tree), .over = {}});
  }
  EXPECT_EQ((MissionLibrary{registry, {}, &store}.list().size()), kMaxKept);
  expect_kept();
}

// As with a link to a disk that is not mounted. An empty file would never be whole again.
TEST_F(LeftOutTest, NothingGoesWhileAFileCannotBeOpened) {
  std::filesystem::path file;
  for (const auto& entry : std::filesystem::directory_iterator{folder}) {
    if (entry.path().filename().string().starts_with("trip.")) {
      file = entry.path();
    }
  }
  const std::filesystem::path aside = folder.string() + ".aside";
  std::filesystem::remove_all(aside);
  std::filesystem::rename(file, aside);
  std::filesystem::create_symlink(folder / "nowhere", file);
  MissionLibrary library{registry, {}, &store};
  try {
    library.remove("Leg");
    FAIL() << "deleted";
  } catch (const NotNow& error) {
    EXPECT_TRUE(std::string{error.what()}.starts_with("the file of " + trip.key()));
  }
  std::filesystem::rename(aside, file);
  expect_kept();
}

// As when its disk is mounted after the start. The start takes it for an empty library.
TEST_F(LeftOutTest, AFolderThatWasNotThereAtTheStartKeepsWhatItsMissionsArePinnedTo) {
  const std::filesystem::path aside = folder.string() + ".aside";
  std::filesystem::remove_all(aside);
  std::filesystem::rename(folder, aside);
  MissionLibrary library{registry, {}, &store};
  EXPECT_TRUE(library.report().empty());
  std::filesystem::rename(aside, folder);
  EXPECT_TRUE(library.save(leg("2")));
  EXPECT_THROW(library.remove("Leg"), NotNow);  // it has neither `trip` nor the `Leg` of it
  EXPECT_EQ(library.save(leg("1")), slow);
  EXPECT_EQ(library.remove("Leg").pinned.at(slow.key()), trip);
  expect_kept();
}

TEST_F(LibraryTest, ARefusedDeleteNamesTheTreeToDeleteFirst) {
  FolderStore store{folder};
  {
    MissionLibrary library{registry, {}, &store};
    const Revision slow = library.save(leg("1")).value();
    EXPECT_TRUE(library.save(
        "poseidon: 1\ntree: Leg\nkind: subtree\nroot: { type: Leg, ports: { to: {} } }\n"));
    EXPECT_TRUE(library.save(mission("trip", "type: Leg")));
    store.put({.revision = slow, .text = "", .over = {}});
  }
  MissionLibrary library{registry, {}, &store};
  const auto refused = [&library]() -> std::string {
    try {
      library.remove("Leg");
    } catch (const NotNow& error) {
      return error.what();
    }
    return "";
  };
  EXPECT_TRUE(refused().ends_with("which this Core cannot read. Delete 'trip' first"));
  library.remove("trip");
  EXPECT_EQ(refused(), "");
  EXPECT_TRUE(std::filesystem::is_empty(folder));
}

// A mission with edits, on disk while it flies. The start after a crash finds it.
struct UnsavedTest : LibraryTest {
  // Keeps `trip` with a leg to that x.
  std::string keep(MissionLibrary& library, int spot) const {
    const std::string use = std::format("type: Leg, ports: {{ to: {{ x: {} }} }}", spot);
    return library.keep_unsaved(from_yaml(mission("trip", use), registry.types()).value());
  }
  // The keys of what the store has, the unsaved ones only.
  [[nodiscard]] std::set<std::string> unsaved() const {
    std::set<std::string> keys;
    for (const Store::Kept& kept : store.read()) {
      if (kept.namer == Store::Namer::Unsaved) {
        keys.insert(kept.revision.key());
      }
    }
    return keys;
  }
  FolderStore store{folder};
  MissionLibrary library{registry, {}, &store};
  Revision slow = library.save(leg("1")).value();
  Revision trip = library.save(mission("trip", kUse)).value();
};

TEST_F(UnsavedTest, IsInNoListAndKeepsWhatItIsPinnedToOverARestart) {
  const std::string edited = keep(library, 6);
  EXPECT_EQ(unsaved(), std::set{edited});
  MissionLibrary next{registry, {}, &store, edited};
  EXPECT_TRUE(next.report().empty());
  EXPECT_EQ(next.list(), library.list());
  EXPECT_EQ(next.find(edited), nullptr);
  EXPECT_TRUE(next.newest(trip));
  EXPECT_TRUE(next.save(mission("trip", "type: GoTo, ports: { to: {} }")));
  for (std::size_t number = 1; number <= kMaxKept; ++number) {
    EXPECT_TRUE(next.save(leg(std::to_string(number + 1))));
  }
  EXPECT_EQ(next.find(trip.key()), nullptr);  // as old as `slow`, which only the edited one needs
  EXPECT_EQ(next.remove("Leg").pinned.at(slow.key()).key(), edited);
  EXPECT_EQ(unsaved(), std::set{edited});
}

TEST_F(UnsavedTest, GoesOnceTheRecordNamesAnother) {
  const std::string first = keep(library, 6);
  library.set_recorded(first);
  const std::string second = keep(library, 7);
  EXPECT_EQ(unsaved(), (std::set{first, second}));  // a crash here still finds the first
  library.set_recorded(second);
  EXPECT_EQ(unsaved(), std::set{second});
  MissionLibrary next{registry, {}, &store, second};
  next.set_recorded("");
  EXPECT_TRUE(unsaved().empty());
  EXPECT_EQ((MissionLibrary{registry, {}, &store}.list()), library.list());
}

TEST_F(UnsavedTest, ASaveMakesItATreeOfTheLibraryWhichStaysWhileTheRecordNamesIt) {
  const std::string edited = keep(library, 6);
  library.set_recorded(edited);
  const auto save = [this](int spot) {
    return library
        .save(mission("trip", std::format("type: Leg, ports: {{ to: {{ x: {} }} }}", spot)))
        .value();
  };
  EXPECT_EQ(save(6).key(), edited);
  EXPECT_TRUE(unsaved().empty());
  EXPECT_EQ(keep(library, 6), edited);
  EXPECT_TRUE(unsaved().empty());
  for (std::size_t number = 1; number <= kMaxKept; ++number) {
    save(static_cast<int>(number) + 6);
  }
  EXPECT_EQ(library.find(trip.key()), nullptr);
  EXPECT_NE(library.find(edited), nullptr);
  library.set_recorded("");
  EXPECT_NE(library.find(edited), nullptr);
  EXPECT_NE((MissionLibrary{registry, {}, &store}.find(edited)), nullptr);
}

// The cut at a start comes before anybody can tell the library what the record names.
TEST_F(UnsavedTest, TheCutAtAStartKeepsWhatTheRecordNames) {
  MissionLibrary other{registry, {}};
  for (std::size_t number = 1; number <= kMaxKept; ++number) {
    const Revision tree = other.save(leg(std::to_string(number + 1))).value();
    store.put({.revision = tree, .text = other.file(tree), .over = {}});
  }
  const Revision last = library.save(mission("trip", "type: GoTo, ports: { to: {} }")).value();
  const MissionLibrary next{registry, {}, &store, trip.key()};
  EXPECT_EQ(next.list().size(), kMaxKept);
  EXPECT_NE(next.find(trip.key()), nullptr);
  EXPECT_NE(next.find(last.key()), nullptr);
}

// As when the disk is mounted after the start: the library does not know that it is saved.
TEST_F(UnsavedTest, AnEditThatGivesASavedMissionLeavesThatSaved) {
  const std::filesystem::path aside = folder.string() + ".aside";
  std::filesystem::remove_all(aside);
  std::filesystem::rename(folder, aside);
  MissionLibrary late{registry, {}, &store};
  std::filesystem::rename(aside, folder);
  EXPECT_EQ(late.save(leg("1")), slow);
  EXPECT_EQ(keep(late, 5), trip.key());
  late.set_recorded("");
  EXPECT_NE((MissionLibrary{registry, {}, &store}.find(trip.key())), nullptr);
}

TEST_F(LibraryTest, RefusesASaveThatNoStartWouldSee) {
  FolderStore store{folder};
  MissionLibrary library{registry, {}, &store};
  const Revision slow = library.save(leg("1")).value();
  std::ofstream{folder / std::format("Leg.{}.{:0>64}.yaml", std::string(18, '9'), 0)} << "junk";
  EXPECT_THROW(refusal(library, leg("2")), std::runtime_error);
  EXPECT_EQ((MissionLibrary{registry, {}, &store}.list()), std::vector{slow});
}

TEST_F(LibraryTest, KeepsSoManyRevisionsAndForgetsTheOldestThatNothingNeeds) {
  FolderStore store{folder};
  MissionLibrary library{registry, {}, &store};
  const auto speed = [](std::size_t number) { return leg(std::to_string(number + 1)); };
  const Revision pinned = library.save(speed(0)).value();
  const Revision trip = library.save(mission("trip", kUse)).value();
  const Revision held = library.save(speed(1)).value();
  const Revision spare = library.save(speed(2)).value();
  const std::string text = library.file(spare);
  const Revision next = library.save(speed(3)).value();
  for (std::size_t number = 5; number < kMaxKept; ++number) {
    EXPECT_TRUE(library.save(speed(number)));
  }
  ASSERT_EQ(library.list().size(), kMaxKept);
  EXPECT_TRUE(library.save(speed(kMaxKept), {held.key()}));
  EXPECT_EQ(library.list().size(), kMaxKept);
  EXPECT_EQ(library.find(spare.key()), nullptr);
  for (const Revision& stays : {pinned, trip, held, next}) {
    EXPECT_NE(library.find(stays.key()), nullptr) << stays.key();
  }
  EXPECT_EQ((MissionLibrary{registry, {}, &store}.list()), library.list());

  // A store that has more, as one from before the limit, is cut at the start.
  store.put({.revision = spare, .text = text, .over = {}});
  const MissionLibrary cut{registry, {}, &store};
  EXPECT_EQ(cut.list().size(), kMaxKept);
  EXPECT_NE(cut.find(spare.key()), nullptr);  // put last, so the newest
  EXPECT_EQ(cut.find(held.key()), nullptr);
}

TEST_F(LibraryTest, RefusesOneMoreNameWhenEveryRevisionIsNeeded) {
  MissionLibrary library{registry, {}};
  const auto name = [](std::size_t number, int spot) {
    return mission("trip" + std::to_string(number),
                   std::format("type: GoTo, ports: {{ to: {{ x: {} }} }}", spot));
  };
  for (std::size_t number = 0; number < kMaxKept; ++number) {
    EXPECT_TRUE(library.save(name(number, 0)));
  }
  EXPECT_THROW(refusal(library, name(kMaxKept, 0)), NotNow);
  EXPECT_EQ(refusal(library, name(7, 1)), "saved");  // in the place of what it replaces
  library.remove("trip0");
  EXPECT_EQ(refusal(library, name(kMaxKept, 0)), "saved");
}

TEST_F(LibraryTest, ListsAFileThatDoesNotCompileWithoutAHash) {
  MissionLibrary library{registry,
                         files({mission("slip", "type: Nowhere"), mission("user", "type: slip")})};
  EXPECT_EQ(library.list(),
            (std::vector<Revision>{{.name = "slip", .hash = {}}, {.name = "user", .hash = {}}}));
  EXPECT_EQ(library.report().size(), 2);
  // `Odd` is refused by itself, for its key, but works in a mission: that must not get a hash.
  const std::string odd =
      "poseidon: 1\ntree: Odd\nblackboard: { 'a#b': test.Spot }\n"
      "root: { type: GoTo, ports: { to: {} } }\n";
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
