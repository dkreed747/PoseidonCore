cmake_minimum_required(VERSION 3.28)
file(STRINGS VERSION POSEIDON_VERSION LIMIT_COUNT 1)
project(Poseidon VERSION ${POSEIDON_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_INSTALL_RPATH "$ORIGIN/../lib")
add_compile_options(-Wall -Wextra -Wpedantic)

find_package(GTest REQUIRED)
enable_testing()

install(FILES LICENSE DESTINATION share/doc/poseidon)

add_subdirectory(libs/forge)
add_subdirectory(libs/core_engine)
add_subdirectory(libs/core_yaml)
add_subdirectory(libs/core_library)
add_subdirectory(libs/core_team)
add_subdirectory(libs/triton)
add_subdirectory(libs/core_api)
add_subdirectory(libs/triton_zenoh)
add_subdirectory(plugins/standard)
add_subdirectory(plugins/example)
add_subdirectory(plugins/marine)
add_subdirectory(plugins/uuv)
add_subdirectory(plugins/sim)
add_subdirectory(plugins/holoocean)
add_subdirectory(plugins/behaviors)
add_subdirectory(apps/poseidon-core)
add_subdirectory(apps/poseidon-cli)

# The image build has only the sources: docker/Dockerfile. Its apps have no tests that need demo/
# either.
if(NOT EXISTS ${PROJECT_SOURCE_DIR}/demo)
  message(STATUS "No demo/: without the tests that need it, and without cmake/rules.cmake")
  return()
endif()

# A reader writes subtrees of their own in demo/trees/, and no test may take them in: the tests
# number the saved trees. Configures a copy of the repository that has one.
set(own ${PROJECT_BINARY_DIR}/own_subtree)
add_test(NAME no_test_takes_in_a_readers_subtree COMMAND sh -ec
  "rm -rf ${own}; mkdir ${own}
  tar -c --exclude=./.git --exclude=./build --exclude=own_subtree . | tar -x -C ${own}
  cp demo/trees/drift_for.yaml ${own}/demo/trees/own.yaml
  ${CMAKE_COMMAND} -S ${own} -B ${own}/build -G Ninja -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
  found=$(find ${own}/build -name own.yaml); echo \"Copied to: $found\"; test -z \"$found\""
  WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})

# The rules of the repository, checked against everything above.
include(cmake/rules.cmake)
