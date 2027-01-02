#include "poseidon/core/api/trees.hpp"

#include <gtest/gtest.h>
#include <sys/stat.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <thread>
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
    "the keys, ports, paths and faults take more than 4 MiB with subtrees written out\n";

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

std::filesystem::path empty_folder() {
  const auto folder = std::filesystem::path{testing::TempDir()} /
                      testing::UnitTest::GetInstance()->current_test_info()->name();
  std::filesystem::remove_all(folder);
  std::filesystem::create_directory(folder);
  return folder;
}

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
  std::filesystem::path folder = empty_folder();
  SavedState store{folder};
  MissionLibrary library{registry, {}, &store};
  api::Trees trees{registry, library, {}, {}};
  std::uint32_t mission = 0;
  std::uint32_t flown = 0;
  msg::EditTreeReply reply;

  msg::DeleteTreeReply erase(const std::string& name, std::uint32_t flying = 0) {
    msg::DeleteTreeRequest request;
    request.set_name(name);
    msg::DeleteTreeReply deleted;
    trees.erase(request, deleted, flying);
    return deleted;
  }
  msg::CleanLibraryReply clean(const std::vector<std::string>& erase, bool flying = false) {
    msg::CleanLibraryRequest request;
    request.mutable_erase()->Assign(erase.begin(), erase.end());
    msg::CleanLibraryReply cleaned;
    trees.clean(request, cleaned, flying);
    return cleaned;
  }
  void start(std::uint32_t wanted) const {
    msg::ReplyHeader refusal;
    if (const auto draft = trees.draft(wanted, refusal)) {
      trees.refuse_during_a_change(*draft, wanted, 0);
    } else {
      ADD_FAILURE() << refusal.message();
    }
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

TEST_F(TreesTest, AMissionFliesAsItsRevisionUnlessItIsEdited) {
  const auto flies_as = [this] {
    msg::ReplyHeader refusal;
    const auto draft = trees.draft(mission, refusal);
    const auto tree = trees.fly(draft.value(), {});
    return tree.has_value() ? tree->hash : "it does not fly";
  };
  EXPECT_EQ(flies_as(), library.list()[0].hash);
  flown = mission;
  const auto edit = add_legs({"1"});
  if (!edit) {
    FAIL() << reply.header().message();
  }
  ASSERT_NE(edit->tree.edits, nullptr);
  EXPECT_EQ(edit->tree.edits->saved_hash, library.list()[0].hash);
  EXPECT_EQ(edit->tree.hash, sha256(edit->tree.edits->file));
  EXPECT_NE(edit->tree.hash, library.list()[0].hash);
  trees.keep(mission, edit->draft);
  EXPECT_EQ(flies_as(), edit->tree.hash);
  EXPECT_EQ(library.list().size(), 1);

  const auto back = change({"3"}, 0, "").value_or(api::Trees::Edit{}).tree;
  EXPECT_EQ(back.hash, library.list()[0].hash);
  EXPECT_EQ(back.edits, nullptr);
}

struct InterruptedTest : TreesTest {
  api::Trees::Edit edit_in_flight() {
    flown = mission;
    return add_legs({"1"}).value_or(api::Trees::Edit{});
  }
  Mission left_by(const api::Trees::Edit& edit, int restarts = 0) {
    store.keep({.phase = Phase::Mission,
                .name = "route",
                .restarts = restarts,
                .hash = edit.tree.hash,
                .edits = edit.tree.edits},
               0, std::make_shared<const Progress>());
    store.settle(std::chrono::minutes{1});
    return SavedState{folder}.interrupted();
  }
  struct Next {
    explicit Next(const InterruptedTest& last)
        : store{last.folder},
          library{last.registry, {}, &store},
          trees{last.registry, library, {}, {}} {}
    SavedState store;
    MissionLibrary library;
    api::Trees trees;
  };
};

TEST_F(InterruptedTest, GoesOnAsItWasEditedUnderTheNumberOfTheMissionThatWasEdited) {
  const api::Trees::Edit edit = edit_in_flight();
  const Mission left = left_by(edit);
  save("tree: route\nroot: { type: Leg }\n", mission);

  Next next{*this};
  const auto start = next.trees.interrupted(next.trees.take_up(left), Progress{});
  ASSERT_TRUE(start.has_value()) << start.error_or("");
  EXPECT_EQ(start->tree.nodes.size(), 3);
  EXPECT_EQ(start->tree.hash, edit.tree.hash);
  EXPECT_EQ(start->revision, 2);
  const auto listed = next.library.list();
  ASSERT_EQ(listed.size(), 2);
  EXPECT_EQ(listed[start->library_id - 1].hash, left.edits->saved_hash);
  msg::ReplyHeader refusal;
  EXPECT_EQ(next.trees.draft(start->library_id, refusal).value_or(api::Draft{}).last_id, 3);
}

TEST_F(InterruptedTest, TheEditsAreThereForTheNextStartWhereTheMissionDoesNotGoOn) {
  const api::Trees::Edit edit = edit_in_flight();
  Next next{*this};
  const auto start =
      next.trees.interrupted(next.trees.take_up(left_by(edit)), std::unexpected{"no progress"});
  EXPECT_EQ(start.error_or(""), "no progress");
  msg::ReplyHeader refusal;
  EXPECT_EQ(next.trees.draft(1, refusal).value_or(api::Draft{}).hash, edit.tree.hash);
}

TEST_F(InterruptedTest, DoesNotFlyTheMissionFromBeforeTheEditsWhenTheyAreGone) {
  const api::Trees::Edit edit = edit_in_flight();
  const Mission left = left_by(edit);
  std::filesystem::remove(folder / "revisions" / (hex(left.hash) + ".yaml"));
  Next next{*this};
  const auto start = next.trees.interrupted(next.trees.take_up(left), Progress{});
  EXPECT_TRUE(start.error_or("").contains("it is not saved here")) << start.error_or("it flies");
}

TEST_F(InterruptedTest, TheRecordNamesNoEditsThatWereDroppedWhileTheCoreWasIdle) {
  const api::Trees::Edit edit = edit_in_flight();
  const std::string saved_hash = edit.tree.edits->saved_hash;
  const auto edit_while_idle = [&] {
    flown = mission;
    store.keep({.phase = Phase::Mission, .name = "route", .hash = edit.tree.hash}, 0);
    trees.keep(mission, edit.draft);
    flown = 0;
    trees.keep(mission, add_legs({"1"}).value_or(api::Trees::Edit{}).draft);
    EXPECT_EQ(left_by(edit, SavedState::kLeftIdle).hash, edit.tree.hash);
  };
  edit_while_idle();
  trees.keep(mission, change({"3", "4"}, 0, "").value_or(api::Trees::Edit{}).draft);
  EXPECT_EQ(left_by(edit, SavedState::kLeftIdle).hash, saved_hash);
  edit_while_idle();
  save(0);
  EXPECT_EQ(left_by(edit, SavedState::kLeftIdle).hash, saved_hash);
  edit_while_idle();
  erase("route");
  EXPECT_EQ(left_by(edit, SavedState::kLeftIdle).hash, saved_hash);
}

TEST_F(InterruptedTest, DoesNotTakeAHandWrittenFileThatIsNotSavedForTheEdits) {
  Mission left = left_by(edit_in_flight());
  left.hash.clear();
  SavedState again{folder};
  TreeDef broken;
  broken.name = "route";
  broken.root.type = "NoSuchNode";
  MissionLibrary files{registry, {{"route", broken}}, &again};
  api::Trees next{registry, files, {}, {}};
  ASSERT_EQ(files.list().front(), (Revision{.name = "route", .hash = ""}));
  EXPECT_FALSE(next.take_up(left));
  msg::ReplyHeader refusal;
  EXPECT_EQ(next.draft(2, refusal).value_or(api::Draft{}).hash, left.edits->saved_hash);
}

TEST_F(InterruptedTest, ACleanUpKeepsTheEditsThatARestartInterruptedAndNoOlderOnes) {
  const api::Trees::Edit first = edit_in_flight();
  left_by(first);
  trees.keep(mission, first.draft);
  left_by(edit_in_flight());
  Next next{*this};
  msg::CleanLibraryReply cleaned;
  next.trees.clean({}, cleaned, false);
  ASSERT_EQ(cleaned.trees_size(), 1) << cleaned.ShortDebugString();
  EXPECT_EQ(cleaned.trees(0).hash(), first.tree.hash);
}

TEST_F(InterruptedTest, ACleanUpTakesTheEditsThatARestartInterruptedWhenTheirFileIsDamaged) {
  const api::Trees::Edit edit = edit_in_flight();
  const Mission left = left_by(edit);
  std::ofstream{folder / "revisions" / (hex(left.hash) + ".yaml")} << "damaged";
  Next next{*this};
  EXPECT_FALSE(next.trees.take_up(left));
  msg::CleanLibraryRequest request;
  request.add_erase(left.hash);
  msg::CleanLibraryReply cleaned;
  next.trees.clean(request, cleaned, false);
  ASSERT_EQ(cleaned.trees_size(), 1) << cleaned.ShortDebugString();
  EXPECT_EQ(cleaned.trees(0).hash(), left.hash);
}

TEST_F(TreesTest, RefusesAnEditThatMakesTheFileOfTheMissionTooLarge) {
  mission = save("tree: song\nroot: { type: Sequence, children: [{ type: Say }] }\n", 0);
  msg::EditTreeRequest request;
  request.set_library_id(mission);
  request.set_base_revision(1);
  msg::SetPort& set = *request.add_ops()->mutable_set();
  set.set_node("2");
  set.mutable_binding()->set_port("text");
  set.mutable_binding()->mutable_literal()->set_string_value(std::string(1U << 20U, 'a'));
  EXPECT_FALSE(trees.edit(request, reply, flown));
  EXPECT_EQ(reply.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_TRUE(reply.header().message().starts_with("the file is more than 1048576 bytes"))
      << reply.header().message();
}

TEST_F(TreesTest, RefusesAnEditDuringItsSaveWhichDropsTheEditsWhenItEnds) {
  const std::string text = library.file(library.list()[0].hash).value();
  const auto edit_it = [this] {
    if (const auto edit = add_legs({"1"})) {
      trees.keep(mission, edit->draft);
    }
  };
  edit_it();
  ASSERT_EQ(revision(), 2) << reply.header().message();
  const std::filesystem::path draft = folder / "names" / "saving.new";
  const std::filesystem::path gate = folder / "gate";
  ASSERT_EQ(mkfifo(draft.c_str(), S_IRUSR | S_IWUSR), 0);
  std::filesystem::create_hard_link(draft, gate);
  library.begin_request();
  msg::SaveTreeRequest request;
  request.set_file(text);
  msg::SaveTreeReply saved;
  trees.save(request, saved, 0);
  EXPECT_TRUE(saved.header().message().starts_with("not confirmed"));
  EXPECT_THROW(edit_it(), NotNow);
  EXPECT_THROW(start(mission), NotNow);
  flown = mission;
  edit_it();
  flown = 0;
  EXPECT_EQ(revision(), 3);

  std::filesystem::remove(draft);
  std::filesystem::copy_file(folder / "names" / "route", draft);
  const std::fstream opened{gate};
  for (int tries = 0; tries < 10000 && !library.changing().name.empty(); ++tries) {
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
    library.begin_request();
  }
  EXPECT_EQ(revision(), 1);
  edit_it();
  EXPECT_EQ(revision(), 4);
}

TEST_F(TreesTest, AppliesAllOpsOfAnEditOrNone) {
  EXPECT_FALSE(add_legs({"1", "9"}));
  EXPECT_EQ(reply.header().message(), "insert: no such node");
  EXPECT_EQ(reply.assigned_size(), 0);
  const auto edit = add_legs({"1"});
  ASSERT_TRUE(edit);
  EXPECT_EQ(reply.assigned(0), "3");
}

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
    request.add_ops()->mutable_remove()->set_node("3");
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

  EXPECT_TRUE(change({added[0]}, 1, "Chorus"));
  EXPECT_TRUE(change({added[0]}, 0, ""));
}

TEST_F(TreesTest, RefusesASmallEditWhoseSubtreesAreTooLarge) {
  save_chorus();
  EXPECT_FALSE(change({}, 100, "Chorus"));
  EXPECT_EQ(reply.header().code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_EQ(reply.header().message(), kWholeFull);
  EXPECT_EQ(reply.assigned_size(), 0);
  EXPECT_EQ(revision(), 1);
}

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
  EXPECT_EQ(shown[0].value().list_value().items(0).struct_value().items_size(), 2);

  *request.add_arguments() = spots;
  spots.mutable_value()->set_bool_value(true);
  EXPECT_FALSE(trees.arguments(request, refusal));
  EXPECT_EQ(refusal.code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_EQ(refusal.message().find("input 'spots' "), 0);
}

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
  EXPECT_FALSE(set("1/2", "ho"));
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

TEST_F(TreesTest, ChecksAFileInTheWordsOfASaveAndKeepsNothing) {
  edit_it();
  msg::ListSavedTreesReply before;
  trees.list({}, before);

  const std::vector<std::string> roots{"{ type: Leg }",
                                       "{ type: route }",
                                       "{ type: Nowhere, id: 7 }",
                                       "{ type: Gone@123456, id: 7 }",
                                       "{ type: Say, ports: { text: 5 }, id: 3 }",
                                       "{ type: Say, ports: { word: hi } }",
                                       "[ not closed"};
  for (const std::string& root : roots) {
    const std::string file = "poseidon: 1\ntree: route\nroot: " + root + "\n";
    msg::CheckTreeRequest request;
    request.set_file(file);
    msg::CheckTreeReply checked;
    trees.check(request, checked);
    MissionLibrary scratch{registry, {}};
    ASSERT_TRUE(scratch.save("poseidon: 1\ntree: route\nroot: { type: Leg }\n"));
    const auto saved = scratch.save(file);
    EXPECT_EQ(checked.header().code() == msg::RESULT_CODE_OK, saved.has_value()) << file;
    if (!saved) {
      EXPECT_EQ(checked.header().code(), msg::RESULT_CODE_VALIDATION_FAILED) << file;
      EXPECT_TRUE(checked.header().message().starts_with(saved.error().front())) << file;
    }
  }

  msg::ListSavedTreesReply after;
  trees.list({}, after);
  EXPECT_EQ(after.SerializeAsString(), before.SerializeAsString());
  EXPECT_EQ(revision(), 2);
}

TEST_F(TreesTest, DropsTheEditsOfAMissionSavedAgainUnlessItFlies) {
  const auto edit = add_legs({"1"});
  if (!edit) {
    FAIL() << reply.header().message();
  }
  trees.keep(mission, edit->draft);
  save(mission);
  EXPECT_EQ(revision(), 2);

  msg::SaveTreeRequest request;
  request.set_file(
      "poseidon: 1\ntree: route\nroot: { type: Sequence, children: [{ type: Leg }] }\n");
  msg::SaveTreeReply refused;
  trees.save(request, refused, 0, "'b' may not edit");
  EXPECT_EQ(refused.header().code(), msg::RESULT_CODE_PERMISSION_DENIED);
  EXPECT_TRUE(refused.header().message().ends_with("would drop. 'b' may not edit"));
  EXPECT_EQ(revision(), 2);
  request.set_file(
      "poseidon: 1\ntree: route\nroot: { type: Sequence, children: [{ type: Say }] }\n");
  msg::SaveTreeReply saved;
  trees.save(request, saved, 0, "'b' may not edit");
  EXPECT_EQ(saved.header().code(), msg::RESULT_CODE_OK);
  EXPECT_EQ(revision(), 2);

  save(0);
  EXPECT_EQ(revision(), 1);
}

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
    EXPECT_EQ(now().root().children_size(), 1);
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
  EXPECT_EQ(revision(), 1);

  for (std::size_t number = 0; number < api::kMaxEdited; ++number) {
    mission = missions[number];
    EXPECT_EQ(revision(), 2);
    EXPECT_EQ(now().root().children(0).path(), "3");
    EXPECT_TRUE(edit_one(number));
  }
  for (std::size_t number = api::kMaxEdited; number < api::kMaxEditedFlying; ++number) {
    flown = missions[number];
    EXPECT_TRUE(edit_one(number)) << reply.header().message();
    EXPECT_TRUE(edit_one(number)) << reply.header().message();
    EXPECT_FALSE(edit_one(api::kMaxEditedFlying));
  }
  flown = missions[api::kMaxEditedFlying];
  EXPECT_FALSE(edit_one(api::kMaxEditedFlying));
  EXPECT_TRUE(reply.header().message().starts_with("this Core keeps the edits of at most 32"));
  flown = 0;
  for (std::size_t number = 0; number <= api::kMaxEdited; ++number) {
    save(route(number), 0);
  }
  EXPECT_TRUE(edit_one(api::kMaxEdited)) << reply.header().message();
}

TEST_F(TreesTest, CleansWhatNoNameAndNoEditNeedsButNotWhileAnythingFlies) {
  const std::string sequence = "root: { type: Sequence, children: [{ type: Leg }] }\n";
  save("tree: hop\ninterface: { inputs: { a: { type: int, default: 1 } } }\n" + sequence, 0);
  msg::EditTreeRequest request;
  request.set_library_id(mission);
  request.set_base_revision(1);
  request.add_ops()->mutable_insert()->set_parent("1");
  request.mutable_ops(0)->mutable_insert()->mutable_node()->set_type("hop");
  if (const auto edit = trees.edit(request, reply, 0)) {
    trees.keep(mission, edit->draft);
  }
  ASSERT_EQ(revision(), 2) << reply.header().message();
  erase("hop");
  save("tree: gone\n" + sequence, 0);
  erase("gone");
  const std::uint32_t edited = mission;
  save("tree: route\nroot: { type: Sequence, children: [{ type: Leg }, { type: Leg }] }\n", 0);

  EXPECT_EQ(clean({}, true).header().code(), msg::RESULT_CODE_BUSY);
  const auto listed = clean({});
  ASSERT_EQ(listed.trees_size(), 1) << listed.ShortDebugString();
  EXPECT_EQ(listed.trees(0).name(), "gone");
  const std::string needed = library.list()[0].hash;
  const auto erased = clean({needed, listed.trees(0).hash()});
  ASSERT_EQ(erased.trees_size(), 1);
  EXPECT_EQ(erased.trees(0).hash(), listed.trees(0).hash());
  EXPECT_EQ(clean({}).trees_size(), 0);
  EXPECT_EQ(clean({listed.trees(0).hash()}).trees_size(), 0);
  EXPECT_TRUE(library.file(needed));
  msg::ReplyHeader refusal;
  EXPECT_TRUE(trees.draft(edited, refusal)) << refusal.message();
}

TEST_F(TreesTest, RefusesAStartOrAnEditOfWhatACleanUpMayStillErase) {
  const auto part = [this](int legs) {
    std::string file = "tree: Part\nroot: { type: Sequence, children: [";
    for (int leg = 0; leg < legs; ++leg) {
      file += "{ type: Leg },";
    }
    return save(file + "] }\n", 0);
  };
  const auto user = [this] {
    save("tree: Outer\nroot: { type: Sequence, children: [{ type: Part }] }\n", 0);
  };
  part(1);
  const Revision old_part = library.list()[0];
  const Revision old_route_tree = library.list()[1];
  user();
  const std::uint32_t uses_it =
      save("tree: far\nroot: { type: Sequence, children: [{ type: Outer }] }\n", 0);
  const std::uint32_t old_route = mission;
  part(2);
  user();
  save("tree: far\nroot: { type: Sequence, children: [{ type: Leg }] }\n", 0);
  mission = save("tree: route\nroot: { type: Sequence, children: [{ type: Part }] }\n", 0);
  ASSERT_EQ(clean({}).trees_size(), 4);

  const std::filesystem::path draft = folder / "names" / "saving.new";
  const std::filesystem::path gate = folder / "gate";
  ASSERT_EQ(mkfifo(draft.c_str(), S_IRUSR | S_IWUSR), 0);
  std::filesystem::create_hard_link(draft, gate);
  library.begin_request();
  EXPECT_TRUE(
      clean({old_part.hash, old_route_tree.hash}).header().message().starts_with("not confirmed"));
  EXPECT_THROW(start(old_route), NotNow);
  EXPECT_THROW(start(uses_it), NotNow);
  EXPECT_THROW(change({}, 1, old_part.key()), NotNow);
  start(mission);
  edit_it();
  EXPECT_EQ(revision(), 2) << reply.header().message();
  flown = mission;
  EXPECT_THROW(change({}, 1, old_part.key()), NotNow);
  flown = 0;
  mission = old_route;
  EXPECT_THROW(edit_it(), NotNow);

  std::filesystem::remove(draft);
  const std::fstream opened{gate};
  for (int tries = 0; tries < 10000 && !library.changing().erased.empty(); ++tries) {
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
    library.begin_request();
  }
  EXPECT_TRUE(library.changing().erased.empty());
}

TEST_F(TreesTest, DeletesANameWithItsEditsButNotWhileItFlies) {
  edit_it();
  EXPECT_EQ(erase("route", mission).header().code(), msg::RESULT_CODE_BUSY);
  EXPECT_EQ(revision(), 2);

  const auto deleted = erase("route");
  EXPECT_EQ(deleted.header().code(), msg::RESULT_CODE_OK);
  ASSERT_EQ(deleted.deleted_size(), 1);
  EXPECT_EQ(deleted.deleted(0).revision(), 2);
  EXPECT_TRUE(deleted.deleted(0).newest());
  EXPECT_EQ(erase("route").header().message(),
            "no saved tree has the name 'route'. A delete takes a bare name");

  msg::ReplyHeader refusal;
  EXPECT_FALSE(trees.draft(mission, refusal));
  EXPECT_EQ(refusal.code(), msg::RESULT_CODE_NOT_FOUND);
  msg::GetSavedTreeRequest request;
  request.set_hash(deleted.deleted(0).hash());
  msg::GetSavedTreeReply got;
  trees.file(request, got);
  EXPECT_TRUE(got.file().contains("tree: route"));
  const std::uint32_t before = mission;
  save(0);
  EXPECT_EQ(mission, before);
  EXPECT_EQ(revision(), 1);
}

TEST_F(TreesTest, ASubtreeThatEditsUseOutlivesItsName) {
  const std::uint32_t two =
      save("tree: Two\nroot: { type: Sequence, children: [{ type: Leg }] }\n", 0);
  if (const auto edit = change({}, 1, "Two")) {
    trees.keep(mission, edit->draft);
  }
  EXPECT_EQ(erase("Two").deleted_size(), 1);
  msg::ReplyHeader refusal;
  EXPECT_FALSE(trees.draft(two, refusal));
  EXPECT_EQ(refusal.code(), msg::RESULT_CODE_NOT_FOUND);
  EXPECT_TRUE(add_legs({"1"})) << reply.header().message();
}

TEST_F(TreesTest, SaysWhyARevisionCannotBeUsed) {
  const std::uint32_t lost = save("tree: lost\nroot: { type: Leg }\n", 0);
  std::filesystem::remove_all(folder / "revisions");
  MissionLibrary next{registry, {}, &store};
  const api::Trees after{registry, next, {}, {}};
  msg::ReplyHeader refusal;
  EXPECT_FALSE(after.draft(lost, refusal));
  EXPECT_EQ(refusal.code(), msg::RESULT_CODE_VALIDATION_FAILED);
  EXPECT_TRUE(refusal.message().contains("it is not saved here")) << refusal.message();
}

struct FallbackTest : testing::Test {
  static msg::GetTreeReply get(const api::Trees& trees) {
    msg::GetTreeRequest request;
    request.set_fallback(true);
    msg::GetTreeReply reply;
    trees.get(request, reply);
    return reply;
  }
  Registry registry = nodes();
};

TEST_F(FallbackTest, IsReadAsItFliesWhateverWasSavedOverTheSubtreeItUses) {
  const TreeDef pause_of_the_file{
      .name = "Pause",
      .keys = {},
      .root = {.type = "Wait", .ports = {{"seconds", Ref{"seconds"}}}, .children = {}, .id = 1},
      .interface = {{.name = "seconds",
                     .direction = Port::Direction::In,
                     .type = Type::Float,
                     .description = "",
                     .fallback = {}}}};
  const Library files{{"Pause", pause_of_the_file}};
  SavedState store{empty_folder()};
  MissionLibrary library{registry, files, &store};
  ASSERT_TRUE(
      library.save("poseidon: 1\ntree: Pause\n"
                   "interface: { inputs: { text: { type: string } } }\n"
                   "root: { type: Say, ports: { text: $text } }\n"));
  const TreeDef home{
      .name = "home",
      .keys = {},
      .root = {
          .type = "Sequence",
          .ports = {},
          .children = {{.type = "Leg", .ports = {}, .children = {}, .id = 2},
                       {.type = "Pause", .ports = {{"seconds", 3.0}}, .children = {}, .id = 3}},
          .id = 1}};
  const api::Trees trees{registry, library, expand(home, files, registry).value(), files};

  const msg::GetTreeReply reply = get(trees);
  EXPECT_EQ(reply.header().code(), msg::RESULT_CODE_OK) << reply.header().message();
  EXPECT_EQ(reply.tree().name(), "home");
  EXPECT_EQ(reply.tree().library_id(), 0);
  const msg::NodeDefinition& pause = reply.tree().root().children(1);
  EXPECT_EQ(pause.type(), "Pause");
  EXPECT_EQ(pause.path(), "3");
  ASSERT_EQ(pause.ports_size(), 1);
  EXPECT_EQ(pause.ports(0).literal().float_value(), 3);
  ASSERT_EQ(pause.children_size(), 1);
  EXPECT_EQ(pause.children(0).type(), "Wait");
  EXPECT_EQ(pause.children(0).path(), "3/1");
  EXPECT_EQ(pause.children(0).ports(0).literal().float_value(), 3);
}

TEST_F(FallbackTest, IsNotFoundWhereThePlatformFileNamesNone) {
  MissionLibrary library{registry, {}};
  const msg::GetTreeReply reply = get(api::Trees{registry, library, {}, {}});
  EXPECT_EQ(reply.header().code(), msg::RESULT_CODE_NOT_FOUND);
  EXPECT_EQ(reply.header().message(), "the platform file of this Core names no fallback tree");
  EXPECT_FALSE(reply.has_tree());
}
}  // namespace
