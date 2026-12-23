# The team: the links a Core has to other robots, and the frame that crosses them.
add_library(core_team STATIC src/roster.cpp src/frame.cpp src/team.cpp src/wire.cpp)
add_library(Poseidon::core_team ALIAS core_team)
target_include_directories(core_team PUBLIC include)
target_link_libraries(core_team PUBLIC Poseidon::forge)

add_executable(core_team_tests tests/roster_test.cpp tests/frame_test.cpp tests/team_test.cpp
  tests/wire_test.cpp)
target_link_libraries(core_team_tests PRIVATE Poseidon::core_team GTest::gtest_main)
gtest_discover_tests(core_team_tests)
