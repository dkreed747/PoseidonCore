# The smallest plugin. Builds in-tree and, unchanged, out of tree against the installed SDK.
# Copy this directory to start a plugin.
# docs: build
cmake_minimum_required(VERSION 3.28)
project(poseidon_example LANGUAGES CXX)

if(NOT TARGET Poseidon::forge)
  find_package(PoseidonForge REQUIRED)
endif()

add_library(poseidon_example MODULE src/example.cpp)
target_link_libraries(poseidon_example PRIVATE Poseidon::forge)
# docs: end build

# docs: test
find_package(GTest REQUIRED)
enable_testing()
add_executable(example_node_tests tests/node_test.cpp)
target_link_libraries(example_node_tests PRIVATE Poseidon::forge GTest::gtest_main)
gtest_discover_tests(example_node_tests)
# docs: end test

if(TARGET Poseidon::core_engine)  # in-tree only: the test runs the plugin in the real engine
  add_executable(example_tests tests/example_test.cpp)
  target_compile_definitions(example_tests PRIVATE
    PLUGIN_DIR="$<TARGET_FILE_DIR:poseidon_example>")
  target_link_libraries(example_tests PRIVATE Poseidon::core_engine GTest::gtest_main)
  add_dependencies(example_tests poseidon_example)
  gtest_discover_tests(example_tests)
endif()
