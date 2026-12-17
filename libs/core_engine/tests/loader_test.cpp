#include "poseidon/core/engine/loader.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>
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
  for (const char* expected :
       {"libstale_plugin.so: built for Forge ABI 9, this Core is 8",
        "libthrowing_plugin.so: unknown exception", "libforge.so: not a Poseidon plugin",
        "libgarbage.so: ", "libcopy.so: node 'Inverter' is already registered"}) {
    EXPECT_TRUE(text.contains(expected)) << expected << " not in " << text;
  }
  EXPECT_EQ(load_plugins(dir / "missing", registry).size(), 1);
}
// A node that needs a heading from the platform and steers it, and one that needs nothing.
struct Steer : Action {
  In<double> heading{this, "heading", "degrees", Ref{"nav.heading"}};
  Out<double> rudder{this, "rudder", "degrees", Ref{"helm.rudder"}};
  Out<double> log{this, "log", "degrees"};
  Status on_tick(TickContext& /*ctx*/) override { return Status::Success; }
};

TEST(Unprovided, NamesEachNodePortWhoseDefaultKeyNoIoDeclares) {
  Registry registry;
  registry.add<Steer>("Steer", "");
  EXPECT_EQ(unprovided(registry),
            (std::vector<std::string>{
                "node Steer: port 'heading' defaults to key 'nav.heading', which no Io declares",
                "node Steer: port 'rudder' defaults to key 'helm.rudder', which no Io declares"}));

  const auto none = [](Ingest& /*ingest*/, const Settings& /*settings*/) {
    return std::make_unique<Io>();
  };
  registry.add(IoManifest{.name = "compass",
                          .description = "",
                          .telemetry = {telemetry("nav.heading", Type::Float, "degrees")},
                          .commands = {},
                          .make = none});
  EXPECT_EQ(unprovided(registry),
            std::vector<std::string>{
                "node Steer: port 'rudder' defaults to key 'helm.rudder', which no Io declares"});

  registry.add(IoManifest{.name = "helm",
                          .description = "",
                          .telemetry = {},
                          .commands = {command("helm.rudder", Type::Float, "degrees", 1, 0.0)},
                          .make = none});
  EXPECT_EQ(unprovided(registry), std::vector<std::string>{});
}

}  // namespace
