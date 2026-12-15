#pragma once

#include <string_view>

#include "poseidon/export.hpp"

namespace poseidon {

// The repository version from the VERSION file, e.g. "0.1.0".
POSEIDON_FORGE_EXPORT std::string_view version();

}  // namespace poseidon
