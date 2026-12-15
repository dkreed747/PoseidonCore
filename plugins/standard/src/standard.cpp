#include "poseidon/version.hpp"

// Placeholder until the plugin contract lands: proves a plugin links Forge and exports a symbol.
extern "C" POSEIDON_FORGE_EXPORT const char* poseidon_standard_forge_version() {
  return poseidon::version().data();
}
