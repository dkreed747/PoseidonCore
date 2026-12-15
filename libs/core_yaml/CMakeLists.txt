# Mission files: a tree definition to and from YAML text. The only user of yaml-cpp.
find_package(yaml-cpp REQUIRED)
add_library(core_yaml STATIC src/yaml.cpp)
add_library(Poseidon::core_yaml ALIAS core_yaml)
target_include_directories(core_yaml PUBLIC include)
target_link_libraries(core_yaml PUBLIC Poseidon::core_engine PRIVATE yaml-cpp::yaml-cpp)

add_executable(core_yaml_tests tests/yaml_test.cpp)
target_link_libraries(core_yaml_tests PRIVATE Poseidon::core_yaml GTest::gtest_main)
gtest_discover_tests(core_yaml_tests)
