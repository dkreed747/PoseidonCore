# The engine: blackboard, compiler, tick cycle, the built-in composites and the event stream.
add_library(core_engine STATIC src/binding.cpp src/blackboard.cpp src/compiler.cpp src/composites.cpp
  src/engine.cpp src/expand.cpp src/loader.cpp)
add_library(Poseidon::core_engine ALIAS core_engine)
target_include_directories(core_engine PUBLIC include)
target_link_libraries(core_engine PUBLIC Poseidon::forge PRIVATE ${CMAKE_DL_LIBS})

# The loader tests load real libraries: two plugins, two bad ones in bad/, and Forge itself.
add_library(stale_plugin MODULE tests/stale_plugin.cpp)
add_library(throwing_plugin MODULE tests/stale_plugin.cpp)
target_compile_definitions(throwing_plugin PRIVATE THROWING)
foreach(bad stale_plugin throwing_plugin)
  target_link_libraries(${bad} PRIVATE Poseidon::forge)
  set_target_properties(${bad} PROPERTIES LIBRARY_OUTPUT_DIRECTORY bad)
endforeach()

add_executable(core_engine_tests tests/engine_test.cpp tests/loader_test.cpp)
target_compile_definitions(core_engine_tests PRIVATE
  STANDARD_PLUGIN="$<TARGET_FILE:poseidon_standard>" EXAMPLE_PLUGIN="$<TARGET_FILE:poseidon_example>"
  BAD_PLUGINS="$<TARGET_FILE_DIR:stale_plugin>" FORGE_LIBRARY="$<TARGET_FILE:forge>")
add_dependencies(core_engine_tests poseidon_standard poseidon_example stale_plugin throwing_plugin)
target_link_libraries(core_engine_tests PRIVATE Poseidon::core_engine GTest::gtest_main)
gtest_discover_tests(core_engine_tests)
