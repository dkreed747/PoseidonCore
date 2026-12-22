# Forge: the contracts and type system every plugin links. Links nothing but the standard library.
include(GenerateExportHeader)

add_library(forge SHARED src/forge.cpp)
add_library(Poseidon::forge ALIAS forge)
generate_export_header(forge BASE_NAME poseidon_forge EXPORT_FILE_NAME include/poseidon/export.hpp)
set_target_properties(forge PROPERTIES OUTPUT_NAME poseidon_forge SOVERSION ${PROJECT_VERSION_MAJOR})
target_compile_definitions(forge PRIVATE POSEIDON_VERSION="${PROJECT_VERSION}")
target_compile_features(forge PUBLIC cxx_std_23)
target_include_directories(forge PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
  $<INSTALL_INTERFACE:include>)

# The installed SDK: find_package(PoseidonForge) gives Poseidon::forge, the same name as in-tree.
install(TARGETS forge EXPORT PoseidonForge)
install(DIRECTORY include/ ${CMAKE_CURRENT_BINARY_DIR}/include/ TYPE INCLUDE)
install(EXPORT PoseidonForge NAMESPACE Poseidon:: FILE PoseidonForgeConfig.cmake
  DESTINATION lib/cmake/PoseidonForge)

add_executable(forge_tests tests/version_test.cpp tests/contract_test.cpp tests/value_test.cpp)
target_link_libraries(forge_tests PRIVATE Poseidon::forge GTest::gtest_main)
gtest_discover_tests(forge_tests)

# A program of its own: beside a file that prints a Status without node_test.hpp, bytes may win.
add_executable(forge_node_tests tests/node_test_test.cpp)
target_link_libraries(forge_node_tests PRIVATE Poseidon::forge GTest::gtest_main)
gtest_discover_tests(forge_node_tests)
