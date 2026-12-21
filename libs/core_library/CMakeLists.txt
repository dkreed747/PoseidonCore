# The mission library: what a revision is, and how a tree is saved.
add_library(core_library STATIC src/library.cpp)
add_library(Poseidon::core_library ALIAS core_library)
target_include_directories(core_library PUBLIC include)
target_link_libraries(core_library PUBLIC Poseidon::core_engine PRIVATE Poseidon::core_yaml)

add_executable(core_library_tests tests/library_test.cpp)
target_link_libraries(core_library_tests PRIVATE Poseidon::core_library Poseidon::core_yaml
  GTest::gtest_main)
gtest_discover_tests(core_library_tests)
