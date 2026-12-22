# The team: the frame that crosses a link to another robot.
add_library(core_team STATIC src/frame.cpp)
add_library(Poseidon::core_team ALIAS core_team)
target_include_directories(core_team PUBLIC include)

add_executable(core_team_tests tests/frame_test.cpp)
target_link_libraries(core_team_tests PRIVATE Poseidon::core_team GTest::gtest_main)
gtest_discover_tests(core_team_tests)
