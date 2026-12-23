# The engine: blackboard, compiler, tick cycle, the built-in composites and the event stream.
add_library(core_engine STATIC src/binding.cpp src/blackboard.cpp src/compiler.cpp src/composites.cpp
  src/engine.cpp src/expand.cpp src/failure_recorder.cpp src/loader.cpp src/terminal.cpp
  src/utf8.cpp)
add_library(Poseidon::core_engine ALIAS core_engine)
target_include_directories(core_engine PUBLIC include)
target_link_libraries(core_engine PUBLIC Poseidon::forge PRIVATE ${CMAKE_DL_LIBS})

# The loader tests load real libraries: two plugins, three bad ones in bad/, two that lay out one
# type differently in layout/, one in clash/ that adds an Io and then makes it another type, and Forge itself.
add_library(stale_plugin MODULE tests/stale_plugin.cpp)
add_library(throwing_plugin MODULE tests/stale_plugin.cpp)
target_compile_definitions(throwing_plugin PRIVATE THROWING)
add_library(composite_plugin MODULE tests/composite_plugin.cpp)
foreach(bad stale_plugin throwing_plugin composite_plugin)
  target_link_libraries(${bad} PRIVATE Poseidon::forge)
  set_target_properties(${bad} PROPERTIES LIBRARY_OUTPUT_DIRECTORY bad)
endforeach()
add_library(narrow_plugin MODULE tests/layout_plugin.cpp)
target_compile_definitions(narrow_plugin PRIVATE REAL=float WHOLE=std::int16_t NODE="ReadsNarrow")
add_library(wide_plugin MODULE tests/layout_plugin.cpp)
target_compile_definitions(wide_plugin PRIVATE REAL=double WHOLE=std::int64_t NODE="ReadsWide")
foreach(layout narrow_plugin wide_plugin)
  target_link_libraries(${layout} PRIVATE Poseidon::forge)
  set_target_properties(${layout} PROPERTIES LIBRARY_OUTPUT_DIRECTORY layout)
endforeach()

add_library(clash_plugin MODULE tests/layout_plugin.cpp)
target_compile_definitions(clash_plugin PRIVATE REAL=double WHOLE=double NODE="ReadsClash" WITH_IO)
target_link_libraries(clash_plugin PRIVATE Poseidon::forge)
set_target_properties(clash_plugin PROPERTIES LIBRARY_OUTPUT_DIRECTORY clash)

add_executable(core_engine_tests tests/engine_test.cpp tests/failure_recorder_test.cpp
  tests/freshness_test.cpp tests/loader_test.cpp tests/terminal_test.cpp tests/utf8_test.cpp)
target_compile_definitions(core_engine_tests PRIVATE
  STANDARD_PLUGIN="$<TARGET_FILE:poseidon_standard>" EXAMPLE_PLUGIN="$<TARGET_FILE:poseidon_example>"
  BAD_PLUGINS="$<TARGET_FILE_DIR:stale_plugin>" LAYOUT_PLUGINS="$<TARGET_FILE_DIR:wide_plugin>"
  WIDE_PLUGIN="$<TARGET_FILE:wide_plugin>" CLASH_PLUGIN="$<TARGET_FILE:clash_plugin>"
  FORGE_LIBRARY="$<TARGET_FILE:forge>")
add_dependencies(core_engine_tests poseidon_standard poseidon_example stale_plugin throwing_plugin
  composite_plugin narrow_plugin wide_plugin clash_plugin)
target_link_libraries(core_engine_tests PRIVATE Poseidon::core_engine GTest::gtest_main)
gtest_discover_tests(core_engine_tests)
