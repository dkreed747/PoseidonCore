#include "poseidon/core/saved_files.hpp"

#include <gtest/gtest.h>
#include <sys/stat.h>

#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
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
}  // namespace
