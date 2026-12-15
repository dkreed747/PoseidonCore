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
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins;POSEIDON_TREES=${demo}/trees")
set_tests_properties(poseidon_core_flies_the_demo PROPERTIES
  PASS_REGULAR_EXPRESSION "mission succeeded" FIXTURES_SETUP demo_track)
set_tests_properties(poseidon_core_flies_the_fallback PROPERTIES FIXTURES_SETUP demo_track
  PASS_REGULAR_EXPRESSION "mission failed after [0-9.]+ s\nfallback succeeded")
set_tests_properties(poseidon_core_refuses_a_bad_mission PROPERTIES
  PASS_REGULAR_EXPRESSION "has no 'root'")

# The catalog lists the tree library, and leaves out what is not a tree: a folder, a file that is
# no tree, a tree with a node type's name. None of them stops the Core.
set(library ${CMAKE_CURRENT_BINARY_DIR}/library)
file(COPY ${demo}/mission.yaml ${demo}/platform.yaml DESTINATION ${library})
file(MAKE_DIRECTORY ${library}/folder.yaml)
file(WRITE ${library}/sequence.yaml "poseidon: 1\ntree: Sequence\nroot: { type: Sequence }\n")
add_test(NAME poseidon_core_lists_the_library COMMAND poseidon-core)
set_tests_properties(poseidon_core_lists_the_library PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=$<TARGET_FILE_DIR:poseidon_standard>;POSEIDON_TREES=${library}"
  PASS_REGULAR_EXPRESSION
  "refused: [^\n]*folder.yaml.*refused: [^\n]*platform.yaml.*refused: [^\n]*node type.*mission demo")
add_test(NAME poseidon_core_refuses_a_missing_library COMMAND poseidon-core)
set_tests_properties(poseidon_core_refuses_a_missing_library PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=$<TARGET_FILE_DIR:poseidon_standard>;POSEIDON_TREES=${library}/none"
  PASS_REGULAR_EXPRESSION "POSEIDON_TREES is not a directory")
# The flown mission goes to <track>.yaml. Neither it nor the track may be a file the flight reads.
add_test(NAME poseidon_core_keeps_the_mission_file COMMAND poseidon-core ${library}/mission.yaml
  ${library}/mission.yaml)
add_test(NAME poseidon_core_keeps_the_platform_file COMMAND poseidon-core ${library}/mission.yaml
  ${library}/sim ${library}/sim.yaml)
set_tests_properties(poseidon_core_keeps_the_mission_file poseidon_core_keeps_the_platform_file
  PROPERTIES ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins"
  PASS_REGULAR_EXPRESSION "would overwrite")

# What the demo flight recorded, held against the mission as flown, its subtrees expanded.
add_executable(demo_tests tests/demo_test.cpp)
target_compile_definitions(demo_tests PRIVATE
  MISSION="${CMAKE_CURRENT_BINARY_DIR}/track.csv.yaml" TRACK="${CMAKE_CURRENT_BINARY_DIR}/track.csv"
  FALLBACK="${demo}/fallback.yaml" FAULT_TRACK="${CMAKE_CURRENT_BINARY_DIR}/fault.csv")
target_link_libraries(demo_tests PRIVATE Poseidon::core_yaml GTest::gtest_main)
gtest_discover_tests(demo_tests PROPERTIES FIXTURES_REQUIRED demo_track)
