#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "poseidon/core/engine/loader.hpp"
#include "poseidon/core/engine/tree.hpp"
#include "poseidon/version.hpp"

// Starts the Core as far as it goes today: loads every plugin and prints the catalog. The
// plugin directory is $POSEIDON_PLUGINS, or lib/poseidon/plugins beside the installed bin/.
int main() {
  try {
    std::cout << "poseidon-core " << poseidon::version() << '\n';
    const char* chosen = std::getenv("POSEIDON_PLUGINS");
    const std::filesystem::path plugins =
        chosen != nullptr ? chosen
                          : std::filesystem::canonical("/proc/self/exe").parent_path() /
                                "../lib/poseidon/plugins";
    poseidon::Registry registry;
    poseidon::add_composites(registry);
    const std::vector<std::string> refused = poseidon::load_plugins(plugins, registry);
    for (const poseidon::NodeManifest& node : registry.nodes()) {
      std::cout << "node " << node.name << '\n';
    }
    for (const poseidon::IoManifest& platform : registry.ios()) {
      std::cout << "io " << platform.name << '\n';
    }
    for (const std::string& error : refused) {
      std::cerr << "plugin refused: " << error << '\n';
    }
    return refused.empty() ? 0 : 1;  // a Core missing a behavior must not start
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
