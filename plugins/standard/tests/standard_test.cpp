#include <dlfcn.h>
#include <gtest/gtest.h>

#include "poseidon/registry.hpp"

namespace {
using poseidon::Status;

// A decorator's view of the engine: one child whose next status the test sets.
struct OneChild : poseidon::TickContext {
  Status child = Status::Success;
  int child_ticks = 0;

  [[nodiscard]] const poseidon::Value* input(std::string_view /*port*/) const override {
    return nullptr;
  }
  void output(std::string_view /*port*/, poseidon::Value /*value*/) override {}
  [[nodiscard]] double now() const override { return 0; }
  void fault(std::string_view /*what*/) override {}
  [[nodiscard]] std::size_t child_count() const override { return 1; }
  Status tick_child(std::size_t /*index*/) override {
    ++child_ticks;
    return child;
  }
};

// Loads the built plugin the way the Core will: by its two exported symbols.
class StandardPlugin : public testing::Test {
 protected:
  void SetUp() override {
    void* library = dlopen(STANDARD_PLUGIN, RTLD_NOW);
    ASSERT_NE(library, nullptr) << dlerror();
    // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast): dlsym returns void*.
    auto* abi = reinterpret_cast<int (*)()>(dlsym(library, "poseidon_forge_abi"));
    auto* add =
        reinterpret_cast<void (*)(poseidon::Registry&)>(dlsym(library, "poseidon_register"));
    // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)
    ASSERT_NE(abi, nullptr);
    ASSERT_NE(add, nullptr);
    ASSERT_EQ(abi(), poseidon::kForgeAbi);
    add(registry_);
  }

  [[nodiscard]] const poseidon::Registry& registry() const { return registry_; }

 private:
  poseidon::Registry registry_;
};

TEST_F(StandardPlugin, InverterSwapsSuccessAndFailureAndPassesRunning) {
  const poseidon::NodeManifest* manifest = registry().find_node("Inverter");
  ASSERT_NE(manifest, nullptr);
  EXPECT_EQ(manifest->kind, poseidon::Kind::Decorator);
  const std::unique_ptr<poseidon::Node> inverter = manifest->make();

  OneChild ctx;
  EXPECT_EQ(inverter->tick(ctx), Status::Failure);
  ctx.child = Status::Failure;
  EXPECT_EQ(inverter->tick(ctx), Status::Success);
  ctx.child = Status::Running;
  EXPECT_EQ(inverter->tick(ctx), Status::Running);
  EXPECT_EQ(ctx.child_ticks, 3);  // exactly one child tick per tick
}
}  // namespace
