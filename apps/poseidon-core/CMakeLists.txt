add_executable(poseidon-core src/main.cpp)
target_link_libraries(poseidon-core PRIVATE Poseidon::core_yaml)
install(TARGETS poseidon-core)
add_test(NAME poseidon_core_runs COMMAND poseidon-core)
set_tests_properties(poseidon_core_runs PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=$<TARGET_FILE_DIR:poseidon_standard>")
add_test(NAME poseidon_core_refuses_a_bad_plugin COMMAND poseidon-core)
set_tests_properties(poseidon_core_refuses_a_bad_plugin PROPERTIES WILL_FAIL TRUE
  ENVIRONMENT "POSEIDON_PLUGINS=$<TARGET_FILE_DIR:stale_plugin>")

# The demo mission, flown against the simulator with every in-tree plugin loaded.
set(demo ${PROJECT_SOURCE_DIR}/demo)
add_test(NAME poseidon_core_flies_the_demo
  COMMAND poseidon-core ${demo}/mission.yaml track.csv ${demo}/platform.yaml)
add_test(NAME poseidon_core_refuses_a_bad_mission
  COMMAND poseidon-core ${demo}/platform.yaml track.csv)
# The same mission with a fault injected: it fails, and the fallback tree brings the vehicle home.
add_test(NAME poseidon_core_flies_the_fallback
  COMMAND poseidon-core ${demo}/mission.yaml fault.csv ${demo}/fault.yaml)
set_tests_properties(poseidon_core_flies_the_demo poseidon_core_refuses_a_bad_mission
  poseidon_core_flies_the_fallback PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins")
set_tests_properties(poseidon_core_flies_the_demo PROPERTIES
  PASS_REGULAR_EXPRESSION "mission succeeded" FIXTURES_SETUP demo_track)
set_tests_properties(poseidon_core_flies_the_fallback PROPERTIES FIXTURES_SETUP demo_track
  PASS_REGULAR_EXPRESSION "mission failed after [0-9.]+ s\nfallback succeeded")
set_tests_properties(poseidon_core_refuses_a_bad_mission PROPERTIES
  PASS_REGULAR_EXPRESSION "has no 'root'")

# What the demo flight recorded, held against what the mission asked for.
add_executable(demo_tests tests/demo_test.cpp)
target_compile_definitions(demo_tests PRIVATE
  MISSION="${demo}/mission.yaml" TRACK="${CMAKE_CURRENT_BINARY_DIR}/track.csv"
  FALLBACK="${demo}/fallback.yaml" FAULT_TRACK="${CMAKE_CURRENT_BINARY_DIR}/fault.csv")
target_link_libraries(demo_tests PRIVATE Poseidon::core_yaml GTest::gtest_main)
gtest_discover_tests(demo_tests PROPERTIES FIXTURES_REQUIRED demo_track)
