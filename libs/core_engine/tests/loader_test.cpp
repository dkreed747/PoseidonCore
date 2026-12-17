#include "poseidon/core/engine/loader.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <format>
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
  void link(const std::filesystem::path& library, const char* name) const {
    std::filesystem::create_symlink(library, dir / name);
  }

  std::filesystem::path dir =
      std::filesystem::path{testing::TempDir()} /
      (std::string{"poseidon_"} + testing::UnitTest::GetInstance()->current_test_info()->name());
  Registry registry;
};

TEST_F(LoaderTest, LoadsEveryLibraryInTheDirectoryAndBelow) {
  link(STANDARD_PLUGIN, "libstandard.so");
  // A folder of plugins linked into the mount, as a compose file might arrange it.
  const std::filesystem::path elsewhere = dir.string() + "_elsewhere";
  std::filesystem::remove_all(elsewhere);
  std::filesystem::create_directories(elsewhere);
  std::filesystem::create_symlink(EXAMPLE_PLUGIN, elsewhere / "libexample.so");
  link(elsewhere, "extra/linked");
  std::ofstream{dir / "notes.txt"} << "not a library";

  EXPECT_EQ(load_plugins(dir, registry), std::vector<std::string>{});
  EXPECT_NE(registry.find_node("Inverter"), nullptr);
  EXPECT_NE(registry.find_node("AtLeast"), nullptr);
}

TEST_F(LoaderTest, RefusesWhatIsNotAPluginForThisCore) {
  link(BAD_PLUGINS, "bad");
  link(FORGE_LIBRARY, "libforge.so");
  std::ofstream{dir / "libgarbage.so"} << "garbage";
  link(STANDARD_PLUGIN, "libstandard.so");
  link(STANDARD_PLUGIN, "extra/libcopy.so");  // sorts first, yet the shipped plugin wins

  const std::vector<std::string> errors = load_plugins(dir, registry);
  const std::string text = testing::PrintToString(errors);
  EXPECT_EQ(errors.size(), 5) << text;
  const std::string stale = std::format(
      "libstale_plugin.so: built for Forge ABI {}, this Core is {}", kForgeAbi + 1, kForgeAbi);
  for (const std::string_view expected :
       {std::string_view{stale}, std::string_view{"libthrowing_plugin.so: unknown exception"},
        std::string_view{"libforge.so: not a Poseidon plugin"}, std::string_view{"libgarbage.so: "},
        std::string_view{"libcopy.so: node 'Inverter' is already registered"}}) {
    EXPECT_TRUE(text.contains(expected)) << expected << " not in " << text;
  }
  EXPECT_EQ(load_plugins(dir / "missing", registry).size(), 1);
}
}  // namespace
