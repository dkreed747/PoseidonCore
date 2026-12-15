# The smallest plugin. Builds in-tree and, unchanged, out of tree against the installed SDK.
# Copy this directory to start a plugin.
cmake_minimum_required(VERSION 3.28)
project(poseidon_example LANGUAGES CXX)

if(NOT TARGET Poseidon::forge)
  find_package(PoseidonForge REQUIRED)
endif()

add_library(poseidon_example MODULE src/example.cpp)
target_link_libraries(poseidon_example PRIVATE Poseidon::forge)
