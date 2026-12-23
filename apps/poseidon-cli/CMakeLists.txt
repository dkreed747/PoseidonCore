# The `poseidon` command-line client: lists, starts, stops and watches over the API.
add_executable(poseidon src/main.cpp)
target_link_libraries(poseidon PRIVATE Poseidon::triton_zenoh Poseidon::triton_values
  Poseidon::core_yaml)
install(TARGETS poseidon)

# The tests serve missions of demo/. The image build has none.
set(demo ${PROJECT_SOURCE_DIR}/demo)
if(NOT EXISTS ${demo})
  return()
endif()

# The CLI against a served Core: cli_tests starts the Core and runs `poseidon` commands, on a
# local port with discovery off. The saved trees are the demo's and a mission that ends in seconds.
set(cli ${CMAKE_CURRENT_BINARY_DIR}/cli)
file(COPY ${demo}/trees/drift_for.yaml ${demo}/trees/loiter_for.yaml DESTINATION ${cli}/trees)
file(COPY_FILE ${demo}/mission.yaml ${cli}/trees/demo.yaml)
file(WRITE ${cli}/trees/hop.yaml
  "poseidon: 1\ntree: hop\nroot: { type: LocalMoveToWaypoint, ports: { target: { north: 4, east: 0 }, depth: 0 } }\n")
# A mission with what a hand slips in: a port its node lacks, and a value that is no number.
file(WRITE ${cli}/trees/slip.yaml
  "poseidon: 1\ntree: slip\nroot: { type: LocalMoveToWaypoint, ports: { sped: 2, speed: fast } }\n")
file(WRITE ${cli}/platform.yaml
  "core: { id: 5b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50, name: auv1, authority: authority.yaml }\n")
# Its lease outlasts every test.
file(WRITE ${cli}/authority.yaml
  "lease_seconds: 600\nprincipals: [{ name: station-a, role: operator }, { name: station-b, role: operator }, { name: lead, role: supervisor }]\n")
# The same Core with a folder for its library, and a mission file that has changed since.
file(WRITE ${cli}/trees/again/hop.yaml
  "poseidon: 1\ntree: hop\nroot: { type: LocalMoveToWaypoint, ports: { target: { north: 9, east: 0 }, depth: 0 } }\n")
file(MAKE_DIRECTORY ${cli}/state)
file(WRITE ${cli}/saving.yaml
  "core: { id: 5b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50, name: auv1, authority: authority.yaml, state: state }\n")
# The same Core with a second for a mission, and a fallback tree that is home at once.
file(WRITE ${cli}/home.yaml
  "poseidon: 1\ntree: home\nroot: { type: Sequence, children: [{ type: LocalMoveToWaypoint, ports: { target: {}, depth: 0 } }] }\n")
file(WRITE ${cli}/short.yaml
  "core: { id: 5b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50, name: auv1, authority: authority.yaml, max_seconds: 1, fallback: home.yaml }\n")
# A second library, whose only mission flies for minutes: library ID 1, which was DriftFor's.
file(WRITE ${cli}/trees/few/slow.yaml
  "poseidon: 1\ntree: slow\nrole: scout\nroot: { type: LocalMoveToWaypoint, ports: { target: { north: 500, east: 0 }, depth: 0 } }\n")
# A third, for a Core whose one plugin has a port narrower than a value, an int too large for it,
# and a port with structs inside a struct.
add_library(count_plugin MODULE tests/count_plugin.cpp)
target_link_libraries(count_plugin PRIVATE Poseidon::forge)
set_target_properties(count_plugin PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${cli}/count/plugins)
file(WRITE ${cli}/count/large.yaml
  "poseidon: 1\ntree: large\nroot: { type: Count, ports: { n: 99999999999 } }\n")
file(WRITE ${cli}/count/signs.yaml
  "poseidon: 1\ntree: signs\nroot: { type: Post, ports: { sign: { text: $$5, at: { x: 2, y: 3 } } } }\n")
# Two more Cores with one name, which share the first one's router.
set(twin 6b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50)
set(other 7b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50)
file(WRITE ${cli}/twin.yaml "core: { id: ${twin}, name: auv2, authority: authority.yaml }\n")
file(WRITE ${cli}/other.yaml "core: { id: ${other}, name: auv2, authority: authority.yaml }\n")
set(zenoh "scouting: { multicast: { enabled: false } }")
# What deploy/ ships, on local ports: two Cores, each its own router, and the client of a team.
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
# Clients that lose every batch of events, the question for the state, and the stop.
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
target_link_libraries(cli_tests PRIVATE Poseidon::triton_zenoh GTest::gtest_main)
add_dependencies(cli_tests poseidon poseidon-core count_plugin)
gtest_discover_tests(cli_tests PROPERTIES RESOURCE_LOCK cli_port)
