#include <dlfcn.h>
#include <gtest/gtest.h>

#include "poseidon/registry.hpp"

// Loads the built plugin the way the Core will: by its two exported symbols.
TEST(StandardPlugin, RegistersThroughTheEntryPoint) {
  void* library = dlopen(STANDARD_PLUGIN, RTLD_NOW);
  ASSERT_NE(library, nullptr) << dlerror();
  // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast): dlsym returns void*.
  auto* abi = reinterpret_cast<int (*)()>(dlsym(library, "poseidon_forge_abi"));
  auto* add = reinterpret_cast<void (*)(poseidon::Registry&)>(dlsym(library, "poseidon_register"));
  // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)
  ASSERT_NE(abi, nullptr);
  ASSERT_NE(add, nullptr);
  EXPECT_EQ(abi(), poseidon::kForgeAbi);

  poseidon::Registry registry;
  add(registry);
  const poseidon::NodeManifest* inverter = registry.find_node("Inverter");
  ASSERT_NE(inverter, nullptr);
  EXPECT_EQ(inverter->kind, poseidon::Kind::Decorator);
  EXPECT_NE(inverter->make(), nullptr);
}
