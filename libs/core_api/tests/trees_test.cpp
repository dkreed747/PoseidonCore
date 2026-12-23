#include "poseidon/core/api/trees.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "poseidon/core/library.hpp"
#include "poseidon/registry.hpp"

namespace {
using namespace poseidon;
namespace msg = triton::v1;

constexpr const char* kEditFull =
    "insert: an edit adds at most 10000 nodes, 100 levels and 4 MiB of port bindings, subtrees "
    "written out";
constexpr const char* kMissionFull =
    "a mission has at most 10000 nodes, 100 levels and 4 MiB of port bindings, subtrees written "
    "out";

constexpr const char* kWholeFull =
    "the keys, ports and paths take more than 4 MiB with subtrees written out\n";

struct Leg : Action {
  Status on_tick(TickContext& /*ctx*/) override { return Status::Success; }
};

struct Say : Action {
  Status on_tick(TickContext& /*ctx*/) override { return Status::Success; }
  In<std::string> text{this, "text", "", std::string{}};
};

struct Tell : Action {
  Status on_tick(TickContext& /*ctx*/) override { return Status::Success; }
  Out<std::string> text{this, "text", ""};
};

struct Wait : Action {
  Status on_tick(TickContext& /*ctx*/) override { return Status::Success; }
  In<double> seconds{this, "seconds", "", 0.0};
};
struct Spot {
  double x = 0;
  double y = 0;
};
POSEIDON_STRUCT(Spot, "test.Spot", x, y)

struct Visit : Action {
  Status on_tick(TickContext& /*ctx*/) override { return Status::Success; }
  In<std::vector<Spot>> spots{this, "spots", "", std::vector<Spot>{}};
};

Registry nodes() {
  Registry registry;
  add_composites(registry);
  registry.add<Leg>("Leg", "");
  registry.add<Say>("Say", "");
  registry.add<Tell>("Tell", "");
  registry.add<Wait>("Wait", "");
  registry.add<Visit>("Visit", "");
  return registry;
}

struct MemoryStore : Store {
  void put(const Kept& next) override {
    remove([&next](const Revision& tree) { return tree == next.revision; });
    kept.push_back(next);
  }
  void remove(const std::function<bool(const Revision&)>& gone) override {
    std::erase_if(kept, [&gone](const Kept& one) { return gone(one.revision); });
  }
  [[nodiscard]] std::vector<Kept> read() const override { return kept; }
  std::vector<Kept> kept;
};

// One saved mission: a Sequence, node 1, of one leg, node 2.
struct TreesTest : testing::Test {
  TreesTest() { save(0); }
  void save(std::uint32_t flying) {
    mission = save("tree: route\nroot: { type: Sequence, children: [{ type: Leg }] }\n", flying);
  }
  std::uint32_t save(const std::string& file, std::uint32_t flying) {
    msg::SaveTreeRequest request;
    request.set_file("poseidon: 1\n" + file);
    msg::SaveTreeReply saved;
    trees.save(request, saved, flying);
    EXPECT_EQ(saved.header().code(), msg::RESULT_CODE_OK) << saved.header().message();
    return saved.tree().library_id();
  }
  // Saves the subtree `Chorus`: 21 nodes that take 1.2 MB, from a file of 60 KB.
  void save_chorus() {
    std::string file =
        "tree: Chorus\ninterface: { inputs: { text: { type: string, "
        "default: " +
        std::string(60'000, 'a') + " } } }\nroot:\n  type: Sequence\n  children:\n";
    for (int part = 0; part < 20; ++part) {
      file += "    - { type: Say, ports: { text: $text } }\n";
    }
    save(file, 0);
  }
  // An edit of the revision there is now: takes these nodes out, then adds `type` so many times.
  std::optional<api::Trees::Edit> change(const std::vector<std::string>& out, int times,
                                         const std::string& type) {
    msg::EditTreeRequest request;
    request.set_library_id(mission);
    request.set_base_revision(revision());
    for (const std::string& node : out) {
      request.add_ops()->mutable_remove()->set_node(node);
    }
    for (; times > 0; --times) {
      msg::InsertNode& insert = *request.add_ops()->mutable_insert();
      insert.set_parent("1");
      insert.mutable_node()->set_type(type);
    }
    EXPECT_LT(request.ByteSizeLong(), 2048);
    reply.Clear();
    return trees.edit(request, reply, flown);
  }
  // An edit of the revision there is now, that adds one leg for each parent.
  std::optional<api::Trees::Edit> add_legs(const std::vector<std::string>& parents) {
    msg::EditTreeRequest request;
    request.set_library_id(mission);
    request.set_base_revision(revision());
    for (const std::string& parent : parents) {
      msg::InsertNode& insert = *request.add_ops()->mutable_insert();
      insert.set_parent(parent);
      insert.mutable_node()->set_type("Leg");
    }
    reply.Clear();
    return trees.edit(request, reply, flown);
  }
  [[nodiscard]] msg::TreeDefinition now() const {
    msg::GetTreeRequest request;
    request.set_library_id(mission);
    msg::GetTreeReply got;
    trees.get(request, got);
    return got.tree();
  }
  [[nodiscard]] std::uint32_t revision() const { return now().revision(); }

  Registry registry = nodes();
  MemoryStore store;
  MissionLibrary library{registry, {}, &store};
  api::Trees trees{registry, library};
  std::uint32_t mission = 0;
  std::uint32_t flown = 0;  // the library ID of the mission that flies, for an edit
  msg::EditTreeReply reply;

  msg::DeleteTreeReply erase(const std::string& name, std::uint32_t flying = 0) {
    msg::DeleteTreeRequest request;
    request.set_name(name);
    msg::DeleteTreeReply deleted;
    trees.erase(request, deleted, flying);
    return deleted;
  }
  void edit_it() {
    if (const auto edit = add_legs({"1"})) {
      trees.keep(mission, edit->draft);
    }
  }
};

TEST_F(TreesTest, ChangesADraftOnlyWhenTheEditIsKept) {
  flown = mission;
  const auto edit = add_legs({"1"});
  if (!edit) {
    FAIL() << reply.header().message();
  }
  EXPECT_EQ(edit->tree.nodes.size(), 3);
  EXPECT_EQ(revision(), 1);
  EXPECT_EQ(now().root().children_size(), 1);
  trees.keep(mission, edit->draft);
  EXPECT_EQ(revision(), 2);
  EXPECT_EQ(now().root().children_size(), 2);
}

TEST_F(TreesTest, AppliesAllOpsOfAnEditOrNone) {
  EXPECT_FALSE(add_legs({"1", "9"}));
  EXPECT_EQ(reply.header().message(), "insert: no such node");
  EXPECT_EQ(reply.assigned_size(), 0);
  const auto edit = add_legs({"1"});
  ASSERT_TRUE(edit);
  EXPECT_EQ(reply.assigned(0), "3");  // the refused edit used up no ID
}

// Each insert alone is allowed, and the tree stays small. The work of all of them is what counts.
TEST_F(TreesTest, RefusesAnEditThatAddsTooManyNodesThoughItTakesThemAwayAgain) {
  msg::EditTreeRequest request;
  request.set_library_id(mission);
  request.set_base_revision(1);
  for (int times = 0; times < 2; ++times) {
    msg::InsertNode& insert = *request.add_ops()->mutable_insert();
    insert.set_parent("1");
    insert.mutable_node()->set_type("Sequence");
    for (int leg = 0; leg < 6000; ++leg) {
      insert.mutable_node()->add_children()->set_type("Leg");
    }
    request.add_ops()->mutable_remove()->set_node("3");  // the Sequence of the first insert
  }
  EXPECT_FALSE(trees.edit(request, reply, flown));
  EXPECT_EQ(reply.header().message(), kEditFull);
}

TEST_F(TreesTest, RefusesTheEditThatMakesAMissionTooLargeAndStillTakesOneThatDoesNot) {
  save_chorus();
  std::vector<std::string> added;
  for (int times = 0; times < 3; ++times) {
    const auto edit = change({}, 1, "Chorus");
    if (!edit) {
      FAIL() << reply.header().message();
    }
    added.push_back(reply.assigned(0));
    trees.keep(mission, edit->draft);
  }
  const std::string before = now().SerializeAsString();
  EXPECT_FALSE(change({}, 1, "Chorus"));
  EXPECT_EQ(reply.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_EQ(reply.header().message(), kWholeFull);
  EXPECT_EQ(reply.assigned_size(), 0);
  EXPECT_EQ(reply.revision(), 4);
  EXPECT_EQ(now().SerializeAsString(), before);

  EXPECT_TRUE(change({added[0]}, 1, "Chorus"));  // one in the place of another
  EXPECT_TRUE(change({added[0]}, 0, ""));
}

// The request is small, and what it names is not: 100 times 1.2 MB. It is refused at the limit, not
// once all of it is in memory.
TEST_F(TreesTest, RefusesASmallEditWhoseSubtreesAreTooLarge) {
  save_chorus();
  EXPECT_FALSE(change({}, 100, "Chorus"));
  EXPECT_EQ(reply.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_EQ(reply.header().message(), kWholeFull);
  EXPECT_EQ(reply.assigned_size(), 0);
  EXPECT_EQ(revision(), 1);
}

// A start's arguments hold through a live edit. On the ground there are none, and an edit is held
// to what a save is.
TEST_F(TreesTest, AnEditOfAMissionWithInputsKeepsItsArguments) {
  mission = save(
      "tree: call\ninterface: { inputs: { text: string, again: { type: string, default: b }, "
      "n: { type: int, default: 1 } } }\n"
      "root: { type: Sequence, children: [{ type: Say, ports: { text: $text } }] }\n",
      0);
  EXPECT_EQ(now().interface_size(), 3);
  EXPECT_EQ(now().interface(0).fallback_case(), msg::PortSpec::FALLBACK_NOT_SET);
  EXPECT_EQ(now().interface(1).name(), "again");
  EXPECT_EQ(now().interface(1).default_value().string_value(), "b");
  EXPECT_EQ(now().root().children(0).ports(0).key(), "text");
  // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
  const auto insert = [this](const std::string& type, const std::string& port,
                             const std::string& key) {
    msg::EditTreeRequest request;
    request.set_library_id(mission);
    request.set_base_revision(revision());
    msg::InsertNode& node = *request.add_ops()->mutable_insert();
    node.set_parent("1");
    node.set_position(9);
    node.mutable_node()->set_type(type);
    msg::PortBinding& bound = *node.mutable_node()->add_ports();
    bound.set_port(port);
    bound.set_key(key);
    reply.Clear();
    return trees.edit(request, reply, flown);
  };
  const auto ground = insert("Say", "text", "again");
  if (!ground) {
    FAIL() << reply.header().message();
  }
  EXPECT_TRUE(ground->tree.nodes.empty());
  trees.keep(mission, ground->draft);
  EXPECT_FALSE(insert("Say", "text", "nothing"));
  EXPECT_NE(reply.header().message().find("needs key 'nothing'"), std::string::npos);

  trees.started({{"text", "a"}});
  flown = mission;
  // The number would fit as a literal, and then the mission could not be saved or edited later.
  EXPECT_FALSE(insert("Wait", "seconds", "n"));
  const auto live = insert("Say", "text", "text");
  if (!live) {
    FAIL() << reply.header().message();
  }
  std::string said;
  for (const std::size_t place : live->tree.nodes.at(0).children) {
    said += std::get<std::string>(std::get<Stored>(live->tree.nodes.at(place).ports.at(0)).value());
  }
  EXPECT_EQ(said, "aba");
}

// The key that a port has while a tree is checked alone is nobody's to write.
TEST_F(TreesTest, AnEditCannotNameAPortByTheKeyItIsCheckedAs) {
  mission = save(
      "tree: call\ninterface: { inputs: { text: string } }\n"
      "root: { type: Sequence, children: [{ type: Say, ports: { text: $text } }] }\n",
      0);
  msg::EditTreeRequest request;
  request.set_library_id(mission);
  request.set_base_revision(1);
  msg::SetPort& set = *request.add_ops()->mutable_set();
  set.set_node("2");
  set.mutable_binding()->set_port("text");
  set.mutable_binding()->set_key("call:text");
  EXPECT_FALSE(trees.edit(request, reply, 0));
  EXPECT_NE(reply.header().message().find("which nothing declares"), std::string::npos)
      << reply.header().message();
}

// A struct that says nothing is small in the request and has every field in execution/state.
TEST_F(TreesTest, RefusesArgumentsThatGrowTooLarge) {
  msg::StartMissionRequest request;
  request.set_library_id(
      save("tree: tour\ninterface: { inputs: { spots: list<test.Spot> } }\n"
           "root: { type: Visit, ports: { spots: $spots } }\n",
           0));
  msg::PortValue& spots = *request.add_arguments();
  spots.set_port("spots");
  for (int count = 0; count < 5000; ++count) {
    spots.mutable_value()->mutable_list_value()->add_items()->mutable_struct_value();
  }
  EXPECT_LT(request.ByteSizeLong(), 65600);
  msg::ReplyHeader refusal;
  EXPECT_FALSE(trees.arguments(request, refusal));
  EXPECT_EQ(refusal.code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_NE(refusal.message().find("and 65600 is the most"), std::string::npos);
}

TEST_F(TreesTest, ReadsArgumentsByTheirPorts) {
  msg::StartMissionRequest request;
  request.set_library_id(
      save("tree: tour\ninterface: { inputs: { spots: list<test.Spot> } }\n"
           "root: { type: Visit, ports: { spots: $spots } }\n",
           0));
  msg::PortValue& spots = *request.add_arguments();
  spots.set_port("spots");
  auto& spot = *spots.mutable_value()->mutable_list_value()->add_items();
  spot.mutable_struct_value()->add_items()->set_int_value(3);
  msg::ReplyHeader refusal;
  const auto read = trees.arguments(request, refusal);
  if (!read) {
    FAIL() << refusal.message();
  }
  const auto shown = trees.show(request.library_id(), *read);
  ASSERT_EQ(shown.size(), 1);
  EXPECT_EQ(shown[0].value().list_value().items(0).struct_value().items(0).float_value(), 3);
  EXPECT_EQ(shown[0].value().list_value().items(0).struct_value().items_size(), 2);  // y too

  *request.add_arguments() = spots;
  spots.mutable_value()->set_bool_value(true);
  EXPECT_FALSE(trees.arguments(request, refusal));
  EXPECT_EQ(refusal.code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_EQ(refusal.message().find("input 'spots' "), 0);
}

// The mission names the subtree by its hash, so an edit changes only what the mission says of it.
TEST_F(TreesTest, EditsASubtreeThroughTheNodeThatUsesIt) {
  save(
      "tree: Echo\ninterface: { inputs: { text: string } }\n"
      "root: { type: Sequence, children: [{ type: Say, ports: { text: $text } }] }\n",
      0);
  mission = save(
      "tree: song\nroot: { type: Sequence, children: [{ type: Echo, ports: { text: la } "
      "}] }\n",
      0);
  const auto set = [this](const std::string& node, const std::string& text) {
    msg::EditTreeRequest request;
    request.set_library_id(mission);
    request.set_base_revision(revision());
    msg::SetPort& change = *request.add_ops()->mutable_set();
    change.set_node(node);
    change.mutable_binding()->set_port("text");
    change.mutable_binding()->mutable_literal()->set_string_value(text);
    reply.Clear();
    return trees.edit(request, reply, flown);
  };
  const auto edit = set("2", "lo");
  if (!edit) {
    FAIL() << reply.header().message();
  }
  trees.keep(mission, edit->draft);
  const msg::NodeDefinition echo = now().root().children(0);
  EXPECT_EQ(echo.path(), "2");
  EXPECT_EQ(echo.ports(0).literal().string_value(), "lo");
  const msg::NodeDefinition& say = echo.children(0).children(0);
  EXPECT_EQ(say.path(), "2/2");
  EXPECT_EQ(say.ports(0).literal().string_value(), "lo");

  EXPECT_FALSE(set("2/2", "ho"));
  EXPECT_EQ(reply.header().code(), msg::RESULT_CODE_INVALID_ARGUMENT);
  EXPECT_EQ(
      reply.header().message(),
      "set: node 2/2 is inside Echo, which stays as it was saved. Name node 2, which uses it");
  EXPECT_FALSE(set("1/2", "ho"));  // node 1 is a Sequence
  EXPECT_EQ(reply.header().message(), "set: no such node");
  EXPECT_FALSE(set("7/2", "ho"));
  EXPECT_EQ(reply.header().message(), "set: no such node");
  EXPECT_FALSE(add_legs({"2/1"}));
  EXPECT_TRUE(reply.header().message().starts_with("insert: node 2/1 is inside Echo,"));
  EXPECT_FALSE(change({"2/2"}, 0, ""));
  EXPECT_TRUE(reply.header().message().starts_with("remove: node 2/2 is inside Echo,"));
  EXPECT_FALSE(change({"1"}, 0, ""));
  EXPECT_EQ(reply.header().message(), "remove: the root stays");
  EXPECT_EQ(revision(), 2);
}

// A running mission takes no new keys, and keeps those it has.
TEST_F(TreesTest, TakesASubtreeWithKeysAwayAndNoneIn) {
  save("tree: Note\nblackboard: { text: string }\nroot: { type: Leg }\n", 0);
  mission =
      save("tree: song\nroot: { type: Sequence, children: [{ type: Note }, { type: Leg }] }\n", 0);
  EXPECT_FALSE(change({}, 1, "Note"));
  EXPECT_EQ(
      reply.header().message(),
      "the nodes of a subtree would share a new key, 'Note#4.text', which an edit cannot add "
      "yet. If 'text' is an output of the node that you insert or set, bind it to a key of the "
      "mission. If not, make the change in the mission's file and save it");
  const auto edit = change({"2"}, 0, "");
  if (!edit) {
    FAIL() << reply.header().message();
  }
  EXPECT_TRUE(edit->draft.whole.keys.contains("Note#2.text"));
}

TEST_F(TreesTest, SaysWhatToDoWithAnOutputThatItsSubtreeReadsAndAnEditLeavesOut) {
  save(
      "tree: Shows\ninterface: { outputs: { seen: string } }\nroot: { type: Sequence, children: [{ "
      "type: Tell, ports: { text: $seen } }, { type: Say, ports: { text: $seen } }] }\n",
      0);
  mission = save(
      "tree: song\nblackboard: { k: string }\nroot: { type: Sequence, children: [{ type: Shows, "
      "ports: { seen: $k } }] }\n",
      0);
  const std::string bind =
      "If 'seen' is an output of the node that you insert or set, bind it to a key of the mission";
  for (const std::uint32_t flying : {std::uint32_t{0}, mission}) {
    flown = flying;
    msg::EditTreeRequest request;
    request.set_library_id(mission);
    request.set_base_revision(revision());
    msg::SetPort& set = *request.add_ops()->mutable_set();
    set.set_node("2");
    set.mutable_binding()->set_port("seen");
    reply.Clear();
    EXPECT_FALSE(trees.edit(request, reply, flown));
    EXPECT_TRUE(reply.header().message().contains("'Shows#2.seen'")) << reply.header().message();
    EXPECT_TRUE(reply.header().message().contains(bind)) << reply.header().message();

    EXPECT_FALSE(change({}, 1, "Shows"));
    EXPECT_TRUE(reply.header().message().contains("'Shows#3.seen'")) << reply.header().message();

    request.clear_ops();
    msg::InsertNode& insert = *request.add_ops()->mutable_insert();
    insert.set_parent("1");
    insert.mutable_node()->set_type("Shows");
    msg::PortBinding& bound = *insert.mutable_node()->add_ports();
    bound.set_port("seen");
    bound.set_key("k");
    reply.Clear();
    EXPECT_TRUE(trees.edit(request, reply, flown)) << reply.header().message();
  }
}

TEST_F(TreesTest, CountsWhatAnEditSets) {
  msg::EditTreeRequest request;
  request.set_library_id(mission);
  request.set_base_revision(1);
  msg::SetPort& set = *request.add_ops()->mutable_set();
  set.set_node("2");
  set.mutable_binding()->set_port("text");
  set.mutable_binding()->set_key(std::string(kMaxSize, 'k'));
  EXPECT_FALSE(trees.edit(request, reply, flown));
  EXPECT_EQ(reply.header().message(), kMissionFull);
}

// A struct sent as nothing gets all its fields, and those count: also in a `set`.
TEST_F(TreesTest, CountsTheFieldsThatALiteralLeavesOut) {
  const auto edit = change({}, 1, "Visit");
  if (!edit) {
    FAIL() << reply.header().message();
  }
  trees.keep(mission, edit->draft);
  msg::EditTreeRequest request;
  request.set_library_id(mission);
  request.set_base_revision(2);
  msg::SetPort& set = *request.add_ops()->mutable_set();
  set.set_node("3");
  set.mutable_binding()->set_port("spots");
  msg::ValueList& spots = *set.mutable_binding()->mutable_literal()->mutable_list_value();
  for (int spot = 0; spot < 100'000; ++spot) {
    spots.add_items()->mutable_struct_value();
  }
  EXPECT_FALSE(trees.edit(request, reply, flown));
  EXPECT_EQ(reply.header().message(), kMissionFull);
}

TEST_F(TreesTest, RefusesANodeWhoseTypeIsTooLongToRepeat) {
  EXPECT_FALSE(change({}, 1, std::string(kMaxType + 1, 'T')));
  EXPECT_EQ(reply.header().message(), "insert: a node's type is longer than 200 bytes");
}

TEST_F(TreesTest, DropsTheEditsOfAMissionSavedAgainUnlessItFlies) {
  const auto edit = add_legs({"1"});
  if (!edit) {
    FAIL() << reply.header().message();
  }
  trees.keep(mission, edit->draft);
  save(mission);
  EXPECT_EQ(revision(), 2);
  save(0);
  EXPECT_EQ(revision(), 1);
}

// Two clients edit while nobody is in control. One read revision 3 before the save dropped it.
TEST_F(TreesTest, GivesNoRevisionTwiceSoAnEditOfDroppedOnesIsStale) {
  const auto add_leg = [this] {
    if (const auto edit = add_legs({"1"})) {
      trees.keep(mission, edit->draft);
    }
  };
  add_leg();
  add_leg();
  EXPECT_EQ(revision(), 3);
  save(0);
  add_leg();
  EXPECT_EQ(revision(), 4);
  add_leg();
  EXPECT_EQ(revision(), 5);

  for (const std::uint32_t old : {1, 2, 3}) {
    msg::EditTreeRequest request;
    request.set_library_id(mission);
    request.set_base_revision(old);
    request.add_ops()->mutable_remove()->set_node("3");
    reply.Clear();
    EXPECT_FALSE(trees.edit(request, reply, flown));
    EXPECT_EQ(reply.header().code(), msg::RESULT_CODE_STALE_REVISION);
    EXPECT_EQ(reply.revision(), 5);
  }
}

TEST_F(TreesTest, KeepsTheEditsOfSoManyMissionsAndRefusesAnotherOne) {
  std::vector<std::uint32_t> missions;
  const auto route = [](std::size_t number) {
    return std::format("tree: route{}\nroot: {{ type: Sequence, children: [{{ type: Leg }}] }}\n",
                       number);
  };
  for (std::size_t number = 0; number <= api::kMaxEditedFlying; ++number) {
    missions.push_back(save(route(number), 0));
    mission = missions.back();
    EXPECT_EQ(now().root().children_size(), 1);  // read, which takes none of the places
  }
  const auto edit_one = [&](std::size_t number) {
    mission = missions[number];
    const auto edit = add_legs({"1"});
    if (edit) {
      trees.keep(mission, edit->draft);
    }
    return edit.has_value();
  };
  for (std::size_t number = 0; number < api::kMaxEdited; ++number) {
    EXPECT_TRUE(edit_one(number)) << reply.header().message();
  }
  EXPECT_FALSE(edit_one(api::kMaxEdited));
  EXPECT_EQ(reply.header().code(), msg::RESULT_CODE_INVALID_ARGUMENT);
  EXPECT_TRUE(reply.header().message().starts_with(
      "this Core keeps the edits of at most 16 missions, and has those of route0@"))
      << reply.header().message();
  EXPECT_EQ(revision(), 1);  // it still reads, and starts, as it was saved

  // All the edits are there, with their node IDs, and each mission takes more.
  for (std::size_t number = 0; number < api::kMaxEdited; ++number) {
    mission = missions[number];
    EXPECT_EQ(revision(), 2);
    EXPECT_EQ(now().root().children(0).path(), "3");
    EXPECT_TRUE(edit_one(number));
  }
  // Each that flies takes edits all the same, one flight after another, and to an end.
  for (std::size_t number = api::kMaxEdited; number < api::kMaxEditedFlying; ++number) {
    flown = missions[number];
    EXPECT_TRUE(edit_one(number)) << reply.header().message();
    EXPECT_TRUE(edit_one(number)) << reply.header().message();
    EXPECT_FALSE(edit_one(api::kMaxEditedFlying));  // on the ground
  }
  flown = missions[api::kMaxEditedFlying];
  EXPECT_FALSE(edit_one(api::kMaxEditedFlying));
  EXPECT_TRUE(reply.header().message().starts_with("this Core keeps the edits of at most 32"));
  flown = 0;
  for (std::size_t number = 0; number <= api::kMaxEdited; ++number) {
    save(route(number), 0);  // drops its edits, and so makes room
  }
  EXPECT_TRUE(edit_one(api::kMaxEdited)) << reply.header().message();
}

// A start left it out, so it is in no list: the client gets its name and hash.
TEST_F(TreesTest, ADeleteNamesTheTreeThatOnlyTheStoreHas) {
  save("tree: Two\nroot: { type: Leg }\n", 0);
  const Revision two = library.list()[0];
  const Revision lost{.name = "lost", .hash = std::string(32, 'x')};
  store.kept.push_back({.revision = lost, .text = "root: { type: " + two.key() + " }", .over = {}});
  const auto deleted = erase("Two");
  ASSERT_EQ(deleted.kept_size(), 1);
  EXPECT_EQ(deleted.kept(0).pinned_by().name(), "lost");
  EXPECT_EQ(deleted.kept(0).pinned_by().hash(), lost.hash);
  EXPECT_EQ(deleted.kept(0).pinned_by().library_id(), 0);
}

TEST_F(TreesTest, DeletesANameWithItsEditsButNotWhileItFlies) {
  edit_it();
  EXPECT_EQ(erase("route", mission).header().code(), msg::RESULT_CODE_BUSY);
  EXPECT_EQ(revision(), 2);

  const auto deleted = erase("route");
  EXPECT_EQ(deleted.header().code(), msg::RESULT_CODE_OK);
  ASSERT_EQ(deleted.deleted_size(), 1);
  EXPECT_EQ(deleted.deleted(0).revision(), 2);
  EXPECT_EQ(deleted.kept_size(), 0);
  EXPECT_EQ(erase("route").header().message(),
            "no saved tree has the name 'route'. A delete takes a bare name, and deletes all its "
            "revisions");

  // Its library ID and its hash are of nothing now.
  msg::ReplyHeader refusal;
  EXPECT_FALSE(trees.draft(mission, refusal));
  EXPECT_EQ(refusal.code(), msg::RESULT_CODE_NOT_FOUND);
  msg::GetSavedTreeRequest request;
  request.set_hash(deleted.deleted(0).hash());
  msg::GetSavedTreeReply got;
  trees.file(request, got);
  EXPECT_EQ(got.header().code(), msg::RESULT_CODE_NOT_FOUND);
  // Saved again, it is the same revision under the same ID, without the edits.
  const std::uint32_t before = mission;
  save(0);
  EXPECT_EQ(mission, before);
  EXPECT_EQ(revision(), 1);
}

TEST_F(TreesTest, SaysWhichRevisionStaysAndWhatIsPinnedToIt) {
  save("tree: Two\nroot: { type: Sequence, children: [{ type: Leg }] }\n", 0);
  const std::uint32_t user = save("tree: trip\nroot: { type: Two }\n", 0);
  save("tree: Two\nroot: { type: Leg }\n", 0);
  const auto deleted = erase("Two");
  ASSERT_EQ(deleted.deleted_size(), 1);
  EXPECT_TRUE(deleted.deleted(0).newest());
  ASSERT_EQ(deleted.kept_size(), 1);
  EXPECT_EQ(deleted.kept(0).tree().name(), "Two");
  EXPECT_FALSE(deleted.kept(0).tree().newest());
  EXPECT_EQ(deleted.kept(0).pinned_by().name(), "trip");
  mission = user;
  EXPECT_EQ(now().root().children_size(), 1);
}

// Only the edits name it: no saved tree is pinned to it.
TEST_F(TreesTest, ASubtreeThatEditsUseOutlivesItsNameAndAFullLibrary) {
  save("tree: Two\nroot: { type: Sequence, children: [{ type: Leg }] }\n", 0);
  if (const auto edit = change({}, 1, "Two")) {
    trees.keep(mission, edit->draft);
  }

  const auto deleted = erase("Two");
  EXPECT_EQ(deleted.deleted_size(), 0);
  ASSERT_EQ(deleted.kept_size(), 1);
  EXPECT_EQ(deleted.kept(0).pinned_by().name(), "route");
  EXPECT_EQ(deleted.kept(0).pinned_by().revision(), 2);
  for (int number = 0; number < 300; ++number) {
    save(std::format("tree: other\nroot: {{ type: Say, ports: {{ text: \"{}\" }} }}\n", number), 0);
  }
  EXPECT_TRUE(add_legs({"1"})) << reply.header().message();

  save(0);  // drops the edits, so nothing needs it
  EXPECT_EQ(erase("Two").deleted_size(), 1);
}

// The library keeps 256. What flies and what has edits is not what makes room.
TEST_F(TreesTest, AFullLibraryKeepsWhatFliesAndWhatHasEdits) {
  const std::uint32_t flying = mission;
  const auto save_other = [this](int number, std::uint32_t flown) {
    mission =
        save(std::format("tree: route\nroot: {{ type: Say, ports: {{ text: \"{}\" }} }}\n", number),
             flown);
  };
  save("tree: route\nroot: { type: Sequence, children: [{ type: Leg }, { type: Leg }] }\n", flying);
  mission = 2;
  edit_it();
  ASSERT_EQ(revision(), 2);
  save_other(0, flying);
  const std::uint32_t third = mission;
  for (int number = 1; number < 300; ++number) {
    save_other(number, flying);
  }
  EXPECT_EQ(library.list().size(), kMaxKept);
  msg::ReplyHeader refusal;
  EXPECT_TRUE(trees.draft(flying, refusal));
  EXPECT_TRUE(trees.draft(2, refusal));
  EXPECT_FALSE(trees.draft(third, refusal));
  // The save that needs the room says what went.
  msg::SaveTreeRequest request;
  request.set_file("poseidon: 1\ntree: route\nroot: { type: Leg }\n");
  msg::SaveTreeReply saved;
  trees.save(request, saved, flying);
  ASSERT_EQ(saved.deleted_size(), 1);
  EXPECT_GT(saved.deleted(0).library_id(), third);
  EXPECT_FALSE(trees.draft(saved.deleted(0).library_id(), refusal));
}

}  // namespace
