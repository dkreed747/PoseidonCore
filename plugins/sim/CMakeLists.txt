# The simulated vehicle. Builds in-tree and, unchanged, out of tree against the installed SDK.
cmake_minimum_required(VERSION 3.28)
project(poseidon_sim LANGUAGES CXX)

if(NOT TARGET Poseidon::uuv)
  find_package(PoseidonForge REQUIRED)
  find_package(PoseidonUuv REQUIRED)
endif()

add_library(poseidon_sim MODULE src/sim.cpp)
target_link_libraries(poseidon_sim PRIVATE Poseidon::uuv)
install(TARGETS poseidon_sim LIBRARY DESTINATION lib/poseidon/plugins)

if(TARGET GTest::gtest_main)  # in-tree only
  # The plugin's source is compiled into the test, so the test calls its registration directly.
  add_executable(sim_tests tests/sim_test.cpp src/sim.cpp)
  # The engine is linked only to fly the simulator under it.
  target_link_libraries(sim_tests PRIVATE Poseidon::uuv Poseidon::core_engine GTest::gtest_main)
  gtest_discover_tests(sim_tests)
endif()
