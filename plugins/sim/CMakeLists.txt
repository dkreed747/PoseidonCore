# The simulated vehicle. Builds in-tree and, unchanged, out of tree against the installed SDK.
cmake_minimum_required(VERSION 3.28)
project(poseidon_sim LANGUAGES CXX)

if(NOT TARGET Poseidon::uuv)
  find_package(PoseidonUuv REQUIRED)
endif()

set(sources src/link.cpp src/sim.cpp src/target.cpp)
add_library(poseidon_sim MODULE ${sources})
target_include_directories(poseidon_sim PRIVATE include)
target_link_libraries(poseidon_sim PRIVATE Poseidon::uuv)
install(TARGETS poseidon_sim LIBRARY DESTINATION lib/poseidon/plugins)

# The same simulator as a surface vehicle: no depth. It is the Io `sim` too, for the Core that
# loads the surface behaviors.
add_library(poseidon_sim_surface MODULE ${sources})
target_include_directories(poseidon_sim_surface PRIVATE include)
target_link_libraries(poseidon_sim_surface PRIVATE Poseidon::uuv)
target_compile_definitions(poseidon_sim_surface PRIVATE POSEIDON_SURFACE)
set_target_properties(poseidon_sim_surface PROPERTIES
  LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/surface/sim)
install(TARGETS poseidon_sim_surface LIBRARY DESTINATION lib/poseidon/surface)

if(TARGET GTest::gtest_main)  # in-tree only
  # The plugin's source is compiled into the test, so the test calls its registration directly.
  add_executable(sim_tests tests/link_test.cpp tests/sim_test.cpp tests/target_test.cpp ${sources})
  target_include_directories(sim_tests PRIVATE include)
  target_compile_definitions(sim_tests PRIVATE
    SURFACE_DIR="$<TARGET_FILE_DIR:poseidon_sim_surface>")
  add_dependencies(sim_tests poseidon_sim_surface)
  # The engine is linked to fly the simulator under it, and the YAML for a platform file.
  target_link_libraries(sim_tests PRIVATE Poseidon::uuv Poseidon::core_yaml GTest::gtest_main)
  gtest_discover_tests(sim_tests)
endif()
