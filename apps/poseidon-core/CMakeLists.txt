add_executable(poseidon-core src/main.cpp)
target_link_libraries(poseidon-core PRIVATE Poseidon::core_engine)
install(TARGETS poseidon-core)
add_test(NAME poseidon_core_runs COMMAND poseidon-core)
set_tests_properties(poseidon_core_runs PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=$<TARGET_FILE_DIR:poseidon_standard>")
