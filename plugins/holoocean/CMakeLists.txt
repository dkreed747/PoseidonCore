# The HoloOcean adapter. Builds in-tree and, unchanged, out of tree against the installed SDK.
# Not in the image: it declares the same keys as the simulator, so it is mounted where it is used.
cmake_minimum_required(VERSION 3.28)
project(poseidon_holoocean LANGUAGES CXX)

if(NOT TARGET Poseidon::forge)
  find_package(PoseidonForge REQUIRED)
endif()

add_library(poseidon_holoocean MODULE src/holoocean.cpp)
target_link_libraries(poseidon_holoocean PRIVATE Poseidon::forge)

if(TARGET GTest::gtest_main)  # in-tree only
  # Beside the plugin directory, not in it: the in-tree tests fly the simulator with no platform
  # file, which runs every Io it finds.
  set_target_properties(poseidon_holoocean PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/adapters)
  # The plugin's source is compiled into the test, so the test calls its registration directly.
  add_executable(holoocean_tests tests/holoocean_test.cpp src/holoocean.cpp)
  target_link_libraries(holoocean_tests PRIVATE Poseidon::forge GTest::gtest_main)
  gtest_discover_tests(holoocean_tests)

  # The bridge's autopilot and its UDP side, flown on a stand-in for the simulator.
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME holoocean_bridge COMMAND Python3::Interpreter -B -m unittest -v bridge_test
           WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/tests)
endif()
