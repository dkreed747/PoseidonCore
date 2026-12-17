# The vehicle behaviors. Builds in-tree and, unchanged, out of tree against the installed SDK.
cmake_minimum_required(VERSION 3.28)
project(poseidon_behaviors LANGUAGES CXX)

if(NOT TARGET Poseidon::uuv)
  find_package(PoseidonForge REQUIRED)
  find_package(PoseidonUuv REQUIRED)
endif()

add_library(poseidon_behaviors MODULE src/behaviors.cpp)
target_link_libraries(poseidon_behaviors PRIVATE Poseidon::uuv)
install(TARGETS poseidon_behaviors LIBRARY DESTINATION lib/poseidon/plugins)

if(TARGET poseidon_sim)  # in-tree only: the tests fly the simulator under the real engine
  add_executable(behaviors_tests tests/behaviors_test.cpp)
  target_compile_definitions(behaviors_tests PRIVATE
    PLUGIN_DIR="$<TARGET_FILE_DIR:poseidon_behaviors>" SIM_DIR="$<TARGET_FILE_DIR:poseidon_sim>")
  target_link_libraries(behaviors_tests PRIVATE Poseidon::uuv Poseidon::core_engine GTest::gtest_main)
  add_dependencies(behaviors_tests poseidon_behaviors poseidon_sim)
  gtest_discover_tests(behaviors_tests)
endif()
