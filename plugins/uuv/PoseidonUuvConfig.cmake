# find_package(PoseidonUuv) gives Poseidon::uuv, and Poseidon::marine and Poseidon::forge with it.
include(CMakeFindDependencyMacro)
find_dependency(PoseidonMarine)
include(${CMAKE_CURRENT_LIST_DIR}/PoseidonUuvTargets.cmake)
