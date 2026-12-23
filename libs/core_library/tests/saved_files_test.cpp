#include "poseidon/core/saved_files.hpp"

#include <gtest/gtest.h>
#include <sys/stat.h>

#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <set>
#include <stdexcept>
#include <string>

#include "poseidon/core/engine/tree.hpp"
#include "poseidon/core/yaml.hpp"

namespace {
using namespace poseidon;

struct SavedFilesTest : testing::Test {
  SavedFilesTest() {
    std::filesystem::remove_all(folder);
    std::filesystem::create_directory(folder);
  }
  [[nodiscard]] std::filesystem::path file_of(const std::string& hash) const {
    return folder / "revisions" / (hex(hash) + ".yaml");
  }
  static std::string text_of(const std::filesystem::path& path) {
    std::ifstream file{path};
    return {std::istreambuf_iterator<char>{file}, {}};
  }

  std::filesystem::path folder = std::filesystem::path{testing::TempDir()} /
                                 testing::UnitTest::GetInstance()->current_test_info()->name();
  SavedFiles saved{folder};
  std::string one = sha256("one");
  std::string two = sha256("two");
};

TEST_F(SavedFilesTest, ANameIsAFileOfItsRevisionsNewestFirst) {
  EXPECT_TRUE(saved.names().empty());
  EXPECT_FALSE(saved.name("Leg"));
  const NameRecord leg{.from = NameRecord::From::File,
                       .over = {},
                       .newest_first = {{.hash = two, .subtree = true}, {.hash = one}}};
  const NameRecord trip{.over = two, .newest_first = {{.hash = one}}};
  saved.write_name("Leg", {.over = {}, .newest_first = {{.hash = one}}});
  saved.write_name("Leg", leg);
  saved.write_name("trip", trip);
  EXPECT_EQ(text_of(folder / "names" / "Leg"),
            std::format("from file\nsubtree {}\nmission {}\n", hex(two), hex(one)));
  EXPECT_EQ(text_of(folder / "names" / "trip"),
            std::format("from client\nover {}\nmission {}\n", hex(two), hex(one)));

  const SavedFiles next{folder};
  EXPECT_EQ(next.names(), (SavedFiles::Names{{"Leg", leg}, {"trip", trip}}));
  saved.remove_name("Leg");
  EXPECT_EQ(next.names(), (SavedFiles::Names{{"trip", trip}}));
}

TEST_F(SavedFilesTest, ADamagedNameIsAnErrorAndNotAnotherMeaning) {
  saved.write_name("trip", {.over = {}, .newest_first = {{.hash = one}}});
  const std::string whole = text_of(folder / "names" / "trip");
  for (const std::string& text :
       {std::string{}, std::string{"from client\n"}, std::string{"from nobody\n"},
        whole.substr(0, whole.size() - 1), whole.substr(0, 30) + "\n", whole + "later 12\n",
        whole + "mission " + std::string(64, 'z') + "\n", whole + "\n"}) {
    std::ofstream{folder / "names" / "trip"} << text;
    EXPECT_EQ(saved.names().at("trip").error(),
              (folder / "names" / "trip").string() + " is damaged")
        << text;
  }
  std::filesystem::remove(folder / "names" / "trip");
  std::filesystem::create_symlink("nowhere", folder / "names" / "trip");
  EXPECT_FALSE(saved.names().at("trip"));
}

TEST_F(SavedFilesTest, ARevisionProvesItsHash) {
  EXPECT_EQ(saved.revision(one).error(), "it is not saved here");
  saved.write_revision(one, "one");
  EXPECT_EQ(saved.revision(one), "one");
  std::ofstream{file_of(one)} << "two";
  EXPECT_EQ(saved.revision(one).error(), file_of(one).string() + " was changed after the save");
  saved.write_revision(one, "one");
  EXPECT_EQ(saved.revision(one), "one");
}

TEST_F(SavedFilesTest, OpensNoFileThatWouldHangOrFillTheMemory) {
  std::filesystem::create_directory(folder / "revisions");
  ASSERT_EQ(mkfifo(file_of(one).c_str(), S_IRUSR | S_IWUSR), 0);
  EXPECT_FALSE(saved.revision(one));
  std::filesystem::create_symlink(file_of(two), file_of(two));
  EXPECT_FALSE(saved.revision(two));
  std::filesystem::create_directory(file_of(sha256("folder")));
  EXPECT_FALSE(saved.revision(sha256("folder")));
  const std::string large(kMaxText + 1, '#');
  std::ofstream{file_of(sha256(large))} << large;
  EXPECT_TRUE(saved.revision(sha256(large)).error().ends_with("is too large"));
}

TEST_F(SavedFilesTest, AFullDiskRefusesARevisionAndKeepsWhatIsThere) {
  saved.write_revision(one, "one");
  std::filesystem::create_symlink("/dev/full", folder / "revisions" / "saving.new");
  EXPECT_THROW(saved.write_revision(two, "two"), std::runtime_error);
  std::filesystem::remove(folder / "revisions" / "saving.new");
  SavedFiles full{folder, std::uint64_t{1} << 60U};
  EXPECT_THROW(full.write_revision(two, "two"), NotNow);
  EXPECT_FALSE(full.revision(two));
  EXPECT_EQ(full.revision(one), "one");
  full.write_name("trip", {.over = {}, .newest_first = {{.hash = one}}});
  EXPECT_TRUE(full.names().contains("trip"));
}

TEST_F(SavedFilesTest, ALinkLoopInPlaceOfTheOlderFolderIsNoFolder) {
  EXPECT_FALSE(saved.has_old_library());
  std::filesystem::create_directory_symlink("library", folder / "library");
  EXPECT_FALSE(saved.has_old_library());
  std::filesystem::remove(folder / "library");
  std::filesystem::create_directory(folder / "library");
  EXPECT_TRUE(saved.has_old_library());
}

TEST_F(SavedFilesTest, FindsEveryPinInAFile) {
  EXPECT_EQ(pins_in("type: Leg@" + hex(one) + "\n  type: 'hop@3fa9c2', note: a@b me@x @"),
            (std::set<std::string>{hex(one), "3fa9c2", "b"}));
}

struct UnneededTest : SavedFilesTest {
  std::string put(const std::string& name, const std::string& uses = "") {
    const std::string text = "poseidon: 1\ntree: " + name + "\nroot: { type: '" + uses + "' }\n";
    saved.write_revision(sha256(text), text);
    return sha256(text);
  }
  [[nodiscard]] std::set<std::string> unneeded(const std::set<std::string>& digits = {}) const {
    std::set<std::string> names;
    for (const SavedFiles::Unneeded& tree : saved.unneeded(digits)) {
      names.insert(tree.name);
      EXPECT_EQ(tree.bytes, std::filesystem::file_size(file_of(tree.hash)));
    }
    return names;
  }
  [[nodiscard]] std::string refusal() const {
    try {
      return std::format("{} are listed", saved.unneeded({}).size());
    } catch (const NotNow& error) {
      return error.what();
    }
  }

  std::string arm = put("arm");
  std::string leg = put("leg", "arm@" + hex(arm));
  std::string old_trip = put("old", "leg@" + hex(leg));
  std::string trip = put("trip", "leg@" + hex(leg).substr(0, 8));
  std::string spare = put("spare");
};

TEST_F(UnneededTest, NeedsTheNewestOfANameAndAllThatItIsPinnedTo) {
  saved.write_name("trip", {.over = {}, .newest_first = {{.hash = trip}, {.hash = old_trip}}});
  std::ofstream{folder / "revisions" / "notes.yaml"} << "mine";
  EXPECT_EQ(unneeded(), (std::set<std::string>{"old", "spare"}));
  EXPECT_EQ(unneeded({hex(spare).substr(0, 6)}), std::set<std::string>{"old"});
  SavedFiles::Erased erased;
  saved.erase({old_trip, spare, trip}, {}, erased);
  EXPECT_EQ(erased.trees.size(), 2);
  EXPECT_EQ(saved.name("trip"), (NameRecord{.over = {}, .newest_first = {{.hash = trip}}}));
  EXPECT_TRUE(unneeded().empty());
  EXPECT_FALSE(saved.revision(spare));
  saved.write_revision(spare, "poseidon: 1\ntree: spare\nroot: { type: '' }\n");
  EXPECT_TRUE(saved.revision(spare));
  saved.remove_name("trip");
  EXPECT_EQ(unneeded(), (std::set<std::string>{"arm", "leg", "spare", "trip"}));
}

TEST_F(UnneededTest, SaysNothingWhileAFileThatSaysWhatIsNeededCannotBeRead) {
  EXPECT_EQ(refusal(), (folder / "names").string() +
                           " is missing, so nobody knows which revisions are needed");
  saved.write_name("trip", {.over = {}, .newest_first = {{.hash = trip}}});
  std::filesystem::permissions(file_of(leg), std::filesystem::perms::none);
  if (!std::ifstream{file_of(leg)}) {
    EXPECT_EQ(refusal(),
              file_of(leg).string() +
                  " cannot be opened, so nobody knows which revisions it needs. Save it again");
  }
  std::filesystem::permissions(file_of(leg), std::filesystem::perms::owner_all);
  std::ofstream{file_of(leg)} << "changed";
  EXPECT_EQ(
      refusal(),
      file_of(leg).string() +
          " was changed after the save, so nobody knows which revisions it needs. Save it again");
  std::filesystem::remove(file_of(trip));
  EXPECT_TRUE(refusal().starts_with("the newest revision of 'trip' is not in ")) << refusal();
  std::ofstream{folder / "names" / "leg"} << "mission 12";
  EXPECT_TRUE(
      refusal().starts_with((folder / "names" / "leg").string() + " is damaged, so nobody"));
  EXPECT_TRUE(refusal().contains("Delete 'leg', and then save again the revision to keep"));
}
}  // namespace
