add_executable(poseidon src/main.cpp)
target_link_libraries(poseidon PRIVATE Poseidon::triton_zenoh Poseidon::triton_proof Poseidon::triton_values
  Poseidon::core_yaml)
install(TARGETS poseidon)

set(demo ${PROJECT_SOURCE_DIR}/demo)
if(NOT EXISTS ${demo})
  return()
endif()

set(cli ${CMAKE_CURRENT_BINARY_DIR}/cli)
file(COPY ${demo}/trees/drift_for.yaml ${demo}/trees/loiter_for.yaml DESTINATION ${cli}/trees)
file(COPY_FILE ${demo}/mission.yaml ${cli}/trees/demo.yaml)
file(COPY ${demo}/guide/alone.yaml DESTINATION ${cli}/trees/alone)
file(WRITE ${cli}/trees/hop.yaml
  "poseidon: 1\ntree: hop\nroot: { type: LocalMoveToWaypoint, ports: { target: { north: 4, east: 0 }, level: { depth: 0 } } }\n")
file(WRITE ${cli}/trees/slip.yaml
  "poseidon: 1\ntree: slip\nroot: { type: LocalMoveToWaypoint, ports: { sped: 2, speed: fast } }\n")
file(WRITE ${cli}/platform.yaml
  "core: { id: 5b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50, name: auv1, authority: authority.yaml }\n")
set(principals "trust_names: true\nprincipals: [{ name: station-a, role: operator }, { name: station-b, role: operator }, { name: lead, role: supervisor }]\n")
file(WRITE ${cli}/authority.yaml "lease_seconds: 600\n${principals}")
file(WRITE ${cli}/brief_authority.yaml "lease_seconds: 3\n${principals}")
file(WRITE ${cli}/brief.yaml
  "core: { id: 5b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50, name: auv1, authority: brief_authority.yaml }\n")
file(WRITE ${cli}/trees/again/hop.yaml
  "poseidon: 1\ntree: hop\nroot: { type: LocalMoveToWaypoint, ports: { target: { north: 9, east: 0 }, level: { depth: 0 } } }\n")
file(MAKE_DIRECTORY ${cli}/state)
file(WRITE ${cli}/saving.yaml
  "core: { id: 5b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50, name: auv1, authority: authority.yaml, state: state }\n")
file(WRITE ${cli}/find.yaml
  "poseidon: 1\ntree: find\ninterface: { outputs: { margin: float } }\nroot: { type: Within, ports: { value: 3, band: { low: 2, high: 20 }, margin: $margin } }\n")
file(WRITE ${cli}/restarts.yaml
  "core: { id: 5b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50, name: auv1, authority: authority.yaml, state: restarts }\n")
file(WRITE ${cli}/home.yaml
  "poseidon: 1\ntree: home\nroot: { type: Sequence, children: [{ type: LocalMoveToWaypoint, ports: { target: {}, level: { depth: 0 } } }] }\n")
file(WRITE ${cli}/short.yaml
  "core: { id: 5b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50, name: auv1, authority: authority.yaml, max_seconds: 1, fallback: home.yaml }\n")
file(WRITE ${cli}/away.yaml
  "core: { id: 5b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50, name: auv1, authority: authority.yaml, max_seconds: 1, fallback: trees/short/hop.yaml }\n")
file(WRITE ${cli}/trees/short/hop.yaml
  "poseidon: 1\ntree: hop\nroot: { type: LocalMoveToWaypoint, ports: { target: { north: 40, east: 0 }, level: { depth: 0 } } }\n")
file(WRITE ${cli}/trees/short/blink.yaml
  "poseidon: 1\ntree: blink\nfallback: none\nroot: { type: PlatformReady, ports: { reserve: 1 } }\n")
file(COPY ${demo}/fallback.yaml DESTINATION ${cli})
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${demo}/fault.yaml)
file(READ ${demo}/fault.yaml fault)
string(REPLACE "battery: 0.6" "battery: 0.3005" fault "${fault}")
string(REPLACE "core: { " "core: { id: 5b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50, name: auv1, authority: authority.yaml, " fault "${fault}")
file(WRITE ${cli}/fault.yaml "${fault}")
file(WRITE ${cli}/trees/few/slow.yaml
  "poseidon: 1\ntree: slow\nrole: scout\nroot: { type: LocalMoveToWaypoint, ports: { target: { north: 500, east: 0 }, level: { depth: 0 } } }\n")
add_library(count_plugin MODULE tests/count_plugin.cpp)
target_link_libraries(count_plugin PRIVATE Poseidon::forge)
set_target_properties(count_plugin PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${cli}/count/plugins)
file(WRITE ${cli}/count/large.yaml
  "poseidon: 1\ntree: large\nroot: { type: Count, ports: { n: 99999999999 } }\n")
file(WRITE ${cli}/count/signs.yaml
  "poseidon: 1\ntree: signs\nroot: { type: Post, ports: { sign: { text: $$5, at: { x: 2, y: 3 } } } }\n")
file(WRITE ${cli}/count/hold.yaml
  "poseidon: 1\ntree: hold\nroot: { type: Sequence, children: [{ type: Count, ports: { n: 1 } }, { type: Count, ports: { n: 2 } }, { type: Hold, ports: { n: $count.first, most: 8 }, children: [{ type: Count, ports: { n: 3 } }] }] }\n")
file(WRITE ${cli}/count/over.yaml
  "poseidon: 1\ntree: over\nblackboard: { n: int }\nroot: { type: Sequence, children: [{ type: Set, ports: { from: -1, to: $n } }, { type: Fallback, children: [{ type: Count, ports: { n: $n } }, { type: Set, ports: { from: 1, to: $n } }] }, { type: Set, ports: { from: $n, to: $n } }, { type: Count, ports: { n: 0 } }] }\n")
set(twin 6b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50)
set(other 7b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50)
file(WRITE ${cli}/twin.yaml "core: { id: ${twin}, name: auv2, authority: authority.yaml }\n")
file(WRITE ${cli}/other.yaml "core: { id: ${other}, name: auv2, authority: authority.yaml }\n")
set(zenoh "scouting: { multicast: { enabled: false } }")
set(shipped ${PROJECT_SOURCE_DIR}/deploy/config)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  ${shipped}/core.json5 ${shipped}/team.json5)
file(READ ${shipped}/core.json5 core)
file(READ ${shipped}/team.json5 team)
string(REPLACE "0.0.0.0:7447" "127.0.0.1:17448" first "${core}")
string(REPLACE "0.0.0.0:7447" "127.0.0.1:17449" second "${core}")
string(REPLACE "poseidon-core:7447" "127.0.0.1:17448" team "${team}")
string(REPLACE "second-core:7447" "127.0.0.1:17449" team "${team}")
file(WRITE ${cli}/core.json5 "${first}")
file(WRITE ${cli}/second.json5 "${second}")
file(WRITE ${cli}/team.json5 "${team}")
file(WRITE ${cli}/peer.json5 "{ mode: 'peer', ${zenoh},
  listen: { endpoints: ['tcp/127.0.0.1:0'] }, connect: { endpoints: ['tcp/127.0.0.1:17448'] } }\n")
file(WRITE ${cli}/client.json5
  "{ mode: 'client', ${zenoh}, connect: { endpoints: ['tcp/127.0.0.1:17448'] } }\n")
file(WRITE ${cli}/ipv6.json5
  "{ mode: 'client', ${zenoh}, connect: { endpoints: ['tcp/[::1]:17448'] } }\n")
function(losing file message flow key)
  file(WRITE ${cli}/${file}.json5 "{ mode: 'client', ${zenoh},
    connect: { endpoints: ['tcp/127.0.0.1:17448'] },
    access_control: { enabled: true, default_permission: 'allow',
      rules: [{ id: 'lost', messages: ['${message}'], flows: ['${flow}'], permission: 'deny',
                key_exprs: ['**/${key}'] }],
      subjects: [{ id: 'all' }], policies: [{ rules: ['lost'], subjects: ['all'] }] } }\n")
endfunction()
losing(lossy put ingress status/events)
losing(stateless query egress execution/state)
losing(stopless query egress execution/stop)
add_executable(cli_tests tests/cli_test.cpp)
target_compile_definitions(cli_tests PRIVATE CORE="$<TARGET_FILE:poseidon-core>"
  POSEIDON="$<TARGET_FILE:poseidon>" CLI_DIR="${cli}" PLUGINS="${PROJECT_BINARY_DIR}/plugins"
  TWIN_A="${twin}" TWIN_B="${other}")
target_link_libraries(cli_tests PRIVATE Poseidon::core_library Poseidon::triton_zenoh
  GTest::gtest_main)
add_dependencies(cli_tests poseidon poseidon-core count_plugin)
gtest_discover_tests(cli_tests PROPERTIES RESOURCE_LOCK cli_port)
