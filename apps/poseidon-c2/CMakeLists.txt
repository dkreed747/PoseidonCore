find_package(OpenSSL REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(httplib REQUIRED IMPORTED_TARGET cpp-httplib)
add_executable(poseidon-c2 src/main.cpp)
target_link_libraries(poseidon-c2 PRIVATE Poseidon::triton_zenoh PkgConfig::httplib OpenSSL::Crypto)
install(TARGETS poseidon-c2)

set(site ${CMAKE_CURRENT_BINARY_DIR}/site)
set(zenoh "scouting: { multicast: { enabled: false } }")
file(WRITE ${site}/core.json5
  "{ mode: 'router', ${zenoh}, listen: { endpoints: ['tcp/127.0.0.1:17460'] } }\n")
file(WRITE ${site}/station.json5
  "{ mode: 'peer', ${zenoh}, listen: { endpoints: [] }, connect: { endpoints: ['tcp/127.0.0.1:17460', 'tcp/127.0.0.1:17461'] } }\n")
file(WRITE ${site}/platform.yaml
  "core: { id: 5b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50, name: auv1, authority: authority.yaml }\n")
file(WRITE ${site}/second.json5
  "{ mode: 'router', ${zenoh}, listen: { endpoints: ['tcp/127.0.0.1:17461'] } }\n")
file(WRITE ${site}/second.yaml
  "core: { id: 6b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50, name: auv2 }\n")
file(WRITE ${site}/authority.yaml
  "lease_seconds: 600\ntrust_names: true\nprincipals: [{ name: station-a, role: operator }]\n")
file(WRITE ${site}/trees/far.yaml
  "poseidon: 1\ntree: far\nroot: { type: LocalMoveToWaypoint, ports: { target: { north: 900, east: 0 }, level: { depth: 0 } } }\n")
file(WRITE ${site}/page/index.html "the page\n")
add_executable(c2_tests tests/c2_test.cpp)
target_compile_definitions(c2_tests PRIVATE CORE="$<TARGET_FILE:poseidon-core>"
  C2="$<TARGET_FILE:poseidon-c2>" SITE="${site}" PLUGINS="${PROJECT_BINARY_DIR}/plugins")
target_link_libraries(c2_tests PRIVATE Poseidon::triton PkgConfig::httplib OpenSSL::Crypto
  GTest::gtest_main)
add_dependencies(c2_tests poseidon-c2 poseidon-core)
gtest_discover_tests(c2_tests PROPERTIES RESOURCE_LOCK c2_port)
