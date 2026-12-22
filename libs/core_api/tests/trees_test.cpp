#include "poseidon/core/api/trees.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <format>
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

struct Leg : Action {
  Status on_tick(TickContext& /*ctx*/) override { return Status::Success; }
};

struct Say : Action {
  Status on_tick(TickContext& /*ctx*/) override { return Status::Success; }
  In<std::string> text{this, "text", "", std::string{}};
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
  registry.add<Visit>("Visit", "");
  return registry;
}

struct MemoryStore : Store {
  void put(const Kept& next) override { kept.push_back(next); }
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
        "tree: Chorus\nkind: subtree\ninterface: { inputs: { text: { type: string, "
        "default: " +
        std::string(60'000, 'a') + " } } }\nroot:\n  type: Sequence\n  children:\n";
    for (int part = 0; part < 20; ++part) {
      file += "    - { type: Say, ports: { text: $text } }\n";
    }
    save(file, 0);
  }
  // An edit of the revision there is now: takes these nodes out, then adds `type` so many times.
  std::optional<api::Trees::Edit> change(const std::vector<std::uint32_t>& out, int times,
                                         const std::string& type) {
    msg::EditTreeRequest request;
    request.set_library_id(mission);
    request.set_base_revision(revision());
    for (const std::uint32_t node : out) {
      request.add_ops()->mutable_remove()->set_node(node);
    }
    for (; times > 0; --times) {
      msg::InsertNode& insert = *request.add_ops()->mutable_insert();
      insert.set_parent(1);
      insert.mutable_node()->set_type(type);
    }
    EXPECT_LT(request.ByteSizeLong(), 2048);
    reply.Clear();
    return trees.edit(request, reply, flown);
  }
  // An edit of the revision there is now, that adds one leg for each parent.
  std::optional<api::Trees::Edit> add_legs(const std::vector<std::uint32_t>& parents) {
    msg::EditTreeRequest request;
    request.set_library_id(mission);
    request.set_base_revision(revision());
    for (const std::uint32_t parent : parents) {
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
};

TEST_F(TreesTest, ChangesADraftOnlyWhenTheEditIsKept) {
  const auto edit = add_legs({1});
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
  EXPECT_FALSE(add_legs({1, 9}));
  EXPECT_EQ(reply.header().message(), "insert: no such parent");
  EXPECT_EQ(reply.assigned_size(), 0);
  const auto edit = add_legs({1});
  ASSERT_TRUE(edit);
  EXPECT_EQ(reply.assigned(0), 3);  // the refused edit used up no ID
}

// Each insert alone is allowed, and the tree stays small. The work of all of them is what counts.
TEST_F(TreesTest, RefusesAnEditThatAddsTooManyNodesThoughItTakesThemAwayAgain) {
  msg::EditTreeRequest request;
  request.set_library_id(mission);
  request.set_base_revision(1);
  for (int times = 0; times < 2; ++times) {
    msg::InsertNode& insert = *request.add_ops()->mutable_insert();
    insert.set_parent(1);
    insert.mutable_node()->set_type("Sequence");
    for (int leg = 0; leg < 6000; ++leg) {
      insert.mutable_node()->add_children()->set_type("Leg");
    }
    request.add_ops()->mutable_remove()->set_node(3);  // the Sequence of the first insert
  }
  EXPECT_FALSE(trees.edit(request, reply, flown));
  EXPECT_EQ(reply.header().message(), kEditFull);
}

TEST_F(TreesTest, RefusesTheEditThatMakesAMissionTooLargeAndStillTakesOneThatDoesNot) {
  save_chorus();
  std::vector<std::uint32_t> added;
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
  EXPECT_EQ(reply.header().code(), msg::RESULT_CODE_INVALID_ARGUMENT);
  EXPECT_EQ(reply.header().message(), kMissionFull);
  EXPECT_EQ(reply.assigned_size(), 0);
  EXPECT_EQ(reply.revision(), 4);
  EXPECT_EQ(now().SerializeAsString(), before);

  EXPECT_TRUE(change({added[0]}, 1, "Chorus"));  // one in the place of another
  EXPECT_TRUE(change({added[0]}, 0, ""));
}

// The request is small, and what it names is not: 100 times 1.2 MB. The op that passes the limit is
// refused, not the edit once all of it is in memory.
TEST_F(TreesTest, RefusesASmallEditAtTheInsertWhoseSubtreesAreTooLarge) {
  save_chorus();
  EXPECT_FALSE(change({}, 100, "Chorus"));
  EXPECT_EQ(reply.header().code(), msg::RESULT_CODE_INVALID_ARGUMENT);
  EXPECT_EQ(reply.header().message(), kEditFull);
  EXPECT_EQ(reply.assigned_size(), 0);
  EXPECT_EQ(revision(), 1);
}

TEST_F(TreesTest, CountsWhatAnEditSets) {
  msg::EditTreeRequest request;
  request.set_library_id(mission);
  request.set_base_revision(1);
  msg::SetPort& set = *request.add_ops()->mutable_set();
  set.set_node(2);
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
  set.set_node(3);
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
  const auto edit = add_legs({1});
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
    if (const auto edit = add_legs({1})) {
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
    request.add_ops()->mutable_remove()->set_node(3);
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
    const auto edit = add_legs({1});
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
    EXPECT_EQ(now().root().children(0).id(), 3);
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

}  // namespace
