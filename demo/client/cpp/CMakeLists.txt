cmake_minimum_required(VERSION 3.28)
project(my_client LANGUAGES CXX)

find_package(Protobuf REQUIRED)
find_package(zenohc REQUIRED)
find_package(zenohcxx REQUIRED)

# The C++ classes of Triton's messages, generated from the one file that defines them.
add_executable(client client.cpp proto/poseidon/triton/v1/triton.proto)
protobuf_generate(TARGET client IMPORT_DIRS proto PROTOC_OUT_DIR ${CMAKE_CURRENT_BINARY_DIR})
# An older CMake puts them one folder deeper, in proto/.
target_include_directories(client PRIVATE
  ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_CURRENT_BINARY_DIR}/proto)
target_link_libraries(client PRIVATE protobuf::libprotobuf zenohcxx::zenohc)
target_compile_features(client PRIVATE cxx_std_23)
