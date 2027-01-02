# Triton: the API's messages, generated from the .proto file, and what turns a Forge type or
# value into its message and back.
find_package(Protobuf REQUIRED)
add_library(triton STATIC proto/poseidon/triton/v1/triton.proto)
add_library(Poseidon::triton ALIAS triton)
protobuf_generate(TARGET triton IMPORT_DIRS proto PROTOC_OUT_DIR ${CMAKE_CURRENT_BINARY_DIR})
target_include_directories(triton SYSTEM PUBLIC ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(triton PUBLIC protobuf::libprotobuf)
target_compile_options(triton PRIVATE -w)
set_target_properties(triton PROPERTIES CXX_CLANG_TIDY "")

# Its own target, so that only protoc's code goes unlinted.
add_library(triton_values STATIC src/values.cpp)
add_library(Poseidon::triton_values ALIAS triton_values)
target_include_directories(triton_values PUBLIC include)
target_link_libraries(triton_values PUBLIC Poseidon::triton Poseidon::forge)

find_package(OpenSSL REQUIRED)
add_library(triton_proof STATIC src/proof.cpp)
add_library(Poseidon::triton_proof ALIAS triton_proof)
target_include_directories(triton_proof PUBLIC include)
target_link_libraries(triton_proof PRIVATE OpenSSL::Crypto)

add_executable(triton_tests tests/proof_test.cpp tests/record_test.cpp tests/triton_test.cpp tests/values_test.cpp)
target_compile_definitions(triton_tests PRIVATE
  API_RECORD="${CMAKE_CURRENT_SOURCE_DIR}/tests/api_record.txt"
  API_NOW="${CMAKE_CURRENT_BINARY_DIR}/api_now.txt")
target_link_libraries(triton_tests PRIVATE Poseidon::triton_values Poseidon::triton_proof
  GTest::gtest_main)
gtest_discover_tests(triton_tests)
