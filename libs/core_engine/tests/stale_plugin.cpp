#include <cstdlib>

#include "poseidon/registry.hpp"

#ifdef THROWING
// A plugin whose registration throws something that is not a std::exception.
POSEIDON_PLUGIN_EXPORT int poseidon_forge_abi() { return poseidon::kForgeAbi; }
POSEIDON_PLUGIN_EXPORT void poseidon_register(poseidon::Registry& /*registry*/) { throw 42; }
#else
// A plugin built for a Forge ABI this Core does not speak. The loader must refuse it unrun.
POSEIDON_PLUGIN_EXPORT int poseidon_forge_abi() { return poseidon::kForgeAbi + 1; }
POSEIDON_PLUGIN_EXPORT void poseidon_register(poseidon::Registry& /*registry*/) { std::abort(); }
#endif
