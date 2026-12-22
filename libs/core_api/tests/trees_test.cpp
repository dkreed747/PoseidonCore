#include "poseidon/core/api/trees.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "poseidon/core/library.hpp"
#include "poseidon/registry.hpp"

namespace {
using namespace poseidon;
namespace msg = triton::v1;

struct Leg : Action {
  Status on_tick(TickContext& /*ctx*/) override { return Status::Success; }
};

Registry nodes() {
  Registry registry;
  add_composites(registry);
  registry.add<Leg>("Leg", "");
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
    msg::SaveTreeRequest request;
    request.set_file(
        "poseidon: 1\ntree: route\nroot: { type: Sequence, children: [{ type: Leg }] }\n");
    msg::SaveTreeReply reply;
    trees.save(request, reply, flying);
    ASSERT_EQ(reply.header().code(), msg::RESULT_CODE_OK) << reply.header().message();
    mission = reply.tree().library_id();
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
    return trees.edit(request, reply);
  }
  msg::TreeDefinition now() {
    msg::GetTreeRequest request;
    request.set_library_id(mission);
    msg::GetTreeReply got;
    trees.get(request, got);
    return got.tree();
  }
  std::uint32_t revision() { return now().revision(); }

  Registry registry = nodes();
  MemoryStore store;
  MissionLibrary library{registry, {}, &store};
  api::Trees trees{registry, library};
  std::uint32_t mission = 0;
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
  EXPECT_FALSE(trees.edit(request, reply));
  EXPECT_EQ(reply.header().message(), "insert: an edit adds at most 10000 nodes");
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

}  // namespace
