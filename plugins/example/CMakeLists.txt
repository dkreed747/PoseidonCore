# The plugins of the docs site's guide: the smallest one, a winch, a modem and a check of the team.
# Builds in-tree and, unchanged, out of tree against the installed SDK. Copy this directory to
# start a plugin.
# docs: build
cmake_minimum_required(VERSION 3.28)
project(poseidon_example LANGUAGES CXX)

if(NOT TARGET Poseidon::forge)
  find_package(PoseidonForge REQUIRED)
endif()

add_library(poseidon_example MODULE src/example.cpp)
target_link_libraries(poseidon_example PRIVATE Poseidon::forge)
# docs: end build

# docs: test
find_package(GTest REQUIRED)
enable_testing()
add_executable(${PROJECT_NAME}_node_tests tests/node_test.cpp)
target_link_libraries(${PROJECT_NAME}_node_tests PRIVATE Poseidon::forge GTest::gtest_main)
gtest_discover_tests(${PROJECT_NAME}_node_tests)
# docs: end test

# docs: winch
add_library(poseidon_winch MODULE src/winch.cpp)
target_link_libraries(poseidon_winch PRIVATE Poseidon::forge)
add_executable(${PROJECT_NAME}_winch_tests tests/winch_test.cpp)
target_link_libraries(${PROJECT_NAME}_winch_tests PRIVATE Poseidon::forge GTest::gtest_main)
gtest_discover_tests(${PROJECT_NAME}_winch_tests)
# docs: end winch

# docs: modem
add_library(poseidon_modem MODULE src/modem.cpp)
target_link_libraries(poseidon_modem PRIVATE Poseidon::forge)
add_executable(${PROJECT_NAME}_modem_tests tests/modem_test.cpp)
target_link_libraries(${PROJECT_NAME}_modem_tests PRIVATE Poseidon::forge GTest::gtest_main)
gtest_discover_tests(${PROJECT_NAME}_modem_tests)
# docs: end modem

# docs: crew
add_library(poseidon_crew MODULE src/crew.cpp)
target_link_libraries(poseidon_crew PRIVATE Poseidon::forge)
add_executable(${PROJECT_NAME}_crew_tests tests/crew_test.cpp)
target_link_libraries(${PROJECT_NAME}_crew_tests PRIVATE Poseidon::forge GTest::gtest_main)
gtest_discover_tests(${PROJECT_NAME}_crew_tests)
# docs: end crew

if(TARGET Poseidon::core_engine)  # in-tree only: the test runs the plugin in the real engine
  add_executable(${PROJECT_NAME}_tests tests/example_test.cpp)
  target_compile_definitions(${PROJECT_NAME}_tests PRIVATE
    PLUGIN_DIR="$<TARGET_FILE_DIR:poseidon_example>")
  target_link_libraries(${PROJECT_NAME}_tests PRIVATE Poseidon::core_engine GTest::gtest_main)
  add_dependencies(${PROJECT_NAME}_tests poseidon_example)
  gtest_discover_tests(${PROJECT_NAME}_tests)
endif()
