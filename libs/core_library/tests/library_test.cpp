#include "poseidon/core/library.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <memory>
#include <set>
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
      "poseidon: 1\ntree: Leg\nkind: subtree\ninterface: {{ inputs: {{ to: test.Spot }} }}\n"
      "root: {{ type: GoTo, ports: {{ to: $to, speed: {} }} }}\n",
      speed);
}
constexpr std::string_view kUse = "type: Leg, ports: { to: { x: 5 } }";

struct LibraryTest : testing::Test {
  LibraryTest() {
    add_composites(registry);
    registry.add<GoTo>("GoTo", "");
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
};

// The hash is a promise to every other Core and to every store on disk: it changes with the file
// format, never by accident.
TEST_F(LibraryTest, ARevisionIsTheHashOfItsWholeFile) {
  MissionLibrary library{registry, {}};
  const std::string whole =
      "poseidon: 1\ntree: Tour\nkind: subtree\nblackboard: { mark: test.Spot }\n"
      "interface: { inputs: { speed: { type: float, default: 2, description: metres }, spare: int "
      "} }\n"
      "root: { type: Sequence, children: [\n"
      "  { type: GoTo, ports: { to: { x: 5 }, speed: $speed, dwell: 60s } },\n"
      "  { type: GoTo, ports: { to: {} } }] }\n";
  const Revision tour = library.save(whole).value();
  EXPECT_EQ(tour.key(), "Tour@8a0f58e78803c0f1");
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
  MissionLibrary peer{registry, {}};
  EXPECT_NE(refusal(peer, library.file(first)).find("no tree '" + slow.key()), std::string::npos);
  EXPECT_EQ(peer.save(library.file(slow)), slow);
  EXPECT_EQ(peer.save(library.file(first)), first);

  // Six digits of a hash, as a person sees it, make a pin.
  const auto use = [](std::string_view leg) {
    return mission("trip", std::format("type: {}, ports: {{ to: {{ x: 5 }} }}", leg));
  };
  EXPECT_EQ(library.save(use(slow.key().substr(0, 10))), first);
  EXPECT_EQ(refusal(library, use("Leg@")), "several revisions are 'Leg@'");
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

// Inside a subtree a port or a key hides a world key of its name.
TEST_F(LibraryTest, SavesASubtreeWithAPortNamedAsAWorldKey) {
  registry.add(IoManifest{.name = "Nav",
                          .description = "",
                          .telemetry = {{"example.spot", type_of<Spot>(), "", 1.0, {}}},
                          .commands = {},
                          .make = [](Ingest&, const Settings&) { return std::unique_ptr<Io>{}; }});
  MissionLibrary library{registry, {}};
  EXPECT_EQ(refusal(library,
                    "poseidon: 1\ntree: Go\nkind: subtree\ninterface: { inputs: { "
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
  EXPECT_EQ(refusal(library, mission("trip", "type: Leg")), "node 0 (GoTo): port 'to' is required");
}

// The files are named so that the mission comes before the subtree it uses.
TEST_F(LibraryTest, SavesTheFilesPutThereByHandSubtreesFirst) {
  const MissionLibrary first{registry, files({leg("1"), mission("Atrip", kUse)})};
  EXPECT_TRUE(first.report().empty());
  const std::vector<Revision> all = first.list();
  ASSERT_EQ(all.size(), 2);
  EXPECT_EQ(first.find("Atrip")->root.type, all[1].key());
  // Also with the pins written.
  const MissionLibrary pinned{registry, files({first.file(all[0]), first.file(all[1])})};
  EXPECT_EQ(pinned.list(), all);
}

TEST_F(LibraryTest, ListsAFileThatDoesNotCompileWithoutAHash) {
  MissionLibrary library{registry,
                         files({mission("slip", "type: Nowhere"), mission("user", "type: slip")})};
  EXPECT_EQ(library.list(), (std::vector<Revision>{{.name = "slip"}, {.name = "user"}}));
  EXPECT_EQ(library.report().size(), 2);
  // `Odd` is refused by itself, for its key, but works in a mission: that must not get a hash.
  const std::string odd =
      "poseidon: 1\ntree: Odd\nkind: subtree\nblackboard: { 'a#b': test.Spot }\n"
      "root: { type: GoTo, ports: { to: {} } }\n";
  MissionLibrary uses{registry, files({odd})};
  EXPECT_EQ(uses.list(), (std::vector<Revision>{{.name = "Odd"}}));
  EXPECT_EQ(refusal(uses, mission("trip", "type: Odd")), "it uses 'Odd', which is not saved");
  const Revision mended = library.save(mission("slip", "type: GoTo, ports: { to: {} }")).value();
  EXPECT_EQ(library.list(), (std::vector<Revision>{mended, {.name = "user"}}));
}
}  // namespace
