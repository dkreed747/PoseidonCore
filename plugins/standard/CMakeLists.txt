# Builds in-tree and, unchanged, out of tree against the installed SDK. Copy it to start a plugin.
cmake_minimum_required(VERSION 3.28)
project(poseidon_standard LANGUAGES CXX)

if(NOT TARGET Poseidon::forge)
  find_package(PoseidonForge REQUIRED)
endif()

add_library(poseidon_standard MODULE src/standard.cpp)
target_link_libraries(poseidon_standard PRIVATE Poseidon::forge)
install(TARGETS poseidon_standard LIBRARY DESTINATION lib/poseidon/plugins)

if(TARGET GTest::gtest_main)  # in-tree only
  add_executable(standard_tests tests/standard_test.cpp)
  target_compile_definitions(standard_tests PRIVATE
    STANDARD_PLUGIN="$<TARGET_FILE:poseidon_standard>")
  target_link_libraries(standard_tests PRIVATE Poseidon::forge GTest::gtest_main ${CMAKE_DL_LIBS})
  add_dependencies(standard_tests poseidon_standard)
  gtest_discover_tests(standard_tests)
endif()
