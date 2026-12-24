# The marine domain: one header of types and keys that the Io and behavior plugins of every vehicle
# at sea share. Not loaded by the Core. Builds in-tree and installs beside the Forge SDK, for
# plugins built out of tree.
add_library(marine INTERFACE)
add_library(Poseidon::marine ALIAS marine)
target_link_libraries(marine INTERFACE Poseidon::forge)
target_include_directories(marine INTERFACE
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)

# find_package(PoseidonMarine) gives Poseidon::marine, the same name as in-tree, and Forge with it.
install(TARGETS marine EXPORT PoseidonMarine)
install(DIRECTORY include/ TYPE INCLUDE)
install(EXPORT PoseidonMarine NAMESPACE Poseidon:: FILE PoseidonMarineTargets.cmake
  DESTINATION lib/cmake/PoseidonMarine)
install(FILES PoseidonMarineConfig.cmake DESTINATION lib/cmake/PoseidonMarine)

add_executable(marine_tests tests/marine_test.cpp)
target_link_libraries(marine_tests PRIVATE Poseidon::marine Poseidon::core_engine Poseidon::core_team
  GTest::gtest_main)
gtest_discover_tests(marine_tests)
