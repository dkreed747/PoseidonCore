# The HoloOcean adapter. Builds in-tree and out of tree. Not in the image: it is mounted instead.
cmake_minimum_required(VERSION 3.28)
project(poseidon_holoocean LANGUAGES CXX)

if(NOT TARGET Poseidon::uuv)
  find_package(PoseidonForge REQUIRED)
  find_package(PoseidonUuv REQUIRED)
endif()

add_library(poseidon_holoocean MODULE src/holoocean.cpp)
target_link_libraries(poseidon_holoocean PRIVATE Poseidon::uuv)

if(TARGET GTest::gtest_main)  # in-tree only
  # Not in the plugin directory: the in-tree tests run every Io there, with no platform file.
  set_target_properties(poseidon_holoocean PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/adapters)
  add_executable(holoocean_tests tests/holoocean_test.cpp src/holoocean.cpp)
  target_link_libraries(holoocean_tests PRIVATE Poseidon::uuv GTest::gtest_main)
  gtest_discover_tests(holoocean_tests)

  # The bridge's autopilot and its UDP side, flown on a stand-in for the simulator.
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME holoocean_bridge COMMAND Python3::Interpreter -B -m unittest -v bridge_test
           WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/tests)

  # Both halves and the Core.
  add_test(NAME holoocean_core COMMAND Python3::Interpreter -B -m unittest -v core_test
           WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/tests)
  set_tests_properties(holoocean_core PROPERTIES TIMEOUT 90 ENVIRONMENT
    "CORE=$<TARGET_FILE:poseidon-core>;ADAPTER=$<TARGET_FILE:poseidon_holoocean>;BEHAVIORS=$<TARGET_FILE:poseidon_behaviors>")
endif()
