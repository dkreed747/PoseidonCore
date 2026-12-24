# What outlives the Core: the mission library, with the files that keep it, and the restart record.
find_package(OpenSSL REQUIRED COMPONENTS Crypto)

add_library(core_library STATIC src/disk.cpp src/library.cpp
  src/saved_files.cpp src/saved_progress.cpp src/saved_state.cpp)
add_library(Poseidon::core_library ALIAS core_library)
target_include_directories(core_library PUBLIC include)
target_link_libraries(core_library PUBLIC Poseidon::core_engine PRIVATE Poseidon::core_yaml
  OpenSSL::Crypto)

add_executable(core_library_tests tests/library_test.cpp tests/restart_record_test.cpp
  tests/saved_files_test.cpp tests/saved_progress_test.cpp tests/saved_state_test.cpp)
target_link_libraries(core_library_tests PRIVATE Poseidon::core_library Poseidon::core_yaml
  GTest::gtest_main)
gtest_discover_tests(core_library_tests)
