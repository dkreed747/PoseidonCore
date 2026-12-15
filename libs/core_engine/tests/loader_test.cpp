#include "poseidon/core/engine/loader.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {
using namespace poseidon;

// A fresh plugin directory per test, filled with links to built libraries.
struct LoaderTest : testing::Test {
  void SetUp() override {
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "extra");
  }
  void link(const char* library, const char* name) const {
    std::filesystem::create_symlink(library, dir / name);
  }

  std::filesystem::path dir =
      std::filesystem::path{testing::TempDir()} /
      (std::string{"poseidon_"} + testing::UnitTest::GetInstance()->current_test_info()->name());
  Registry registry;
};

TEST_F(LoaderTest, LoadsEveryLibraryInTheDirectoryAndBelow) {
  link(STANDARD_PLUGIN, "libstandard.so");
  link(EXAMPLE_PLUGIN, "extra/libexample.so");
  std::ofstream{dir / "notes.txt"} << "not a library";

  EXPECT_EQ(load_plugins(dir, registry), std::vector<std::string>{});
  EXPECT_NE(registry.find_node("Inverter"), nullptr);
  EXPECT_NE(registry.find_node("AtLeast"), nullptr);
}

TEST_F(LoaderTest, RefusesWhatIsNotAPluginForThisCore) {
  link(STALE_PLUGIN, "libstale.so");
  link(FORGE_LIBRARY, "libforge.so");
  std::ofstream{dir / "libgarbage.so"} << "garbage";
  link(STANDARD_PLUGIN, "libstandard.so");
  link(STANDARD_PLUGIN, "extra/libstandard_again.so");

  const std::vector<std::string> errors = load_plugins(dir, registry);
  const std::string text = testing::PrintToString(errors);
  EXPECT_EQ(errors.size(), 4) << text;
  for (const char* expected :
       {"libstale.so: built for Forge ABI 2, this Core is 1", "libforge.so: not a Poseidon plugin",
        "libgarbage.so: ", "libstandard.so: node 'Inverter' is already registered"}) {
    EXPECT_TRUE(text.contains(expected)) << expected << " not in " << text;
  }
  EXPECT_EQ(load_plugins(dir / "missing", registry).size(), 1);
}
}  // namespace
