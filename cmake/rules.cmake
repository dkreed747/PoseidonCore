# The repository's rules, checked at configure. A broken rule stops the build and says which.
# The sentences are in CLAUDE.md. Included last, from the top CMakeLists.txt.

# Who may link what: the Parts table of docs/architecture.md. A plugin, a test's plugin too, links
# only Forge and needs no row. Neither does a test, which is whatever links GoogleTest.
set(links_forge "")
set(links_core_engine Poseidon::forge ${CMAKE_DL_LIBS})
set(links_core_yaml Poseidon::core_engine yaml-cpp::yaml-cpp)
set(links_triton protobuf::libprotobuf)
set(links_triton_values Poseidon::triton Poseidon::forge)
set(links_core_api Poseidon::core_engine Poseidon::triton_values zenohcxx::zenohc)
set(links_triton_zenoh Poseidon::triton zenohcxx::zenohc)
set(links_poseidon-core Poseidon::core_api Poseidon::core_yaml)
set(links_poseidon Poseidon::triton_zenoh Poseidon::triton_values Poseidon::core_yaml)

function(check_links directory)
  get_directory_property(below DIRECTORY ${directory} SUBDIRECTORIES)
  foreach(subdirectory IN LISTS below)
    check_links(${subdirectory})
  endforeach()
  get_directory_property(targets DIRECTORY ${directory} BUILDSYSTEM_TARGETS)
  foreach(target IN LISTS targets)
    get_target_property(type ${target} TYPE)
    get_target_property(links ${target} LINK_LIBRARIES)
    if(NOT links)
      set(links "")
    endif()
    if(type STREQUAL "UTILITY" OR "GTest::gtest_main" IN_LIST links)
      continue()
    elseif(type STREQUAL "MODULE_LIBRARY")
      set(allowed Poseidon::forge)
    elseif(DEFINED links_${target})
      set(allowed ${links_${target}})
    else()
      message(SEND_ERROR "${target} has no row in cmake/rules.cmake that says what it may link")
      continue()
    endif()
    list(JOIN allowed ", " may)
    foreach(link IN LISTS links)
      if(NOT link IN_LIST allowed)
        message(SEND_ERROR "${target} links ${link}. It may link only: ${may}")
      endif()
    endforeach()
  endforeach()
endfunction()
check_links(${PROJECT_SOURCE_DIR})

# A package is libs|apps|plugins/<name> with a CMakeLists.txt, and both tables of packages name it.
file(READ ${PROJECT_SOURCE_DIR}/README.md readme)
file(READ ${PROJECT_SOURCE_DIR}/docs/architecture.md architecture)
file(GLOB packages RELATIVE ${PROJECT_SOURCE_DIR} CONFIGURE_DEPENDS
  ${PROJECT_SOURCE_DIR}/libs/* ${PROJECT_SOURCE_DIR}/apps/* ${PROJECT_SOURCE_DIR}/plugins/*)
foreach(package IN LISTS packages)
  if(NOT EXISTS ${PROJECT_SOURCE_DIR}/${package}/CMakeLists.txt)
    message(SEND_ERROR "${package} has no CMakeLists.txt")
  endif()
  string(FIND "${readme}" "| `${package}/` |" in_readme)
  if(in_readme EQUAL -1)
    message(SEND_ERROR "${package} is not in the Layout table of README.md")
  endif()
  # The Parts table has one row for all plugins, which names each.
  string(REGEX REPLACE "^plugins/" "" part ${package})
  string(FIND "${architecture}" "`${part}`" in_architecture)
  if(in_architecture EQUAL -1)
    message(SEND_ERROR "${package} is not in the Parts table of docs/architecture.md")
  endif()
endforeach()

# Headers only in include/.
file(GLOB_RECURSE headers RELATIVE ${PROJECT_SOURCE_DIR} CONFIGURE_DEPENDS
  ${PROJECT_SOURCE_DIR}/libs/*.hpp ${PROJECT_SOURCE_DIR}/apps/*.hpp ${PROJECT_SOURCE_DIR}/plugins/*.hpp)
foreach(header IN LISTS headers)
  if(NOT header MATCHES "^[a-z]+/[^/]+/include/")
    message(SEND_ERROR "${header} is a header outside its package's include/")
  endif()
endforeach()

# Never fetch or vendor: third-party libraries come from the toolchain image.
file(GLOB_RECURSE build_files CONFIGURE_DEPENDS
  ${PROJECT_SOURCE_DIR}/libs/*CMakeLists.txt ${PROJECT_SOURCE_DIR}/apps/*CMakeLists.txt
  ${PROJECT_SOURCE_DIR}/plugins/*CMakeLists.txt)
foreach(build_file IN LISTS build_files ITEMS ${PROJECT_SOURCE_DIR}/CMakeLists.txt)
  file(STRINGS ${build_file} fetches REGEX "FetchContent|ExternalProject")
  if(fetches)
    message(SEND_ERROR "${build_file} fetches a dependency: ${fetches}")
  endif()
endforeach()
if(EXISTS ${PROJECT_SOURCE_DIR}/.gitmodules)
  message(SEND_ERROR ".gitmodules vendors a dependency")
endif()

# A race: line for Zenoh's library also hides a race in Poseidon code that runs on a Zenoh thread.
file(STRINGS ${PROJECT_SOURCE_DIR}/tsan.supp hidden_races REGEX "^race:.*zenoh")
if(hidden_races)
  message(SEND_ERROR "tsan.supp: ${hidden_races} hides races in Poseidon code. See its comment")
endif()
