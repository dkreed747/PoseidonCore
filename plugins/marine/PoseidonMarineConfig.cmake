# find_package(PoseidonMarine) gives Poseidon::marine, and Poseidon::forge with it.
include(CMakeFindDependencyMacro)
find_dependency(PoseidonForge)
include(${CMAKE_CURRENT_LIST_DIR}/PoseidonMarineTargets.cmake)
