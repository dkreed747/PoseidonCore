#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/engine/loader.hpp"
#include "poseidon/core/engine/tree.hpp"
#include "poseidon/core/yaml.hpp"
#include "poseidon/version.hpp"

namespace {
using namespace poseidon;

constexpr double kTickSeconds = 0.1;

std::string slurp(const std::string& path) {
  std::ifstream file{path};
  if (!file) {
    throw std::runtime_error("cannot read " + path);
  }
  return {std::istreambuf_iterator<char>{file}, {}};
}

// The value of a parse or a compile, or all of its errors as one exception.
template <class T>
T checked(std::expected<T, std::vector<std::string>> result, const std::string& what) {
  if (!result) {
    std::string all = what + " is not valid:";
    for (const std::string& error : result.error()) {
      all += "\n  " + error;
    }
    throw std::runtime_error(all);
  }
  return *std::move(result);
}

// The tree library: the trees in the directory's .yaml files, by name. The one place that knows
// saved trees are files. A file that is not a tree is reported and left out, and so is a second
// tree of one name.
Library load_library(const std::filesystem::path& trees) {
  Library library;
  if (!std::filesystem::is_directory(trees)) {
    return library;
  }
  for (const auto& file : std::set<std::filesystem::path>{
           std::filesystem::directory_iterator{trees}, std::filesystem::directory_iterator{}}) {
    if (file.extension() != ".yaml") {
      continue;
    }
    auto tree = from_yaml(slurp(file.string()));
    if (!tree) {
      std::cerr << "tree refused: " << file.string() << ": " << tree.error().front() << '\n';
    } else if (!library.emplace(tree->name, *tree).second) {
      std::cerr << "tree refused: " << file.string() << ": a second '" << tree->name << "'\n";
    }
  }
  return library;
}

// Flies one mission to its end and records the track: a row per tick with the time, the
// position, and the id and type of the behavior (the leaf node) that was running. Time is the tick
// count, not the wall clock, so a simulated mission runs as fast as the machine allows. Beside
// the track goes the mission as flown, its subtrees expanded: the tree the track's ids count in.
bool fly(const Registry& registry, const Library& library, const std::span<char*> paths) {
  const TreeDef mission =
      checked(expand(checked(from_yaml(slurp(paths[0])), paths[0]), library, registry), paths[0]);
  Tree tree = checked(compile(mission, registry), paths[0]);
  std::ofstream{std::filesystem::path{paths[1]}.replace_extension("yaml")} << to_yaml(mission);
  std::vector<std::string> leaves;  // by node id. Empty for a node with children
  leaves.reserve(tree.nodes.size());
  for (const Tree::Node& node : tree.nodes) {
    leaves.push_back(node.children.empty() ? node.manifest->name : "");
  }
  std::ofstream track{paths[1]};
  track << "time,north,east,depth,node,behavior\n";
  Vec position;
  std::size_t behavior = 0;  // the id of the leaf that started running last
  Engine engine{
      registry,
      [&](double now, const std::vector<Event>& events) {
        for (const Event& event : events) {
          if (const auto* written = std::get_if<KeyWritten>(&event)) {
            if (written->key == "nav.position") {
              position = std::get<Vec>(written->value);
            }
          } else if (const auto* changed = std::get_if<StatusChanged>(&event)) {
            if (changed->status == Status::Running && !leaves[changed->node].empty()) {
              behavior = changed->node;
            }
          } else {
            std::cerr << "fault at " << now << " s: " << std::get<Fault>(event).what << '\n';
          }
        }
        if (position.size() == 3) {
          track << now << ',' << position[0] << ',' << position[1] << ',' << position[2] << ','
                << behavior << ',' << leaves[behavior] << '\n';
        }
      },
      paths.size() > 2 ? checked(io_settings_from_yaml(slurp(paths[2])), paths[2]) : IoSettings{}};
  engine.start(std::move(tree));
  std::optional<Status> status = Status::Running;
  int ticks = 0;
  while (status == Status::Running) {
    status = engine.tick(++ticks * kTickSeconds);
  }
  if (!track.flush()) {
    throw std::runtime_error(std::string{"cannot write "} + paths[1]);
  }
  const bool succeeded = status == Status::Success;
  std::cout << "mission " << (succeeded ? "succeeded" : "failed") << " after "
            << ticks * kTickSeconds << " s, track in " << paths[1] << '\n';
  return succeeded;
}

}  // namespace

// poseidon-core                                       loads every plugin and prints the catalog
// poseidon-core <mission.yaml> <track.csv> [<platform.yaml>]   then flies the mission
// The plugin directory is $POSEIDON_PLUGINS, or lib/poseidon/plugins beside the installed bin/.
// The tree library is $POSEIDON_TREES, or /var/lib/poseidon/trees.
int main(int argc, char** argv) {
  try {
    std::cout << "poseidon-core " << version() << '\n';
    const std::span<char*> paths = std::span{argv, static_cast<std::size_t>(argc)}.subspan(1);
    if (paths.size() == 1 || paths.size() > 3) {
      throw std::runtime_error(
          "usage: poseidon-core [<mission.yaml> <track.csv> [<platform.yaml>]]");
    }
    const char* chosen = std::getenv("POSEIDON_PLUGINS");
    const std::filesystem::path plugins =
        chosen != nullptr ? chosen
                          : std::filesystem::canonical("/proc/self/exe").parent_path() /
                                "../lib/poseidon/plugins";
    Registry registry;
    add_composites(registry);
    const std::vector<std::string> refused = load_plugins(plugins, registry);
    for (const std::string& error : refused) {
      std::cerr << "plugin refused: " << error << '\n';
    }
    if (!refused.empty()) {
      return 1;  // a Core missing a behavior must not start
    }
    const char* trees = std::getenv("POSEIDON_TREES");
    const Library library = load_library(trees != nullptr ? trees : "/var/lib/poseidon/trees");
    if (!paths.empty()) {
      return fly(registry, library, paths) ? 0 : 1;
    }
    for (const NodeManifest& node : registry.nodes()) {
      std::cout << "node " << node.name << '\n';
    }
    for (const auto& [name, tree] : library) {
      std::cout << (tree.interface ? "subtree " : "mission ") << name << '\n';
    }
    for (const IoManifest& platform : registry.ios()) {
      std::cout << "io " << platform.name << '\n';
    }
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
