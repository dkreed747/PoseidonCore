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

foreach(name payload battery tag)
  add_library(poseidon_${name} MODULE src/${name}.cpp)
  target_link_libraries(poseidon_${name} PRIVATE Poseidon::marine)
  set_target_properties(poseidon_${name} PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/${name})
  install(TARGETS poseidon_${name} LIBRARY DESTINATION lib/poseidon/plugins)
  install(TARGETS poseidon_${name} LIBRARY DESTINATION lib/poseidon/surface)
endforeach()

# This one is for an underwater vehicle only.
add_library(poseidon_depth_band MODULE src/depth_band.cpp)
target_link_libraries(poseidon_depth_band PRIVATE Poseidon::uuv)
install(TARGETS poseidon_depth_band LIBRARY DESTINATION lib/poseidon/plugins)

if(TARGET poseidon_sim)  # in-tree only: the tests fly the simulator under the real engine
  add_executable(behaviors_tests tests/behaviors_test.cpp)
  target_compile_definitions(behaviors_tests PRIVATE
    PLUGIN_DIR="$<TARGET_FILE_DIR:poseidon_behaviors>" SIM_DIR="$<TARGET_FILE_DIR:poseidon_sim>"
    SURFACE_PLUGIN_DIR="$<TARGET_FILE_DIR:poseidon_behaviors_surface>"
    SURFACE_SIM_DIR="$<TARGET_FILE_DIR:poseidon_sim_surface>"
    BATTERY_DIR="$<TARGET_FILE_DIR:poseidon_battery>")
  target_link_libraries(behaviors_tests PRIVATE Poseidon::uuv Poseidon::core_engine GTest::gtest_main)
  add_dependencies(behaviors_tests poseidon_behaviors poseidon_behaviors_surface poseidon_battery
    poseidon_depth_band poseidon_sim poseidon_sim_surface)
  gtest_discover_tests(behaviors_tests)
  add_executable(behaviors_node_tests tests/move_to_waypoint_test.cpp)
  target_link_libraries(behaviors_node_tests PRIVATE Poseidon::uuv GTest::gtest_main)
  gtest_discover_tests(behaviors_node_tests)
  add_executable(battery_tests tests/battery_test.cpp)
  target_link_libraries(battery_tests PRIVATE Poseidon::marine GTest::gtest_main)
  gtest_discover_tests(battery_tests)
  add_executable(tag_tests tests/tag_test.cpp)
  target_compile_definitions(tag_tests PRIVATE
    PLUGIN_DIR="$<TARGET_FILE_DIR:poseidon_behaviors>" SIM_DIR="$<TARGET_FILE_DIR:poseidon_sim>"
    STANDARD_DIR="$<TARGET_FILE_DIR:poseidon_standard>")
  target_link_libraries(tag_tests PRIVATE Poseidon::uuv Poseidon::core_engine GTest::gtest_main)
  add_dependencies(tag_tests poseidon_behaviors poseidon_tag poseidon_sim poseidon_standard)
  gtest_discover_tests(tag_tests)
  add_executable(depth_band_tests tests/depth_band_test.cpp)
  target_link_libraries(depth_band_tests PRIVATE Poseidon::uuv GTest::gtest_main)
  gtest_discover_tests(depth_band_tests)
  # The plugin's source is compiled into the test, so the test calls its registration directly.
  add_executable(payload_tests tests/payload_test.cpp src/payload.cpp)
  target_link_libraries(payload_tests PRIVATE Poseidon::marine Poseidon::core_engine GTest::gtest_main)
  gtest_discover_tests(payload_tests)
  # The build's plugin directory for a surface vehicle has these too, as the installed one does.
  foreach(name payload battery tag)
    file(CREATE_LINK ${CMAKE_CURRENT_BINARY_DIR}/${name} ${CMAKE_BINARY_DIR}/surface/${name} SYMBOLIC)
  endforeach()
endif()
