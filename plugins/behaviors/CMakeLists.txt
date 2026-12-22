# The vehicle behaviors. Builds in-tree and, unchanged, out of tree against the installed SDK.
cmake_minimum_required(VERSION 3.28)
project(poseidon_behaviors LANGUAGES CXX)

if(NOT TARGET Poseidon::uuv)
  find_package(PoseidonUuv REQUIRED)
endif()

set(sources src/behaviors.cpp)
add_library(poseidon_behaviors MODULE ${sources})
target_link_libraries(poseidon_behaviors PRIVATE Poseidon::uuv)
install(TARGETS poseidon_behaviors LIBRARY DESTINATION lib/poseidon/plugins)

# The same behaviors for a surface vehicle, under the same names. So they are in a plugin directory
# of their own: a Core loads one or the other.
add_library(poseidon_behaviors_surface MODULE ${sources})
target_link_libraries(poseidon_behaviors_surface PRIVATE Poseidon::marine)
target_compile_definitions(poseidon_behaviors_surface PRIVATE POSEIDON_SURFACE)
set_target_properties(poseidon_behaviors_surface PROPERTIES
  LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/surface/behaviors)
install(TARGETS poseidon_behaviors_surface LIBRARY DESTINATION lib/poseidon/surface)

# The payload's behavior knows no depth, so one build is for both.
add_library(poseidon_payload MODULE src/payload.cpp)
target_link_libraries(poseidon_payload PRIVATE Poseidon::marine)
set_target_properties(poseidon_payload PROPERTIES
  LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/payload)
install(TARGETS poseidon_payload LIBRARY DESTINATION lib/poseidon/plugins)
install(TARGETS poseidon_payload LIBRARY DESTINATION lib/poseidon/surface)

if(TARGET poseidon_sim)  # in-tree only: the tests fly the simulator under the real engine
  add_executable(behaviors_tests tests/behaviors_test.cpp)
  target_compile_definitions(behaviors_tests PRIVATE
    PLUGIN_DIR="$<TARGET_FILE_DIR:poseidon_behaviors>" SIM_DIR="$<TARGET_FILE_DIR:poseidon_sim>"
    SURFACE_PLUGIN_DIR="$<TARGET_FILE_DIR:poseidon_behaviors_surface>"
    SURFACE_SIM_DIR="$<TARGET_FILE_DIR:poseidon_sim_surface>")
  target_link_libraries(behaviors_tests PRIVATE Poseidon::uuv Poseidon::core_engine GTest::gtest_main)
  add_dependencies(behaviors_tests poseidon_behaviors poseidon_behaviors_surface poseidon_sim
    poseidon_sim_surface)
  gtest_discover_tests(behaviors_tests)
  add_executable(behaviors_node_tests tests/move_to_waypoint_test.cpp)
  target_link_libraries(behaviors_node_tests PRIVATE Poseidon::uuv GTest::gtest_main)
  gtest_discover_tests(behaviors_node_tests)
  # The plugin's source is compiled into the test, so the test calls its registration directly.
  add_executable(payload_tests tests/payload_test.cpp src/payload.cpp)
  target_link_libraries(payload_tests PRIVATE Poseidon::marine Poseidon::core_engine GTest::gtest_main)
  gtest_discover_tests(payload_tests)
  # The build's plugin directory for a surface vehicle has it too, as the installed one does.
  file(CREATE_LINK ${CMAKE_CURRENT_BINARY_DIR}/payload ${CMAKE_BINARY_DIR}/surface/payload SYMBOLIC)
endif()
