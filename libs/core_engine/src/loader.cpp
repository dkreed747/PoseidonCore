#include "poseidon/core/engine/loader.hpp"

#include <dlfcn.h>

#include <algorithm>
#include <exception>
#include <format>
#include <stdexcept>
#include <system_error>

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
  if (abi() != kForgeAbi) {  // checked before any other plugin code runs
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
  for (std::filesystem::recursive_directory_iterator entry{directory, failed};
       !failed && entry != std::filesystem::recursive_directory_iterator{};
       entry.increment(failed)) {
    if (entry->path().extension() == ".so") {
      libraries.push_back(entry->path());
    }
  }
  if (failed) {
    errors.push_back(std::format("{}: {}", directory.string(), failed.message()));
  }
  std::ranges::sort(libraries);
  for (const std::filesystem::path& library : libraries) {
    try {
      load(library, registry);
    } catch (const std::exception& error) {
      errors.push_back(std::format("{}: {}", library.string(), error.what()));
    }
  }
  return errors;
}

}  // namespace poseidon
