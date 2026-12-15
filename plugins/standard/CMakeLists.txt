# The standard decorators. Builds in-tree and, unchanged, out of tree against the installed SDK.
cmake_minimum_required(VERSION 3.28)
project(poseidon_standard LANGUAGES CXX)

if(NOT TARGET Poseidon::forge)
  find_package(PoseidonForge REQUIRED)
endif()

add_library(poseidon_standard MODULE src/standard.cpp)
target_link_libraries(poseidon_standard PRIVATE Poseidon::forge)
install(TARGETS poseidon_standard LIBRARY DESTINATION lib/poseidon/plugins)

if(TARGET Poseidon::core_engine)  # in-tree only: the tests run the plugin in the real engine
  add_executable(standard_tests tests/standard_test.cpp)
  target_compile_definitions(standard_tests PRIVATE
    PLUGIN_DIR="$<TARGET_FILE_DIR:poseidon_standard>")
  target_link_libraries(standard_tests PRIVATE Poseidon::core_engine GTest::gtest_main)
  add_dependencies(standard_tests poseidon_standard)
  gtest_discover_tests(standard_tests)
endif()
