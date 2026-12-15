# The engine: blackboard, compiler, tick cycle, the built-in composites and the event stream.
add_library(core_engine STATIC src/blackboard.cpp src/compiler.cpp src/composites.cpp src/engine.cpp)
add_library(Poseidon::core_engine ALIAS core_engine)
target_include_directories(core_engine PUBLIC include)
target_link_libraries(core_engine PUBLIC Poseidon::forge)

add_executable(core_engine_tests tests/engine_test.cpp)
target_link_libraries(core_engine_tests PRIVATE Poseidon::core_engine GTest::gtest_main)
gtest_discover_tests(core_engine_tests)
