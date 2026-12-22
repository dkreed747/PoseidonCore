#pragma once

#include "marine/platform.hpp"
#include "poseidon/registry.hpp"

namespace sim {

// Adds the link `sim`, a simulated radio or sound modem: see "Links to other robots" in
// docs/platform.md.
void add_link(poseidon::Registry& registry);

// Where this vehicle is now, for the links with a `range`. Until it is said, they hear everybody.
void vehicle_is_at(const marine::GeoPosition2D& place);

}  // namespace sim
