#include "poseidon/core/engine/loader.hpp"

#include <dlfcn.h>

#include <algorithm>
#include <exception>
#include <format>
#include <set>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>

namespace poseidon {
namespace {

template <class Function>
Function* symbol(void* library, const char* name) {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): dlsym returns void*.
  return reinterpret_cast<Function*>(dlsym(library, name));
}

// Throws the reason the library is refused.
void load(const std::filesystem::path& path, Registry& registry) {
  void* library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (library == nullptr) {
    throw std::runtime_error(dlerror());
  }
  auto* abi = symbol<int()>(library, "poseidon_forge_abi");
  auto* add = symbol<void(Registry&)>(library, "poseidon_register");
  if (abi == nullptr || add == nullptr) {
    throw std::runtime_error("not a Poseidon plugin");
  }
  if (abi() != kForgeAbi) {  // checked before the plugin registers anything
    throw std::runtime_error(
        std::format("built for Forge ABI {}, this Core is {}", abi(), kForgeAbi));
  }
  add(registry);
}

}  // namespace

std::vector<std::string> load_plugins(const std::filesystem::path& directory, Registry& registry) {
  std::vector<std::string> errors;
  std::vector<std::filesystem::path> libraries;
  std::error_code failed;
  for (std::filesystem::recursive_directory_iterator entry{
           directory, std::filesystem::directory_options::follow_directory_symlink, failed};
       !failed && entry != std::filesystem::recursive_directory_iterator{};
       entry.increment(failed)) {
    if (entry->path().extension() == ".so") {
      libraries.push_back(entry->path());
    }
  }
  if (failed) {
    errors.push_back(std::format("{}: {}", directory.string(), failed.message()));
  }
  // The directory's own libraries first, so a mounted plugin that reuses a shipped node name
  // is the one refused.
  std::ranges::sort(libraries, {}, [&directory](const std::filesystem::path& library) {
    return std::pair{library.parent_path() != directory, library};
  });
  for (const std::filesystem::path& library : libraries) {
    try {
      load(library, registry);
    } catch (const std::exception& error) {
      errors.push_back(std::format("{}: {}", library.string(), error.what()));
    } catch (...) {  // a plugin may throw anything
      errors.push_back(std::format("{}: unknown exception", library.string()));
    }
  }
  return errors;
}

std::vector<std::string> unprovided(const Registry& registry) {
  std::set<std::string_view> declared;
  for (const IoManifest& platform : registry.ios()) {
    for (const std::vector<Key>* keys : {&platform.telemetry, &platform.commands}) {
      for (const Key& key : *keys) {
        declared.insert(key.name);
      }
    }
  }
  std::vector<std::string> lines;
  for (const NodeManifest& node : registry.nodes()) {
    for (const Port& port : node.ports) {
      const auto* needed = std::get_if<Ref>(&port.fallback);
      if (needed != nullptr && !declared.contains(needed->key)) {
        lines.push_back(std::format("node {}: port '{}' defaults to key '{}', which no Io declares",
                                    node.name, port.name, needed->key));
      }
    }
  }
  return lines;
}

}  // namespace poseidon
