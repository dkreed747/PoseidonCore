#include <cstdlib>

#include "poseidon/registry.hpp"

// A plugin built for a Forge ABI this Core does not speak. The loader must refuse it unrun.
POSEIDON_PLUGIN_EXPORT int poseidon_forge_abi() { return poseidon::kForgeAbi + 1; }
POSEIDON_PLUGIN_EXPORT void poseidon_register(poseidon::Registry& /*registry*/) { std::abort(); }
