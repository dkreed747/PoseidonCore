# find_package(PoseidonUuv) gives Poseidon::uuv, and Poseidon::forge with it.
include(CMakeFindDependencyMacro)
find_dependency(PoseidonForge)
include(${CMAKE_CURRENT_LIST_DIR}/PoseidonUuvTargets.cmake)
