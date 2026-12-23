#include "poseidon/core/engine/loader.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/engine/tree.hpp"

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
  EXPECT_EQ(errors.size(), 6) << text;
  const std::string stale = std::format(
      "libstale_plugin.so: built for Forge ABI {}, this Core is {}", kForgeAbi + 1, kForgeAbi);
  for (const std::string_view expected :
       {std::string_view{stale}, std::string_view{"libthrowing_plugin.so: unknown exception"},
        std::string_view{"libcomposite_plugin.so: node 'Shuffle' is a composite. Only the Core has "
                         "those: Sequence, Fallback and Parallel."},
        std::string_view{"libforge.so: not a Poseidon plugin"}, std::string_view{"libgarbage.so: "},
        std::string_view{"libcopy.so: node 'Inverter' is already registered"}}) {
    EXPECT_TRUE(text.contains(expected)) << expected << " not in " << text;
  }
  EXPECT_EQ(load_plugins(dir / "missing", registry).size(), 1);
}

TEST_F(LoaderTest, ARefusalOfASecondNameSaysWhoHasTheFirst) {
  link(CLASH_PLUGIN, "extra/liba.so");
  link(WIDE_PLUGIN, "libwide.so");
  link(WIDE_PLUGIN, "extra/libb.so");
  link(CLASH_PLUGIN, "extra/libc.so");
  link(STANDARD_PLUGIN, "libstandard.so");
  registry.add(NodeManifest{
      .name = "Inverter", .kind = Kind::Decorator, .description = "", .ports = {}, .make = [] {
        return std::unique_ptr<Node>{};
      }});
  const std::string wide = (dir / "libwide.so").string();
  EXPECT_EQ(
      load_plugins(dir, registry),
      (std::vector<std::string>{
          (dir / "libstandard.so").string() +
              ": node 'Inverter' is already registered. It was registered first by the Core",
          (dir / "extra/liba.so").string() +
              ": type 'example.Contact' is already registered, where field 2 is 'id: int = 0', "
              "not 'id: float = 0.0'. It was registered first by " +
              wide,
          (dir / "extra/libb.so").string() +
              ": node 'ReadsWide' is already registered. It was registered first by " + wide,
          // A refused library has what it added before it was refused.
          (dir / "extra/libc.so").string() +
              ": io 'sonar' is already registered. It was registered first by " +
              (dir / "extra/liba.so").string()}));
}

// Each reads the one stored value as its own struct, whichever plugin read it before.
TEST_F(LoaderTest, PluginsThatLayOutOneTypeDifferentlyEachReadItRight) {
  ASSERT_EQ(load_plugins(LAYOUT_PLUGINS, registry), std::vector<std::string>{});
  add_composites(registry);
  registry.add(IoManifest{
      .name = "sonar",
      .description = "",
      .telemetry = {telemetry("sonar.contact", registry.types().at("example.Contact"), "")},
      .commands = {},
      .make = [](Ingest& ingest, const Settings& /*settings*/) {
        ingest.push("sonar.contact", Record{{"range", 2.5}, {"id", 7}});
        return std::make_unique<Io>();
      }});
  NodeDef root{.type = "Sequence", .ports = {}, .children = {}};
  for (const char* type : {"ReadsNarrow", "ReadsWide", "ReadsNarrow", "ReadsWide"}) {
    root.children.push_back(
        {.type = type, .ports = {{"contact", Ref{"sonar.contact"}}}, .children = {}});
  }
  auto tree = compile({.name = "test", .keys = {}, .root = std::move(root)}, registry);
  ASSERT_TRUE(tree.has_value()) << testing::PrintToString(tree.error());
  Engine engine{registry};
  engine.start(*std::move(tree));
  EXPECT_EQ(engine.tick(1), Status::Success);
}
}  // namespace
