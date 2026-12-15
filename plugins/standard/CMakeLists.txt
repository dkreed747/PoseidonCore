# Builds in-tree and, unchanged, out of tree against the installed SDK. Copy it to start a plugin.
cmake_minimum_required(VERSION 3.28)
project(poseidon_standard LANGUAGES CXX)

if(NOT TARGET Poseidon::forge)
  find_package(PoseidonForge REQUIRED)
endif()

add_library(poseidon_standard MODULE src/standard.cpp)
target_link_libraries(poseidon_standard PRIVATE Poseidon::forge)
install(TARGETS poseidon_standard LIBRARY DESTINATION lib/poseidon/plugins)
