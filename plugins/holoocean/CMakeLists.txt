cmake_minimum_required(VERSION 3.28)
project(poseidon_holoocean LANGUAGES CXX)

if(NOT TARGET Poseidon::uuv)
  find_package(PoseidonUuv REQUIRED)
endif()

add_library(poseidon_holoocean MODULE src/holoocean.cpp)
target_link_libraries(poseidon_holoocean PRIVATE Poseidon::uuv)

add_library(poseidon_holoocean_surface MODULE src/holoocean.cpp)
target_link_libraries(poseidon_holoocean_surface PRIVATE Poseidon::uuv)
target_compile_definitions(poseidon_holoocean_surface PRIVATE POSEIDON_SURFACE)
set_target_properties(poseidon_holoocean_surface PROPERTIES
  LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/surface)

if(TARGET GTest::gtest_main)
  set_target_properties(poseidon_holoocean PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/adapters)
  set_target_properties(poseidon_holoocean_surface PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/adapters/surface)
  add_executable(holoocean_tests tests/holoocean_test.cpp src/holoocean.cpp)
  target_compile_definitions(holoocean_tests PRIVATE
    SURFACE_DIR="$<TARGET_FILE_DIR:poseidon_holoocean_surface>")
  add_dependencies(holoocean_tests poseidon_holoocean_surface)
  target_link_libraries(holoocean_tests PRIVATE Poseidon::uuv Poseidon::core_engine
    GTest::gtest_main)
  gtest_discover_tests(holoocean_tests)

  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME holoocean_bridge COMMAND Python3::Interpreter -B -m unittest -v bridge_test modem_test
           WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/tests)

  if(EXISTS ${CMAKE_SOURCE_DIR}/deploy)
    add_test(NAME holoocean_core COMMAND Python3::Interpreter -B -m unittest -v core_test
             WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/tests)
    set_tests_properties(holoocean_core PROPERTIES TIMEOUT 180 ENVIRONMENT
      "CORE=$<TARGET_FILE:poseidon-core>;ADAPTER=$<TARGET_FILE:poseidon_holoocean>;BEHAVIORS=$<TARGET_FILE:poseidon_behaviors>;SURFACE_ADAPTER=$<TARGET_FILE:poseidon_holoocean_surface>;SURFACE_BEHAVIORS=$<TARGET_FILE:poseidon_behaviors_surface>")
    add_test(NAME holoocean_scout_and_tag
             COMMAND Python3::Interpreter -B -m unittest -v scout_and_tag_test
             WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/tests)
    set_tests_properties(holoocean_scout_and_tag PROPERTIES TIMEOUT 300 COST 200
      ENVIRONMENT "BUILD=${CMAKE_BINARY_DIR};CORES_PORT=18111"
      ENVIRONMENT_MODIFICATION
      "PATH=path_list_prepend:$<TARGET_FILE_DIR:poseidon-core>;PATH=path_list_prepend:$<TARGET_FILE_DIR:poseidon>")
  endif()
endif()
