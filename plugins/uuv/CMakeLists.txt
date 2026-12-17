# The UUV domain: one header of types and keys that Io and behavior plugins share. Not loaded by
# the Core. Builds in-tree and installs beside the Forge SDK, for plugins built out of tree.
add_library(uuv INTERFACE)
add_library(Poseidon::uuv ALIAS uuv)
target_link_libraries(uuv INTERFACE Poseidon::forge)
target_include_directories(uuv INTERFACE
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)

# find_package(PoseidonUuv) gives Poseidon::uuv, the same name as in-tree, and Forge with it.
install(TARGETS uuv EXPORT PoseidonUuv)
install(DIRECTORY include/ TYPE INCLUDE)
install(EXPORT PoseidonUuv NAMESPACE Poseidon:: FILE PoseidonUuvTargets.cmake
  DESTINATION lib/cmake/PoseidonUuv)
install(FILES PoseidonUuvConfig.cmake DESTINATION lib/cmake/PoseidonUuv)

add_executable(uuv_tests tests/uuv_test.cpp)
target_link_libraries(uuv_tests PRIVATE Poseidon::uuv Poseidon::core_engine GTest::gtest_main)
gtest_discover_tests(uuv_tests)
