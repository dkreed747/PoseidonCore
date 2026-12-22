# The repository's rules, checked at configure. A broken rule stops the build and says which.
# The sentences are in CLAUDE.md. Included last, from the top CMakeLists.txt.

# Who may link what. This table is the rule, and the Parts table of docs/architecture.md says the
# same to a reader. Every plugin, a test's plugin too, takes the plugin row. A test, which is an
# executable that links GoogleTest, needs none. A row is named for its target: the CLI's is
# links_poseidon.
#
# A domain is header-only, over Forge or over a wider domain. A plugin may link Forge through one.
set(links_marine Poseidon::forge)
set(links_uuv Poseidon::marine)
set(links_plugin Poseidon::forge Poseidon::marine Poseidon::uuv)
set(links_forge "")
set(links_core_engine Poseidon::forge ${CMAKE_DL_LIBS})
set(links_core_yaml Poseidon::core_engine yaml-cpp::yaml-cpp)
set(links_core_library Poseidon::core_engine Poseidon::core_yaml OpenSSL::Crypto)
set(links_core_team Poseidon::forge)
set(links_triton protobuf::libprotobuf)
set(links_triton_values Poseidon::triton Poseidon::forge)
set(links_core_api Poseidon::core_library Poseidon::core_yaml Poseidon::triton_values zenohcxx::zenohc)
set(links_triton_zenoh Poseidon::triton zenohcxx::zenohc)
set(links_poseidon-core Poseidon::core_api Poseidon::core_library Poseidon::core_team
  Poseidon::core_yaml)
set(links_poseidon Poseidon::triton_zenoh Poseidon::triton_values Poseidon::core_yaml)

function(check_links directory)
  get_directory_property(below DIRECTORY ${directory} SUBDIRECTORIES)
  foreach(subdirectory IN LISTS below)
    check_links(${subdirectory})
  endforeach()
  get_directory_property(targets DIRECTORY ${directory} BUILDSYSTEM_TARGETS)
  foreach(target IN LISTS targets)
    get_target_property(type ${target} TYPE)
    # What it links for itself and what it hands on. A private link of a static library is
    # handed on as $<LINK_ONLY:name>.
    set(links "")
    foreach(property LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
      get_target_property(named ${target} ${property})
      if(named)
        string(REGEX REPLACE "\\$<LINK_ONLY:([^>]*)>" "\\1" named "${named}")
        list(APPEND links ${named})
      endif()
    endforeach()
    list(REMOVE_DUPLICATES links)
    if(type STREQUAL "UTILITY")
      continue()
    elseif(type STREQUAL "MODULE_LIBRARY")
      set(allowed ${links_plugin})
    elseif(type STREQUAL "EXECUTABLE" AND "GTest::gtest_main" IN_LIST links)
      continue()
    elseif(DEFINED links_${target})
      set(allowed ${links_${target}})
    else()
      message(SEND_ERROR "${target} has no row in cmake/rules.cmake that says what it may link. "
        "A test needs none: it is an executable that links GTest::gtest_main")
      continue()
    endif()
    list(JOIN allowed ", " may)
    if(NOT allowed)
      set(may "nothing")
    endif()
    foreach(link IN LISTS links)
      if(NOT link IN_LIST allowed)
        message(SEND_ERROR "${target} links ${link}. By these names, it may link only: ${may}")
      endif()
    endforeach()
  endforeach()
endfunction()
check_links(${PROJECT_SOURCE_DIR})

# A package is libs|apps|plugins/<name> with a CMakeLists.txt, and both tables of packages name it.
file(READ ${PROJECT_SOURCE_DIR}/README.md readme)
file(READ ${PROJECT_SOURCE_DIR}/docs/architecture.md architecture)
file(STRINGS ${PROJECT_SOURCE_DIR}/docs/architecture.md plugins_row REGEX "^\\| Plugins \\|")
file(GLOB packages RELATIVE ${PROJECT_SOURCE_DIR} CONFIGURE_DEPENDS
  ${PROJECT_SOURCE_DIR}/libs/* ${PROJECT_SOURCE_DIR}/apps/* ${PROJECT_SOURCE_DIR}/plugins/*)
foreach(package IN LISTS packages)
  if(NOT IS_DIRECTORY ${PROJECT_SOURCE_DIR}/${package})
    continue()
  endif()
  if(NOT EXISTS ${PROJECT_SOURCE_DIR}/${package}/CMakeLists.txt)
    message(SEND_ERROR "${package} is in a package's place and has no CMakeLists.txt. "
      "Delete it if a branch switch left it behind")
    continue()
  endif()
  string(FIND "${readme}" "| `${package}/` |" in_readme)
  if(in_readme EQUAL -1)
    message(SEND_ERROR "The Layout table of README.md has no row | `${package}/` |")
  endif()
  # The Parts table has one row for all plugins, which names each.
  if(package MATCHES "^plugins/(.*)")
    string(FIND "${plugins_row}" "`${CMAKE_MATCH_1}`" in_architecture)
  else()
    string(FIND "${architecture}" "| `${package}` |" in_architecture)
  endif()
  if(in_architecture EQUAL -1)
    message(SEND_ERROR "${package} is not in the Parts table of docs/architecture.md")
  endif()
endforeach()

# Headers only in include/.
file(GLOB_RECURSE headers RELATIVE ${PROJECT_SOURCE_DIR} CONFIGURE_DEPENDS
  ${PROJECT_SOURCE_DIR}/libs/*.h* ${PROJECT_SOURCE_DIR}/apps/*.h* ${PROJECT_SOURCE_DIR}/plugins/*.h*)
foreach(header IN LISTS headers)
  if(header MATCHES "\\.(h|hh|hpp)$" AND NOT header MATCHES "^[a-z]+/[^/]+/include/")
    message(SEND_ERROR "${header} is a header outside its package's include/")
  endif()
endforeach()

# Never fetch or vendor: third-party libraries come from the toolchain image.
# This file is the one that may name the two modules.
file(GLOB_RECURSE build_files RELATIVE ${PROJECT_SOURCE_DIR} CONFIGURE_DEPENDS
  ${PROJECT_SOURCE_DIR}/libs/*CMakeLists.txt ${PROJECT_SOURCE_DIR}/apps/*CMakeLists.txt
  ${PROJECT_SOURCE_DIR}/plugins/*CMakeLists.txt ${PROJECT_SOURCE_DIR}/cmake/*.cmake)
list(REMOVE_ITEM build_files cmake/rules.cmake)
foreach(build_file IN LISTS build_files ITEMS CMakeLists.txt)
  file(STRINGS ${PROJECT_SOURCE_DIR}/${build_file} fetches REGEX "FetchContent|ExternalProject")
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

# A test that docs/semantics.md names, as `Suite.Name`, is a test.
file(GLOB_RECURSE test_files CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/libs/*_test.cpp
  ${PROJECT_SOURCE_DIR}/apps/*_test.cpp ${PROJECT_SOURCE_DIR}/plugins/*_test.cpp)
set(tests "")
foreach(test_file IN LISTS test_files)
  file(STRINGS ${test_file} declared REGEX "^TEST(_F)?\\(")
  string(APPEND tests "${declared}\n")
endforeach()
file(READ ${PROJECT_SOURCE_DIR}/docs/semantics.md semantics)
string(REGEX MATCHALL "`[A-Z][A-Za-z0-9]*\\.[A-Z][A-Za-z0-9]*`" named_tests "${semantics}")
foreach(named_test IN LISTS named_tests)
  string(REGEX REPLACE "`(.*)\\.(.*)`" "(\\1, \\2)" declaration "${named_test}")
  string(FIND "${tests}" "${declaration}" found)
  if(found EQUAL -1)
    message(SEND_ERROR "docs/semantics.md names ${named_test}, which is no test")
  endif()
endforeach()

# Forge and the Core know no domain, in what they say either: a comment, a string or a test there
# uses made-up names, `example.Point`. The domains are what links_plugin has besides Forge. The
# names of one are its package's, `uuv`, and each key and type its headers spell,
# `"nav.position"`. The apps' own tests fly the real plugins, so they may name them.
set(domains ${links_plugin})
list(REMOVE_ITEM domains Poseidon::forge)
list(TRANSFORM domains REPLACE "^Poseidon::" "")
set(domain_names ${domains})
foreach(domain IN LISTS domains)
  file(GLOB_RECURSE domain_headers CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/plugins/${domain}/include/*)
  foreach(header IN LISTS domain_headers)
    file(READ ${header} header)
    string(REGEX MATCHALL "\"[A-Za-z_][A-Za-z0-9_]*(\\.[A-Za-z_][A-Za-z0-9_]*)+\"" spelled "${header}")
    string(REPLACE "\"" "" spelled "${spelled}")
    list(APPEND domain_names ${spelled})
  endforeach()
endforeach()
list(REMOVE_DUPLICATES domain_names)
list(JOIN domain_names "|" domain_names)
string(REPLACE "." "\\." domain_names "${domain_names}")
file(GLOB_RECURSE core_files RELATIVE ${PROJECT_SOURCE_DIR} CONFIGURE_DEPENDS
  ${PROJECT_SOURCE_DIR}/libs/* ${PROJECT_SOURCE_DIR}/apps/*/src/*)
foreach(core_file IN LISTS core_files)
  file(STRINGS ${PROJECT_SOURCE_DIR}/${core_file} named
    REGEX "(^|[^A-Za-z0-9_])(${domain_names})([^A-Za-z0-9_]|$)")
  if(named MATCHES "(^|[^A-Za-z0-9_])(${domain_names})([^A-Za-z0-9_]|$)")
    message(SEND_ERROR "${core_file} says ${CMAKE_MATCH_2}, a name of a domain. "
      "Use a made-up name, as example.Point")
  endif()
endforeach()
