#include "poseidon/core/engine/loader.hpp"

#include <dlfcn.h>

#include <algorithm>
#include <cstddef>
#include <exception>
#include <format>
#include <map>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <system_error>
#include <utility>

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
  const std::size_t before = registry.nodes().size();
  add(registry);
  for (const NodeManifest& node : registry.nodes() | std::views::drop(before)) {
    if (node.kind == Kind::Composite) {
      throw std::runtime_error(
          std::format("node '{}' is a composite. Only the Core has those: Sequence, Fallback and "
                      "Parallel. Build it from them as a subtree, or add a Decorator over one",
                      node.name));
    }
  }
}

// Who registered each name first. A name is spelled as Forge's refusal of a second one opens:
// "node 'Inverter'". Forge does not know which library calls it, and the loader does.
using Owners = std::map<std::string, std::string>;

// Gives `who` every name in the registry that has no owner yet.
void claim(Owners& owners, const Registry& registry, const std::string& who) {
  for (const NodeManifest& node : registry.nodes()) {
    owners.emplace(std::format("node '{}'", node.name), who);
  }
  for (const IoManifest& device : registry.ios()) {
    owners.emplace(std::format("io '{}'", device.name), who);
  }
  for (const auto& [name, type] : registry.types()) {
    owners.emplace(std::format("type '{}'", name), who);
  }
}

// The refusal, and for a name already registered, who has it.
std::string with_owner(const std::string& refusal, const Owners& owners) {
  const auto owner = owners.find(refusal.substr(0, refusal.find(" is already registered")));
  return owner == owners.end()
             ? refusal
             : std::format("{}. It was registered first by {}", refusal, owner->second);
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
  Owners owners;
  claim(owners, registry, "the Core");
  for (const std::filesystem::path& library : libraries) {
    std::optional<std::string> refusal;
    try {
      load(library, registry);
    } catch (const std::exception& error) {
      refusal = error.what();
    } catch (...) {  // a plugin may throw anything
      refusal = "unknown exception";
    }
    claim(owners, registry, library.string());  // also what it added before it threw
    if (refusal) {
      errors.push_back(std::format("{}: {}", library.string(), with_owner(*refusal, owners)));
    }
  }
  return errors;
}

}  // namespace poseidon
