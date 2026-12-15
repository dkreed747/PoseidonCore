# Triton: the API's messages, generated from the .proto file. The only code here is protoc's.
find_package(Protobuf REQUIRED)
add_library(triton STATIC proto/poseidon/triton/v1/triton.proto)
add_library(Poseidon::triton ALIAS triton)
protobuf_generate(TARGET triton IMPORT_DIRS proto PROTOC_OUT_DIR ${CMAKE_CURRENT_BINARY_DIR})
target_include_directories(triton SYSTEM PUBLIC ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(triton PUBLIC protobuf::libprotobuf)
target_compile_options(triton PRIVATE -w)
set_target_properties(triton PROPERTIES CXX_CLANG_TIDY "")

add_executable(triton_tests tests/triton_test.cpp)
target_link_libraries(triton_tests PRIVATE Poseidon::triton GTest::gtest_main)
gtest_discover_tests(triton_tests)
