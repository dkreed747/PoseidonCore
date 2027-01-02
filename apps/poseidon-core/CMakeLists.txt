add_executable(poseidon-core src/main.cpp)
target_link_libraries(poseidon-core PRIVATE Poseidon::core_api Poseidon::core_library
  Poseidon::core_team Poseidon::core_yaml)
install(TARGETS poseidon-core)
add_test(NAME poseidon_core_runs COMMAND poseidon-core)
set_tests_properties(poseidon_core_runs PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=$<TARGET_FILE_DIR:poseidon_standard>")
add_test(NAME poseidon_core_refuses_a_bad_plugin COMMAND poseidon-core)
set_tests_properties(poseidon_core_refuses_a_bad_plugin PROPERTIES WILL_FAIL TRUE
  ENVIRONMENT "POSEIDON_PLUGINS=$<TARGET_FILE_DIR:stale_plugin>")

file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/escape/evil.yaml
  "poseidon: 1\ntree: evil\nblackboard: { leg: \"a\\x1b[2J\" }\nroot: { type: Sequence }\n")
add_test(NAME poseidon_core_logs_no_control_character COMMAND poseidon-core)
set_tests_properties(poseidon_core_logs_no_control_character PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=$<TARGET_FILE_DIR:poseidon_standard>;POSEIDON_TREES=${CMAKE_CURRENT_BINARY_DIR}/escape"
  PASS_REGULAR_EXPRESSION "which 'a.x1b.2J' is not")
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/escape/platform.txt "core: { plugins: \"no\\x1b[2J\" }\n")
add_test(NAME poseidon_core_prints_no_control_character
  COMMAND poseidon-core ${CMAKE_CURRENT_BINARY_DIR}/escape/platform.txt)
set_tests_properties(poseidon_core_prints_no_control_character PROPERTIES
  PASS_REGULAR_EXPRESSION "plugins from [^\n]*no.x1b.2J")

set(sighting ${CMAKE_CURRENT_BINARY_DIR}/sighting)
file(WRITE ${sighting}/mission.yaml
  "poseidon: 1\ntree: pass\nroot: { type: LocalMoveToWaypoint, ports: { target: { north: 80, east: 0 }, level: { depth: 0 } } }\n")
file(WRITE ${sighting}/platform.yaml
  "core: { track: [nav.position, detector.contact] }\nsim: { geo_origin: { latitude: 60, longitude: 5 }, detector_range: 20, target: { center: { latitude: 60, longitude: 5 }, radius: 40, start: { north: 30, east: 10 }, speed: 0 } }\n")
add_test(NAME poseidon_core_flies_past_a_target
  COMMAND poseidon-core ${sighting}/mission.yaml sighting.csv ${sighting}/platform.yaml)
set_tests_properties(poseidon_core_flies_past_a_target PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins"
  PASS_REGULAR_EXPRESSION "mission succeeded" FIXTURES_SETUP demo_track)

file(WRITE ${sighting}/nowhere.yaml "core: { track: [nav.position, nav.geo_position] }\nsim: {}\n")
add_test(NAME poseidon_core_names_a_track_key_without_a_value COMMAND sh -c
  "$<TARGET_FILE:poseidon-core> ${sighting}/mission.yaml nowhere.csv ${sighting}/nowhere.yaml 2>&1 | grep '^warning: the track' && tail -n 1 nowhere.csv")
set_tests_properties(poseidon_core_names_a_track_key_without_a_value PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins" PASS_REGULAR_EXPRESSION
  "^warning: the track has nothing for 'nav.geo_position': it never had a value\n[0-9.]+,7[0-9.]+,[-0-9.e]+,,,mission,1,LocalMoveToWaypoint\n$")

set(library ${CMAKE_CURRENT_BINARY_DIR}/library)
add_test(NAME poseidon_core_refuses_a_missing_library COMMAND poseidon-core)
set_tests_properties(poseidon_core_refuses_a_missing_library PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=$<TARGET_FILE_DIR:poseidon_standard>;POSEIDON_TREES=${library}/none"
  PASS_REGULAR_EXPRESSION "POSEIDON_TREES is not a directory")

file(WRITE ${library}/old.yaml
  "poseidon: 1\ntree: old\ninterface: { inputs: { home: uuv.Point } }\nroot: { type: PlatformReady }\n")
add_test(NAME poseidon_core_names_the_position_types COMMAND poseidon-core ${library}/old.yaml old.csv)
set_tests_properties(poseidon_core_names_the_position_types PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins" PASS_REGULAR_EXPRESSION
  "'uuv.Point' is not: .*marine.GeoPosition2D, marine.Level, marine.LocalCircle, marine.LocalPosition2D")

set(api ${CMAKE_CURRENT_BINARY_DIR}/api)
set(zenoh "scouting: { multicast: { enabled: false } }")
file(WRITE ${api}/core.json5
  "{ mode: 'router', ${zenoh}, listen: { endpoints: ['tcp/127.0.0.1:17447'] } }\n")
file(WRITE ${api}/client.json5
  "{ mode: 'client', ${zenoh}, connect: { endpoints: ['tcp/127.0.0.1:17447'] } }\n")

string(ASCII 228 umlaut)
file(WRITE ${api}/latin1.yaml
  "core: { id: 0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41, name: sp${umlaut}htrupp }\n")
add_test(NAME poseidon_core_refuses_a_name_no_client_can_read COMMAND sh -c
  "timeout 10 $<TARGET_FILE:poseidon-core> ${api}/latin1.yaml 2>&1; echo exit $?")
set_tests_properties(poseidon_core_refuses_a_name_no_client_can_read PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins"
  PASS_REGULAR_EXPRESSION "the Core's name must be UTF-8 text of 1 to 64 bytes.*exit 1")

file(WRITE ${api}/trees/hop.yaml
  "poseidon: 1\ntree: hop\nroot: { type: Sequence, children: [{ type: LocalMoveToWaypoint, ports: { target: { north: 2, east: 0 }, level: { depth: 0 } } }] }\n")
file(WRITE ${api}/fallback.yaml
  "poseidon: 1\ntree: away\nroot: { type: LocalMoveToWaypoint, ports: { target: { north: 500, east: 0 }, level: { depth: 0 } } }\n")
set(named "id: 0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41, name: auv1, fallback: fallback.yaml")
set(principals "trust_names: true\nprincipals: [{ name: station-1, role: operator, number: 1 }, { name: station-2, role: operator, number: 2 }, { name: station-3, role: operator, number: 3 }, { name: lead, role: supervisor, number: 4 }, { name: saver, role: observer, act: [library/save] }]\nsuccession: [station-2]\n")
file(WRITE ${api}/authority.yaml "lease_seconds: 600\n${principals}")
file(WRITE ${api}/brief_authority.yaml "lease_seconds: 3\n${principals}")
file(WRITE ${api}/agent_authority.yaml "trust_names: true\nlease_seconds: 3\nalone_after_seconds: 4\nprincipals: [{ name: station-1, role: operator }, { name: agent, role: observer, act: [library/save], act_alone: [execution/start, tree/edit] }]\n")

set(laser "links: { rf: { type: laser } }\n")
file(WRITE ${api}/stateless.yaml "core: { ${named}, number: 1 }\n${laser}")
file(MAKE_DIRECTORY ${api}/links_state)
set(counted "${named}, state: links_state")
file(WRITE ${api}/unnumbered.yaml "core: { ${counted} }\n${laser}")
file(WRITE ${api}/number_255.yaml "core: { ${counted}, number: 255 }\n${laser}")
file(WRITE ${api}/laser.yaml "core: { ${counted}, number: 254 }\n${laser}")
file(WRITE ${api}/some_numbers.yaml
  "trust_names: true\nprincipals: [{ name: station-1, role: operator, number: 1 }, { name: station-2, role: operator }, { name: lead, role: supervisor }, { name: screen, role: observer }]\n")
file(WRITE ${api}/unnumbered_operators.yaml
  "core: { ${counted}, number: 1, authority: some_numbers.yaml }\n${laser}")
file(WRITE ${api}/unlinked_operators.yaml "core: { ${named}, authority: some_numbers.yaml }\n")
set(refused unnumbered_operators stateless unnumbered number_255 laser)
set(why "Without one: 'lead', 'station-2'\n" "need the core setting 'state'" "need the core setting 'number'" "need the core setting 'number'" "link 'rf': needs a 'type'")
foreach(file words IN ZIP_LISTS refused why)
  add_test(NAME poseidon_core_refuses_links_${file} COMMAND poseidon-core ${api}/${file}.yaml)
  set_tests_properties(poseidon_core_refuses_links_${file} PROPERTIES
    RESOURCE_LOCK api_port PASS_REGULAR_EXPRESSION "${words}"
    ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins;ZENOH_CONFIG=${api}/core.json5")
endforeach()
set_tests_properties(poseidon_core_refuses_links_laser PROPERTIES
  FAIL_REGULAR_EXPRESSION "does nothing without")
file(WRITE ${api}/unlinked.yaml "core: { ${named}, number: 999 }\n")
add_test(NAME poseidon_core_names_a_number_without_links COMMAND sh -c
  "timeout 3 $<TARGET_FILE:poseidon-core> ${api}/unlinked.yaml 2>&1; echo exit $?")
set_tests_properties(poseidon_core_names_a_number_without_links PROPERTIES RESOURCE_LOCK api_port
  PASS_REGULAR_EXPRESSION "'number' does nothing without 'links'\n.*serving.*exit 124"
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins;ZENOH_CONFIG=${api}/core.json5")
add_test(NAME poseidon_core_needs_no_numbers_of_operators_without_links COMMAND sh -c
  "timeout 3 $<TARGET_FILE:poseidon-core> ${api}/unlinked_operators.yaml 2>&1; echo exit $?")
set_tests_properties(poseidon_core_needs_no_numbers_of_operators_without_links PROPERTIES
  RESOURCE_LOCK api_port PASS_REGULAR_EXPRESSION "serving.*exit 124"
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins;ZENOH_CONFIG=${api}/core.json5")
add_test(NAME poseidon_core_leaves_links_closed_in_a_headless_flight
  COMMAND poseidon-core ${api}/trees/hop.yaml closed.csv ${api}/unnumbered.yaml)
set_tests_properties(poseidon_core_leaves_links_closed_in_a_headless_flight PROPERTIES
  PASS_REGULAR_EXPRESSION "stay closed.*mission succeeded"
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins")

add_library(team_plugin MODULE tests/team_plugin.cpp)
target_link_libraries(team_plugin PRIVATE Poseidon::forge)
set_target_properties(team_plugin PROPERTIES
  LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/team_plugin)
function(two_robots folder link ports more)
  foreach(robot 1 2)
    math(EXPR other "3 - ${robot}")
    math(EXPR level "9 - 2 * ${robot}")
    set(settings "medium: ${folder}/rf")
    if(link STREQUAL "zenoh")
      set(settings "listen: ['tcp/127.0.0.1:${ports}1${robot}'], connect: ['tcp/127.0.0.1:${ports}1${other}']")
    endif()
    string(CONFIGURE "${more}" io)
    file(WRITE ${folder}/${robot}.yaml
      "core: { id: 0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c4${robot}, name: auv${robot}, number: ${robot}, authority: authority.yaml, state: state${robot} }\nlinks: { rf: { type: ${link}, ${settings}, every: 0.1 } }\n${io}\n")
    file(WRITE ${folder}/${robot}.json5
      "{ mode: 'router', ${zenoh}, listen: { endpoints: ['tcp/127.0.0.1:${ports}0${robot}'] } }\n")
    file(WRITE ${folder}/client${robot}.json5
      "{ mode: 'client', ${zenoh}, connect: { endpoints: ['tcp/127.0.0.1:${ports}0${robot}'] } }\n")
  endforeach()
  file(COPY ${api}/authority.yaml DESTINATION ${folder})
endfunction()

set(lost_ports_sim 174)
set(slice_ports_sim 175)
set(lost_ports_zenoh 176)
set(slice_ports_zenoh 177)
foreach(link sim zenoh)
  set(lost ${CMAKE_CURRENT_BINARY_DIR}/lost_${link})
  two_robots(${lost} ${link} ${lost_ports_${link}} "sim: {}")
  set(sound "sound: { type: sim, medium: ${lost}/sound, every: 0.1, frame: 32 }")
  file(READ ${lost}/2.yaml second)
  string(REPLACE "links: {" "links: { ${sound}," second "${second}")
  file(WRITE ${lost}/2.yaml "${second}")
  file(WRITE ${lost}/3.yaml
    "core: { id: 0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c43, name: auv3, number: 3, state: state3 }\nlinks: { ${sound} }\nsim: {}\n")
  file(WRITE ${lost}/3.json5
    "{ mode: 'router', ${zenoh}, listen: { endpoints: ['tcp/127.0.0.1:${lost_ports_${link}}03'] } }\n")
  add_test(NAME poseidon_core_loses_a_${link}_link_and_has_it_back
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/links_test.sh $<TARGET_FILE:poseidon-core> ${lost})
  set_tests_properties(poseidon_core_loses_a_${link}_link_and_has_it_back PROPERTIES TIMEOUT 60
    ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins")

  set(slice ${CMAKE_CURRENT_BINARY_DIR}/slice_${link})
  two_robots(${slice} ${link} ${slice_ports_${link}} "tank: { level: @level@.0 }")
  file(READ ${slice}/1.yaml first)
  string(REPLACE "core: {" "core: { fallback: fallback.yaml," first "${first}")
  file(WRITE ${slice}/1.yaml "${first}")
  file(WRITE ${slice}/surface.yaml
    "poseidon: 1\ntree: surface\nroot: { type: Follow, ports: { level: 3 } }\n")
  file(WRITE ${slice}/lurk.yaml
    "poseidon: 1\ntree: lurk\nroot: { type: StaySilent, ports: { at_most: 60 } }\n")
  add_custom_target(team_${link} ALL COMMAND ${CMAKE_COMMAND} -E copy_if_different
    $<TARGET_FILE:team_plugin> $<TARGET_FILE:poseidon_${link}> $<TARGET_FILE:poseidon_standard>
    ${slice}/plugins)
  file(MAKE_DIRECTORY ${slice}/plugins)
  file(WRITE ${slice}/trees/scout.yaml
    "poseidon: 1\ntree: scout\nrole: scout\nroot: { type: Follow, ports: { level: 1 } }\n")
  foreach(mission hush flop)
    set(seconds_hush 600)
    set(seconds_flop 1)
    file(WRITE ${slice}/trees/${mission}.yaml
      "poseidon: 1\ntree: ${mission}\nroot: { type: Parallel, children: [{ type: StaySilent, ports: { at_most: 60 } }, { type: Timeout, ports: { seconds: ${seconds_${mission}} }, children: [{ type: Follow, ports: { level: 1 } }] }] }\n")
  endforeach()
  file(WRITE ${slice}/trees/chase.yaml
    "poseidon: 1\ntree: chase\nroot: { type: Parallel, children: [{ type: RollCall }, { type: Fallback, ports: { memory: false }, children: [{ type: Follow, ports: { level: $peer.scout.example.level } }, { type: Follow, ports: { level: 2 } }] }] }\n")
  file(WRITE ${slice}/trees/follow.yaml
    "poseidon: 1\ntree: follow\nroot: { type: Follow, ports: { level: $peer.scout.example.level } }\n")
  file(WRITE ${slice}/trees/shadow.yaml
    "poseidon: 1\ntree: shadow\nroot: { type: Parallel, children: [{ type: StaySilent, ports: { at_most: 60 } }, { type: Fallback, ports: { memory: false }, children: [{ type: Follow, ports: { level: $peer.scout.example.level } }, { type: Follow, ports: { level: 2 } }] }] }\n")
  add_test(NAME poseidon_core_reads_another_robots_key_by_its_role_over_${link}
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/team_test.sh $<TARGET_FILE:poseidon-core>
    $<TARGET_FILE:poseidon> ${slice})
  set_tests_properties(poseidon_core_reads_another_robots_key_by_its_role_over_${link} PROPERTIES
    TIMEOUT 60 ENVIRONMENT
    "POSEIDON_PLUGINS=${slice}/plugins;POSEIDON_TREES=${slice}/trees;POSEIDON_AS=station-1")
endforeach()

set(contact ${CMAKE_CURRENT_BINARY_DIR}/contact)
add_library(contact_plugin MODULE tests/contact_plugin.cpp)
target_link_libraries(contact_plugin PRIVATE Poseidon::marine)
set_target_properties(contact_plugin PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${contact}/plugins)
add_custom_target(contact_sim ALL COMMAND ${CMAKE_COMMAND} -E copy_if_different
  $<TARGET_FILE:poseidon_sim> ${contact}/plugins DEPENDS poseidon_sim contact_plugin)
two_robots(${contact} sim 179 "")
file(APPEND ${contact}/1.yaml
  "sim: { geo_origin: { latitude: 60, longitude: 5 }, detector_range: 50, target: { center: { latitude: 60.0002, longitude: 5 }, speed: 0 } }\n")
file(APPEND ${contact}/2.yaml "blind: {}\n")
file(WRITE ${contact}/trees/scout.yaml
  "poseidon: 1\ntree: scout\nrole: scout\nroot: { type: Lookout, ports: { contact: $detector.contact } }\n")
file(WRITE ${contact}/trees/chase.yaml
  "poseidon: 1\ntree: chase\nroot: { type: Lookout, ports: { contact: $peer.scout.detector.contact } }\n")
add_test(NAME poseidon_core_without_a_detector_reads_a_scouts_contact
  COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/contact_test.sh $<TARGET_FILE:poseidon-core>
  $<TARGET_FILE:poseidon> ${contact})
set_tests_properties(poseidon_core_without_a_detector_reads_a_scouts_contact PROPERTIES
  TIMEOUT 60 ENVIRONMENT
  "POSEIDON_PLUGINS=${contact}/plugins;POSEIDON_TREES=${contact}/trees;POSEIDON_AS=station-1")

set(crossed ${CMAKE_CURRENT_BINARY_DIR}/crossed)
foreach(medium rf sound far)
  set(${medium} "${medium}: { type: sim, medium: ${crossed}/${medium}, every: 0.1")
endforeach()
set(links_1 "${rf}, loss: 1 }, ${sound} }")
set(links_2 "${rf} }, ${sound}, loss: 1 }, ${far} }")
set(links_3 "${far} }")
foreach(robot 1 2 3)
  file(WRITE ${crossed}/${robot}.yaml
    "core: { id: 0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c4${robot}, name: auv${robot}, number: ${robot}, state: state${robot} }\nlinks: { ${links_${robot}} }\nsim: {}\n")
  file(WRITE ${crossed}/${robot}.json5
    "{ mode: 'router', ${zenoh}, listen: { endpoints: ['tcp/127.0.0.1:1780${robot}'] } }\n")
endforeach()
add_test(NAME poseidon_core_reaches_a_robot_over_one_link_each_way
  COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/crossed_test.sh $<TARGET_FILE:poseidon-core> ${crossed})
set_tests_properties(poseidon_core_reaches_a_robot_over_one_link_each_way PROPERTIES TIMEOUT 60
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins")

set(alone ${CMAKE_CURRENT_BINARY_DIR}/alone)
file(WRITE ${alone}/alone.yaml "poseidon: 1\ntree: alone\nroot: { type: RollCall }\n")
file(WRITE ${alone}/alone_platform.yaml "core: { max_seconds: 1 }\ntank: { level: 1.0 }\n")
file(WRITE ${alone}/team_platform.yaml "tank: { level: 1.0 }\nteam: {}\n")
file(WRITE ${alone}/sim_platform.yaml "sim: {}\n")
add_test(NAME poseidon_core_has_no_peers_in_a_headless_flight
  COMMAND poseidon-core ${alone}/alone.yaml alone.csv ${alone}/alone_platform.yaml)
set_tests_properties(poseidon_core_has_no_peers_in_a_headless_flight PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${CMAKE_CURRENT_BINARY_DIR}/team_plugin"
  PASS_REGULAR_EXPRESSION "peers:\n.*time limit" FAIL_REGULAR_EXPRESSION "has no value|io team")
add_test(NAME poseidon_core_gives_up_waiting_for_a_crew
  COMMAND poseidon-core ${PROJECT_SOURCE_DIR}/plugins/example/crew.yaml crew.csv
  ${alone}/sim_platform.yaml)
set_tests_properties(poseidon_core_gives_up_waiting_for_a_crew PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins"
  PASS_REGULAR_EXPRESSION "mission failed after 60 s" FAIL_REGULAR_EXPRESSION "has no value")
add_test(NAME poseidon_core_refuses_settings_for_the_team
  COMMAND poseidon-core ${alone}/alone.yaml refused.csv ${alone}/team_platform.yaml)
set_tests_properties(poseidon_core_refuses_settings_for_the_team PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${CMAKE_CURRENT_BINARY_DIR}/team_plugin"
  PASS_REGULAR_EXPRESSION "'team' in the platform file is no Io to choose or set")

set(hung ${CMAKE_CURRENT_BINARY_DIR}/hung)
add_library(hung_plugin MODULE tests/hung_plugin.cpp)
target_link_libraries(hung_plugin PRIVATE Poseidon::forge)
set_target_properties(hung_plugin PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${hung}/plugins)
file(WRITE ${hung}/trees/hang.yaml "poseidon: 1\ntree: hang\nroot: { type: Hang }\n")
file(WRITE ${hung}/trees/linger.yaml "poseidon: 1\ntree: linger\nroot: { type: Linger }\n")
file(WRITE ${hung}/trees/slow.yaml "poseidon: 1\ntree: slow\nroot: { type: Slow }\n")
file(WRITE ${hung}/trees/crawl.yaml
  "poseidon: 1\ntree: crawl\nroot: { type: Sequence, children: [{ type: Slow }] }\n")
file(WRITE ${hung}/trees/sneak.yaml "poseidon: 1\ntree: sneak\nroot: { type: Mislabelled }\n")
file(WRITE ${hung}/platform.yaml
  "core: { id: 0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41, name: auv1, authority: authority.yaml, watchdog_seconds: 2 }\n")
file(WRITE ${hung}/brief.yaml
  "core: { id: 0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41, name: auv1, authority: brief_authority.yaml }\n")
file(WRITE ${hung}/slow_start.yaml
  "core: { id: 0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41, name: auv1, authority: authority.yaml }\nLamp: { slow_start: true }\n")
file(MAKE_DIRECTORY ${hung}/kept)
file(WRITE ${hung}/keeps.yaml
  "core: { id: 0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41, name: auv1, authority: authority.yaml, state: kept }\n")
file(WRITE ${hung}/trees/awake.yaml "poseidon: 1\ntree: awake\nroot: { type: NeedsAwake }\n")
file(WRITE ${hung}/late.yaml
  "core: { id: 0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41, name: auv1, authority: authority.yaml, fallback: trees/awake.yaml, state: kept }\n")
file(WRITE ${hung}/trees/awake_and_tuned.yaml
  "poseidon: 1\ntree: awake_and_tuned\nroot: { type: Parallel, children: [{ type: NeedsAwake }, { type: NeedsAwake, ports: { awake: $example.tuned } }] }\n")
file(WRITE ${hung}/late_for_two.yaml
  "core: { id: 0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41, name: auv1, authority: authority.yaml, fallback: trees/awake_and_tuned.yaml, state: kept }\n")
file(COPY ${api}/core.json5 ${api}/authority.yaml ${api}/brief_authority.yaml
  DESTINATION ${hung})
add_test(NAME poseidon_core_ends_a_hung_flight COMMAND sh -c
  "$<TARGET_FILE:poseidon-core> ${hung}/trees/hang.yaml hung.csv ${hung}/platform.yaml; test $? -eq 134")
set_tests_properties(poseidon_core_ends_a_hung_flight PROPERTIES TIMEOUT 30
  ENVIRONMENT "POSEIDON_PLUGINS=${hung}/plugins")

set(interrupted "(echo '0 route fallback'; echo seen $(date +%s) $(cut -d. -f1 /proc/uptime) $(cat /proc/sys/kernel/random/boot_id)) > ${hung}/interrupted;")
file(WRITE ${hung}/unmakeable.yaml "poseidon: 1\ntree: unmakeable\nroot: { type: Unmakeable }\n")
file(WRITE ${hung}/loop.yaml
  "core: { id: 0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41, name: auv1, fallback: unmakeable.yaml, state: . }\n")
add_test(NAME poseidon_core_runs_out_of_restarts COMMAND sh -c
  "${interrupted} for n in 1 2 3; do $<TARGET_FILE:poseidon-core> ${hung}/loop.yaml; test $? -eq 134 || exit 1; done; timeout 3 $<TARGET_FILE:poseidon-core> ${hung}/loop.yaml; test $? -eq 124")
add_test(NAME poseidon_core_flies_uncounted_on_a_hung_disk COMMAND sh -c
  "${interrupted} rm -f ${hung}/saving.new; mkfifo ${hung}/saving.new; timeout -s KILL 6 $<TARGET_FILE:poseidon-core> ${hung}/loop.yaml; ended=$?; rm ${hung}/saving.new; test $ended -eq 134")
file(WRITE ${hung}/slow_to_make.yaml "poseidon: 1\ntree: slow_to_make\nroot: { type: SlowToMake }\n")
file(WRITE ${hung}/patient.yaml
  "core: { id: 0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41, name: auv1, fallback: slow_to_make.yaml, state: ., watchdog_seconds: 2 }\n")
add_test(NAME poseidon_core_makes_a_slow_fallback_tree_on_a_hung_disk COMMAND sh -c
  "${interrupted} rm -f ${hung}/saving.new; mkfifo ${hung}/saving.new; timeout -s KILL 5 $<TARGET_FILE:poseidon-core> ${hung}/patient.yaml; ended=$?; rm ${hung}/saving.new; test $ended -eq 124 -o $ended -eq 137")
set_tests_properties(poseidon_core_runs_out_of_restarts
  poseidon_core_flies_uncounted_on_a_hung_disk
  poseidon_core_makes_a_slow_fallback_tree_on_a_hung_disk
  PROPERTIES TIMEOUT 60 RESOURCE_LOCK api_port
  ENVIRONMENT "POSEIDON_PLUGINS=${hung}/plugins;POSEIDON_TREES=${hung}/trees;ZENOH_CONFIG=${hung}/core.json5")

file(WRITE ${hung}/unready.yaml
  "core: { id: 0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41, name: auv1, fallback: trees/sneak.yaml, state: . }\n")
file(WRITE ${hung}/bare.yaml
  "core: { id: 0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41, name: auv1, state: . }\n")
file(MAKE_DIRECTORY ${hung}/headless)
file(WRITE ${hung}/headless/late.yaml "core: { real_time: true, max_seconds: 1 }\n")
add_test(NAME poseidon_core_flies_headless_once_the_platform_reports COMMAND sh -c
  "rm -f awake; (sleep 1; touch awake) & $<TARGET_FILE:poseidon-core> ../trees/awake.yaml late.csv late.yaml 2>&1"
  WORKING_DIRECTORY ${hung}/headless)
set_tests_properties(poseidon_core_flies_headless_once_the_platform_reports PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${hung}/plugins"
  PASS_REGULAR_EXPRESSION "waits for 'example.awake', 10s at most.*time limit")

foreach(named unready bare)
  add_test(NAME poseidon_core_stays_idle_when_${named} COMMAND sh -c
    "${interrupted} timeout 3 $<TARGET_FILE:poseidon-core> ${hung}/${named}.yaml 2>&1; echo exit $?; head -n 1 ${hung}/interrupted")
  set_tests_properties(poseidon_core_stays_idle_when_${named} PROPERTIES RESOURCE_LOCK api_port
    ENVIRONMENT "POSEIDON_PLUGINS=${hung}/plugins;POSEIDON_TREES=${hung}/trees;ZENOH_CONFIG=${hung}/core.json5")
endforeach()
set_tests_properties(poseidon_core_stays_idle_when_unready PROPERTIES PASS_REGULAR_EXPRESSION
  "interrupted mission 'route': the fallback tree cannot be made: .* The Core stays idle.*serving.*exit 124\n4 route\n")
set_tests_properties(poseidon_core_stays_idle_when_bare PROPERTIES PASS_REGULAR_EXPRESSION
  "interrupted mission 'route': there is no fallback tree. The Core stays idle.*serving.*exit 124\n4 route\n")

set(twin ${CMAKE_CURRENT_BINARY_DIR}/twin)
add_library(twin_plugin MODULE tests/twin_plugin.cpp)
target_link_libraries(twin_plugin PRIVATE Poseidon::uuv)
set_target_properties(twin_plugin PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${twin}/plugins)
add_custom_target(twin_sim ALL COMMAND ${CMAKE_COMMAND} -E copy_if_different
  $<TARGET_FILE:poseidon_sim> ${twin}/plugins DEPENDS poseidon_sim twin_plugin)
file(WRITE ${twin}/ready.yaml "poseidon: 1\ntree: ready\nroot: { type: Ready }\n")
file(WRITE ${twin}/sim.yaml "sim: {}\n")
file(WRITE ${twin}/twin.yaml "twin: {}\ncore: { max_seconds: 60 }\n")
file(WRITE ${twin}/both.yaml "sim: {}\ntwin: {}\n")
file(WRITE ${twin}/none.yaml "core: { max_seconds: 60 }\n")
foreach(named sim twin both none)
  add_test(NAME poseidon_core_runs_the_io_named_${named}
    COMMAND poseidon-core ${twin}/ready.yaml ${named}.csv ${twin}/${named}.yaml)
  set_tests_properties(poseidon_core_runs_the_io_named_${named} PROPERTIES
    ENVIRONMENT "POSEIDON_PLUGINS=${twin}/plugins" PASS_REGULAR_EXPRESSION "mission succeeded")
endforeach()
set_tests_properties(poseidon_core_runs_the_io_named_both poseidon_core_runs_the_io_named_none
  PROPERTIES PASS_REGULAR_EXPRESSION "Io 'sim' and Io 'twin' both declare '[a-z.]+'.*in the platform file")
set_tests_properties(poseidon_core_runs_the_io_named_sim PROPERTIES
  PASS_REGULAR_EXPRESSION "io twin is loaded but does not run.*mission succeeded")
set_tests_properties(poseidon_core_runs_the_io_named_twin PROPERTIES
  PASS_REGULAR_EXPRESSION "io sim is loaded but does not run.*mission succeeded")

foreach(seconds .nan 0 -5)
  file(WRITE ${twin}/limit${seconds}.yaml "twin: {}\ncore: { max_seconds: ${seconds} }\n")
  add_test(NAME poseidon_core_refuses_a_time_limit_of_${seconds}
    COMMAND poseidon-core ${twin}/ready.yaml limit.csv ${twin}/limit${seconds}.yaml)
  set_tests_properties(poseidon_core_refuses_a_time_limit_of_${seconds} PROPERTIES
    ENVIRONMENT "POSEIDON_PLUGINS=${twin}/plugins"
    PASS_REGULAR_EXPRESSION "core setting 'max_seconds' must be above 0")
endforeach()

file(WRITE ${twin}/served.yaml
  "twin: {}\ncore: { id: 0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41, name: auv1, authority: nowhere.yaml, number: 999, state: nowhere, max_seconds: 60, restart: banana }\n")
add_test(NAME poseidon_core_names_the_settings_a_headless_flight_does_not_use
  COMMAND poseidon-core ${twin}/ready.yaml served.csv ${twin}/served.yaml)
set_tests_properties(poseidon_core_names_the_settings_a_headless_flight_does_not_use PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${twin}/plugins" PASS_REGULAR_EXPRESSION
  "do nothing in a headless flight: 'authority', 'id', 'name', 'number', 'state', 'restart'\n.*mission succeeded")
file(WRITE ${twin}/headless.yaml
  "twin: {}\ncore: { id: 0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41, name: auv1, authority: nowhere.yaml, track: [nav.where], real_time: true }\n")
add_test(NAME poseidon_core_names_the_settings_a_served_core_does_not_use
  COMMAND poseidon-core ${twin}/headless.yaml)
set_tests_properties(poseidon_core_names_the_settings_a_served_core_does_not_use PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${twin}/plugins" PASS_REGULAR_EXPRESSION
  "do nothing in a Core that serves the API: 'track', 'real_time'\n.*'authority' names no file")

set(beat ${CMAKE_CURRENT_BINARY_DIR}/beat)
add_library(beat_plugin MODULE tests/beat_plugin.cpp)
target_link_libraries(beat_plugin PRIVATE Poseidon::forge)
set_target_properties(beat_plugin PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${beat}/plugins)
file(WRITE ${beat}/listen.yaml "poseidon: 1\ntree: listen\nroot: { type: Listen }\n")
file(WRITE ${beat}/platform.yaml "device: {}\ncore: { real_time: true, track: [example.beat] }\n")
add_test(NAME poseidon_core_flies_in_real_time
  COMMAND poseidon-core ${beat}/listen.yaml beat.csv ${beat}/platform.yaml)
set_tests_properties(poseidon_core_flies_in_real_time PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${beat}/plugins"
  PASS_REGULAR_EXPRESSION "lamp on\n.*mission succeeded after [.0-9]+ s\n.*lamp off")

file(WRITE ${hung}/paced.yaml "core: { real_time: true, max_seconds: 2 }\n")
add_test(NAME poseidon_core_flies_slow_ticks
  COMMAND poseidon-core trees/slow.yaml slow.csv paced.yaml WORKING_DIRECTORY ${hung})
set_tests_properties(poseidon_core_flies_slow_ticks PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${hung}/plugins"
  PASS_REGULAR_EXPRESSION "mission failed after" FIXTURES_SETUP demo_track)
file(WRITE ${hung}/overrun.yaml "poseidon: 1\ntree: overrun\nroot: { type: Overrun }\n")
file(WRITE ${hung}/blink.yaml "poseidon: 1\ntree: blink\nroot: { type: Blink }\n")
file(WRITE ${hung}/handover.yaml "core: { real_time: true, fallback: blink.yaml }\n")
add_test(NAME poseidon_core_hands_over_in_a_tick_that_overran COMMAND sh -c
  "$<TARGET_FILE:poseidon-core> overrun.yaml overrun.csv handover.yaml >overrun.txt 2>&1; cat overrun.txt; test $(grep -c 'overran its period' overrun.txt) -eq 1 && grep -q '^[0-9.]*,fallback,1,Blink$' overrun.csv && ! grep -q mission overrun.csv"
  WORKING_DIRECTORY ${hung})
set_tests_properties(poseidon_core_hands_over_in_a_tick_that_overran PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${hung}/plugins")
add_executable(clock_tests tests/clock_test.cpp)
target_compile_definitions(clock_tests PRIVATE
  TRACK="${CMAKE_CURRENT_BINARY_DIR}/sighting.csv" SLOW_TRACK="${hung}/slow.csv")
target_link_libraries(clock_tests PRIVATE GTest::gtest_main)
gtest_discover_tests(clock_tests PROPERTIES FIXTURES_REQUIRED demo_track)

file(WRITE ${twin}/untracked.yaml "sim: {}\ncore: { track: [nav.where] }\n")
file(WRITE ${twin}/unplottable.yaml "twin: {}\ncore: { track: [nav.speed, twin.label] }\n")
foreach(named untracked unplottable)
  add_test(NAME poseidon_core_refuses_the_track_key_${named}
    COMMAND poseidon-core ${twin}/ready.yaml ${named}.csv ${twin}/${named}.yaml)
  set_tests_properties(poseidon_core_refuses_the_track_key_${named} PROPERTIES
    ENVIRONMENT "POSEIDON_PLUGINS=${twin}/plugins")
endforeach()
set_tests_properties(poseidon_core_refuses_the_track_key_untracked PROPERTIES
  PASS_REGULAR_EXPRESSION "core setting 'track': no Io declares telemetry key 'nav.where'")
set_tests_properties(poseidon_core_refuses_the_track_key_unplottable PROPERTIES
  PASS_REGULAR_EXPRESSION "core setting 'track': 'twin.label' is a string, not a number")
file(WRITE ${twin}/once.yaml "twin: {}\ncore: { track: [twin.contact] }\n")
add_test(NAME poseidon_core_tracks_a_contact_without_a_course COMMAND sh -c
  "$<TARGET_FILE:poseidon-core> ${twin}/ready.yaml once.csv ${twin}/once.yaml && cat once.csv")
set_tests_properties(poseidon_core_tracks_a_contact_without_a_course PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${twin}/plugins" PASS_REGULAR_EXPRESSION
  "longitude,twin.contact.course,twin.contact.speed,tree,node,behavior\n[0-9.]+,7,[0-9.]+,[0-9.]+,,,,,\n")
add_test(NAME poseidon_core_leaves_no_file_of_a_refused_track COMMAND sh -c
  "$<TARGET_FILE:poseidon-core> ${twin}/ready.yaml none.csv ${twin}/untracked.yaml; test $? -eq 1 && test ! -e none.csv && test ! -e none.csv.yaml")
set_tests_properties(poseidon_core_leaves_no_file_of_a_refused_track PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${twin}/plugins")
file(WRITE ${twin}/refused_watchdog_seconds.yaml "twin: {}\ncore: { watchdog_seconds: 0 }\n")
file(WRITE ${twin}/refused_max_seconds.yaml "twin: {}\ncore: { max_seconds: 0 }\n")
file(WRITE ${twin}/refused_fallback.yaml "twin: {}\ncore: { fallback: nowhere.yaml }\n")
file(WRITE ${twin}/refused_io.yaml "sim: { depth: -1 }\n")
foreach(named watchdog_seconds max_seconds fallback io)
  add_test(NAME poseidon_core_keeps_the_last_track_when_it_refuses_${named} COMMAND sh -c
    "echo old >kept_${named}.csv; echo old >kept_${named}.csv.yaml; $<TARGET_FILE:poseidon-core> ${twin}/ready.yaml kept_${named}.csv ${twin}/refused_${named}.yaml; test $? -eq 1 && test \"$(cat kept_${named}.csv kept_${named}.csv.yaml)\" = \"$(printf 'old\\nold')\"")
  set_tests_properties(poseidon_core_keeps_the_last_track_when_it_refuses_${named} PROPERTIES
    ENVIRONMENT "POSEIDON_PLUGINS=${twin}/plugins")
endforeach()

add_test(NAME poseidon_core_refuses_a_track_it_cannot_write
  COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/unwritable_track_test.sh $<TARGET_FILE:poseidon-core>
    ${sighting}/mission.yaml ${sighting}/platform.yaml)
set_tests_properties(poseidon_core_refuses_a_track_it_cannot_write PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins")

add_test(NAME poseidon_core_names_what_no_io_provides COMMAND poseidon-core)
set_tests_properties(poseidon_core_names_what_no_io_provides PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=$<TARGET_FILE_DIR:poseidon_behaviors>" PASS_REGULAR_EXPRESSION
  "warning: no Io declares 'nav.position': LocalMoveToWaypoint.position, LocalDrift.position, LocalLoiter.position")

set(demo ${PROJECT_SOURCE_DIR}/demo)
if(NOT EXISTS ${demo})
  return()
endif()

add_test(NAME poseidon_core_flies_the_demo
  COMMAND poseidon-core ${demo}/mission.yaml track.csv ${demo}/platform.yaml)
add_test(NAME poseidon_core_refuses_a_bad_mission
  COMMAND poseidon-core ${demo}/platform.yaml track.csv)
add_test(NAME poseidon_core_flies_the_demo_home
  COMMAND poseidon-core ${demo}/mission.yaml fault.csv ${demo}/fault.yaml)
add_test(NAME poseidon_core_flies_with_arguments
  COMMAND poseidon-core ${demo}/trees/loiter_for.yaml loiter.csv ${demo}/platform.yaml
  "center={north: 30}" "level={depth: 3}" radius=~ seconds=20)
set_tests_properties(poseidon_core_flies_with_arguments PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins"
  PASS_REGULAR_EXPRESSION "mission succeeded after 20")
function(refuses_argument name word why)
  add_test(NAME poseidon_core_refuses_${name}_argument
    COMMAND poseidon-core ${demo}/trees/loiter_for.yaml loiter.csv ${demo}/platform.yaml
    seconds=3 ${word})
  set_tests_properties(poseidon_core_refuses_${name}_argument PROPERTIES
    ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins"
    PASS_REGULAR_EXPRESSION "${why}")
endfunction()
refuses_argument(a_missing center=~ "input 'center' is required.*give each input its value")
refuses_argument(a_key_as_an "center=$nav.position" "input 'center' takes a value at a start, not a key. Write a string")
refuses_argument(a_second seconds=4 "input 'seconds' is given twice")
refuses_argument(a_second_after_an_empty "center=~;center={north: 30}" "input 'center' is given twice")
refuses_argument(an_empty_unknown "bogus=~;center={north: 30};level={depth: 3}" "no input 'bogus'")
set_tests_properties(poseidon_core_refuses_an_empty_unknown_argument PROPERTIES
  FAIL_REGULAR_EXPRESSION "give each input its value")
refuses_argument(a_nameless center "'center' is no argument: input=value")
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/role/pause.yaml
  "poseidon: 1\ntree: pause\ninterface: { inputs: { seconds: { type: float, default: 1 } } }\nroot: { type: ForceSuccess, children: [{ type: Timeout, ports: { seconds: $seconds }, children: [{ type: StaySilent, ports: { at_most: 60 } }] }] }\n")
add_test(NAME poseidon_core_flies_with_arguments_and_no_platform_file
  COMMAND poseidon-core role/pause.yaml pause.csv seconds=20)
set_tests_properties(poseidon_core_flies_with_arguments_and_no_platform_file PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins"
  PASS_REGULAR_EXPRESSION "mission succeeded after 20")
add_test(NAME poseidon_core_refuses_a_fourth_file
  COMMAND poseidon-core ${demo}/trees/loiter_for.yaml loiter.csv ${demo}/platform.yaml more.yaml)
set_tests_properties(poseidon_core_refuses_a_fourth_file PROPERTIES
  PASS_REGULAR_EXPRESSION "usage: poseidon-core")
add_test(NAME poseidon_core_refuses_arguments_without_a_track
  COMMAND poseidon-core ${demo}/trees/loiter_for.yaml seconds=20)
set_tests_properties(poseidon_core_refuses_arguments_without_a_track PROPERTIES
  PASS_REGULAR_EXPRESSION "usage: poseidon-core")
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/role/lacking.yaml
  "core: { fallback: ${demo}/trees/loiter_for.yaml }\n")
add_test(NAME poseidon_core_refuses_a_fallback_tree_that_lacks_a_value
  COMMAND poseidon-core ${demo}/mission.yaml lacking.csv role/lacking.yaml)
set_tests_properties(poseidon_core_refuses_a_fallback_tree_that_lacks_a_value PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins;POSEIDON_TREES=${demo}/trees"
  PASS_REGULAR_EXPRESSION "input 'center' is required.*nothing gives the fallback tree values")
set_tests_properties(poseidon_core_flies_the_demo poseidon_core_refuses_a_bad_mission
  poseidon_core_flies_the_demo_home PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins;POSEIDON_TREES=${demo}/trees")
set_tests_properties(poseidon_core_flies_the_demo poseidon_core_flies_the_demo_home PROPERTIES
  PASS_REGULAR_EXPRESSION "mission succeeded" FIXTURES_SETUP demo_track)
set_tests_properties(poseidon_core_refuses_a_bad_mission PROPERTIES
  PASS_REGULAR_EXPRESSION "has no 'root'")
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/role/fallback.yaml
  "poseidon: 1\ntree: home\nrole: homing\nroot: { type: PlatformReady }\n")
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/role/platform.yaml "core: { fallback: fallback.yaml }\n")
add_test(NAME poseidon_core_refuses_a_fallback_tree_with_a_role
  COMMAND poseidon-core ${demo}/mission.yaml role.csv role/platform.yaml)
set_tests_properties(poseidon_core_refuses_a_fallback_tree_with_a_role PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins;POSEIDON_TREES=${demo}/trees"
  PASS_REGULAR_EXPRESSION "role/fallback.yaml: the fallback tree has a 'role'")

file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/torpedo-platform.yaml
  "sim: { current: [-0.1, 0.25], min_speed: 0.7, yaw_rate: 0.0873, rise_rate: 0.15 }\n")
add_test(NAME poseidon_core_flies_a_torpedo
  COMMAND poseidon-core ${demo}/mission.yaml torpedo.csv torpedo-platform.yaml)
set_tests_properties(poseidon_core_flies_a_torpedo PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins;POSEIDON_TREES=${demo}/trees"
  PASS_REGULAR_EXPRESSION "mission succeeded")

add_test(NAME poseidon_core_finds_and_tags_a_target
  COMMAND poseidon-core ${demo}/tag.yaml tag.csv ${demo}/tag-platform.yaml)
set_tests_properties(poseidon_core_finds_and_tags_a_target PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins;POSEIDON_TREES=${demo}/trees"
  PASS_REGULAR_EXPRESSION "mission succeeded.*output tagged={id: 1, position: "
  FAIL_REGULAR_EXPRESSION "fault at")

set(scout_and_tag ${CMAKE_CURRENT_BINARY_DIR}/scout_and_tag)
add_test(NAME poseidon_core_scouts_find_a_target_and_a_chaser_tags_it
  COMMAND ${demo}/scout-and-tag/fly.sh ${scout_and_tag} 18101)
set_tests_properties(poseidon_core_scouts_find_a_target_and_a_chaser_tags_it PROPERTIES
  TIMEOUT 300 COST 300 FIXTURES_SETUP scout_and_tag FAIL_REGULAR_EXPRESSION "fault at node"
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins"
  ENVIRONMENT_MODIFICATION
  "PATH=path_list_prepend:$<TARGET_FILE_DIR:poseidon-core>;PATH=path_list_prepend:$<TARGET_FILE_DIR:poseidon>")
add_executable(scout_and_tag_tests tests/scout_and_tag_test.cpp)
target_compile_definitions(scout_and_tag_tests PRIVATE TRACKS="${scout_and_tag}/")
target_link_libraries(scout_and_tag_tests PRIVATE Poseidon::marine GTest::gtest_main)
gtest_discover_tests(scout_and_tag_tests PROPERTIES FIXTURES_REQUIRED scout_and_tag)

add_test(NAME poseidon_core_flies_a_surface_vehicle
  COMMAND poseidon-core ${demo}/surface.yaml surface.csv ${demo}/surface-platform.yaml)
set_tests_properties(poseidon_core_flies_a_surface_vehicle PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins;POSEIDON_TREES=${demo}/trees"
  PASS_REGULAR_EXPRESSION "plugins from [^\n]*/surface, named by the platform file\n.*mission succeeded"
  FIXTURES_SETUP demo_track)
add_test(NAME poseidon_core_refuses_a_mission_without_a_depth
  COMMAND poseidon-core ${demo}/surface.yaml refused.csv ${demo}/platform.yaml)
set_tests_properties(poseidon_core_refuses_a_mission_without_a_depth PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins;POSEIDON_TREES=${demo}/trees"
  PASS_REGULAR_EXPRESSION
  "plugins from [^\n]*/plugins\n.*LocalMoveToWaypoint.: port 'level' is required.*LocalDrift.: port 'level' is required.*LocalLoiter.: port 'level' is required")

add_test(NAME poseidon_core_takes_the_surface_configuration
  COMMAND poseidon-core ${demo}/surface.yaml shipped.csv
  ${PROJECT_SOURCE_DIR}/deploy/config/surface.yaml)
set_tests_properties(poseidon_core_takes_the_surface_configuration PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins/;POSEIDON_TREES=${demo}/trees"
  PASS_REGULAR_EXPRESSION "mission succeeded")

set(folders ${CMAKE_CURRENT_BINARY_DIR}/folders)
file(WRITE ${folders}/missing.yaml "core: { plugins: nowhere }\n")
file(WRITE ${folders}/path.yaml "core: { plugins: ../surface }\n")
file(WRITE ${folders}/misspelt.yaml "core: { plugin: surface }\n")
file(WRITE ${folders}/parent.yaml "core: { plugins: .. }\n")
file(WRITE ${folders}/cut.yaml "core: { plugins: \"..\\0\" }\n")
foreach(named missing path misspelt parent cut)
  add_test(NAME poseidon_core_refuses_the_plugin_folder_${named}
    COMMAND poseidon-core ${demo}/surface.yaml refused.csv ${folders}/${named}.yaml)
  set_tests_properties(poseidon_core_refuses_the_plugin_folder_${named} PROPERTIES
    ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins")
endforeach()
set_tests_properties(poseidon_core_refuses_the_plugin_folder_missing PROPERTIES
  PASS_REGULAR_EXPRESSION "plugin refused: [^\n]*/nowhere: No such file or directory")
set_tests_properties(poseidon_core_refuses_the_plugin_folder_path
  poseidon_core_refuses_the_plugin_folder_parent poseidon_core_refuses_the_plugin_folder_cut
  PROPERTIES PASS_REGULAR_EXPRESSION
  "core setting 'plugins' must be the name of a folder, not a path: '\\.\\.")
set_tests_properties(poseidon_core_refuses_the_plugin_folder_misspelt PROPERTIES
  PASS_REGULAR_EXPRESSION "unknown core setting 'plugin'")

file(COPY ${demo}/mission.yaml ${demo}/platform.yaml DESTINATION ${library})
file(MAKE_DIRECTORY ${library}/folder.yaml)
file(WRITE ${library}/second.yaml "poseidon: 1\ntree: demo\nroot: { type: Sequence }\n")
file(WRITE ${library}/sequence.yaml "poseidon: 1\ntree: Sequence\nroot: { type: Sequence }\n")
add_test(NAME poseidon_core_lists_the_library COMMAND poseidon-core)
set_tests_properties(poseidon_core_lists_the_library PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=$<TARGET_FILE_DIR:poseidon_standard>;POSEIDON_TREES=${library}"
  PASS_REGULAR_EXPRESSION
  "refused: [^\n]*folder.yaml.*refused: [^\n]*platform.yaml.*/second.yaml: a second 'demo'. The one in mission.yaml is used\n.*refused: [^\n]*node type.*mission demo")
add_test(NAME poseidon_core_keeps_the_mission_file COMMAND poseidon-core ${library}/mission.yaml
  ${library}/mission.yaml)
add_test(NAME poseidon_core_keeps_the_platform_file COMMAND poseidon-core ${library}/mission.yaml
  ${library}/platform ${library}/platform.yaml)
set_tests_properties(poseidon_core_keeps_the_mission_file poseidon_core_keeps_the_platform_file
  PROPERTIES ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins"
  PASS_REGULAR_EXPRESSION "would overwrite")

add_executable(demo_tests tests/demo_test.cpp)
target_compile_definitions(demo_tests PRIVATE
  TRACK="${CMAKE_CURRENT_BINARY_DIR}/track.csv" FAULT_TRACK="${CMAKE_CURRENT_BINARY_DIR}/fault.csv"
  SURFACE_TRACK="${CMAKE_CURRENT_BINARY_DIR}/surface.csv"
  SIGHTING_TRACK="${CMAKE_CURRENT_BINARY_DIR}/sighting.csv")
target_link_libraries(demo_tests PRIVATE Poseidon::marine Poseidon::core_yaml GTest::gtest_main)
gtest_discover_tests(demo_tests PROPERTIES FIXTURES_REQUIRED demo_track)

foreach(mission first keys guard home band try survey watch patrol until areas altitude quiet fence)
  add_test(NAME poseidon_core_flies_the_guides_${mission}
    COMMAND poseidon-core guide/${mission}.yaml ${CMAKE_CURRENT_BINARY_DIR}/guide_${mission}.csv
    platform.yaml WORKING_DIRECTORY ${demo})
  set_tests_properties(poseidon_core_flies_the_guides_${mission} PROPERTIES
    PASS_REGULAR_EXPRESSION "mission succeeded")
  list(APPEND guide_flights poseidon_core_flies_the_guides_${mission})
endforeach()
file(COPY ${demo}/guide/fence.yaml DESTINATION ${CMAKE_CURRENT_BINARY_DIR}/fence)
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/fence.yaml
  "poseidon: 1\ntree: narrow\nroot: { type: fence, ports: { area: { center: { north: 0, east: 0 }, radius: 20 } } }\n")
add_test(NAME poseidon_core_flies_the_guides_fence_as_a_subtree
  COMMAND poseidon-core ${CMAKE_CURRENT_BINARY_DIR}/fence.yaml
  ${CMAKE_CURRENT_BINARY_DIR}/guide_narrow.csv platform.yaml WORKING_DIRECTORY ${demo})
set_tests_properties(poseidon_core_flies_the_guides_fence_as_a_subtree PROPERTIES
  PASS_REGULAR_EXPRESSION "mission succeeded")
list(APPEND guide_flights poseidon_core_flies_the_guides_fence_as_a_subtree)
add_test(NAME poseidon_core_flies_the_guides_fallback
  COMMAND poseidon-core guide/home.yaml ${CMAKE_CURRENT_BINARY_DIR}/guide_slow.csv slow.yaml
  WORKING_DIRECTORY ${demo})
set_tests_properties(poseidon_core_flies_the_guides_fallback PROPERTIES
  PASS_REGULAR_EXPRESSION "past its time limit.*mission failed after 180[0-9.]* s: the mission ran past its time limit\n.*fallback succeeded")
list(APPEND guide_flights poseidon_core_flies_the_guides_fallback)
add_test(NAME poseidon_core_flies_the_guides_mission_alone
  COMMAND poseidon-core guide/alone.yaml ${CMAKE_CURRENT_BINARY_DIR}/guide_alone.csv fault.yaml
  WORKING_DIRECTORY ${demo})
set_tests_properties(poseidon_core_flies_the_guides_mission_alone PROPERTIES
  PASS_REGULAR_EXPRESSION "mission failed after [0-9.]+ s: node 2 .PlatformReady.\ntrack in")
list(APPEND guide_flights poseidon_core_flies_the_guides_mission_alone)
add_test(NAME poseidon_core_turns_the_guides_mission_for_home
  COMMAND poseidon-core guide/home.yaml ${CMAKE_CURRENT_BINARY_DIR}/guide_low.csv fault.yaml
  WORKING_DIRECTORY ${demo})
set_tests_properties(poseidon_core_turns_the_guides_mission_for_home PROPERTIES
  PASS_REGULAR_EXPRESSION "mission succeeded")
list(APPEND guide_flights poseidon_core_turns_the_guides_mission_for_home)
foreach(seconds 20 90)
  file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/takeover_${seconds}.yaml
    "sim: { battery_wh: 20, battery: 0.6, stop_at: ${seconds} }\ncore: { max_seconds: 1800, track: [nav.position, nav.depth, payload.active] }\n")
  add_test(NAME poseidon_core_ends_the_guides_mission_on_a_takeover_at_${seconds}
    COMMAND poseidon-core guide/home.yaml ${CMAKE_CURRENT_BINARY_DIR}/guide_takeover_${seconds}.csv
    ${CMAKE_CURRENT_BINARY_DIR}/takeover_${seconds}.yaml WORKING_DIRECTORY ${demo})
  set_tests_properties(poseidon_core_ends_the_guides_mission_on_a_takeover_at_${seconds} PROPERTIES
    PASS_REGULAR_EXPRESSION "mission failed after ${seconds}[ .]")
  list(APPEND guide_flights poseidon_core_ends_the_guides_mission_on_a_takeover_at_${seconds})
endforeach()
foreach(mission unread refused)
  add_test(NAME poseidon_core_answers_the_guides_${mission} COMMAND sh -c
    "$<TARGET_FILE:poseidon-core> guide/${mission}.yaml ${CMAKE_CURRENT_BINARY_DIR}/no.csv platform.yaml 2>&1 | sed -n '/is not valid/,$p' | diff guide/${mission}.txt -"
    WORKING_DIRECTORY ${demo})
  list(APPEND guide_refusals poseidon_core_answers_the_guides_${mission})
endforeach()
set_tests_properties(${guide_flights} PROPERTIES FIXTURES_SETUP guide_tracks)
set_tests_properties(${guide_flights} ${guide_refusals} PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins;POSEIDON_TREES=${demo}/trees")
set_tests_properties(poseidon_core_flies_the_guides_fence_as_a_subtree PROPERTIES ENVIRONMENT
  "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins;POSEIDON_TREES=${CMAKE_CURRENT_BINARY_DIR}/fence")
add_executable(guide_tests tests/guide_test.cpp)
target_compile_definitions(guide_tests PRIVATE TRACKS="${CMAKE_CURRENT_BINARY_DIR}/guide_")
target_link_libraries(guide_tests PRIVATE GTest::gtest_main)
gtest_discover_tests(guide_tests PROPERTIES FIXTURES_REQUIRED guide_tracks)

file(COPY ${demo}/trees/drift_for.yaml ${demo}/trees/loiter_for.yaml DESTINATION ${api}/trees)
file(COPY_FILE ${demo}/mission.yaml ${api}/trees/demo.yaml)
file(WRITE ${api}/trees/route.yaml
  "poseidon: 1\ntree: route\nrole: scout\nroot: { type: Sequence, children: [{ type: LocalMoveToWaypoint, ports: { target: { north: 10, east: 0 }, level: { depth: 0 }, speed: 2 } }, { type: LocalMoveToWaypoint, ports: { target: { north: 500, east: 0 }, level: { depth: 0 }, speed: 2 } }] }\n")
file(WRITE ${api}/trees/sink.yaml
  "poseidon: 1\ntree: sink\nroot: { type: PlatformReady, ports: { reserve: 1 } }\n")
file(READ ${api}/trees/route.yaml route)
string(REPLACE "tree: route" "tree: route-alone\nfallback: none" route "${route}")
file(WRITE ${api}/trees/route-alone.yaml "${route}")
file(WRITE ${api}/trees/sink-alone.yaml
  "poseidon: 1\ntree: sink-alone\nfallback: none\nroot: { type: PlatformReady, ports: { reserve: 1 } }\n")
file(WRITE ${api}/trees/broken.yaml "poseidon: 1\ntree: broken\nroot: { type: Nowhere }\n")
file(WRITE ${api}/platform.yaml "core: { ${named}, authority: authority.yaml }\n")
file(WRITE ${api}/proven.yaml "core: { ${named}, authority: proven_authority.yaml }\n")
file(WRITE ${api}/brief.yaml "core: { ${named}, authority: brief_authority.yaml }\n")
file(WRITE ${api}/agent.yaml "core: { ${named}, authority: agent_authority.yaml }\n")
file(WRITE ${api}/unlisted.yaml "core: { ${named} }\n")
file(MAKE_DIRECTORY ${api}/state)
file(WRITE ${api}/restart.yaml "core: { ${named}, authority: authority.yaml, state: state }\n")
file(WRITE ${api}/idle.yaml "core: { ${named}, authority: authority.yaml, state: state, restart: idle }\n")

add_executable(api_tests tests/api_test.cpp)
add_dependencies(api_tests hung_plugin)
target_compile_definitions(api_tests PRIVATE CORE="$<TARGET_FILE:poseidon-core>" API_DIR="${api}"
  PLUGINS="${PROJECT_BINARY_DIR}/plugins" HUNG_DIR="${hung}")
target_link_libraries(api_tests PRIVATE Poseidon::core_library Poseidon::triton_zenoh
  Poseidon::triton_proof   GTest::gtest_main)
gtest_discover_tests(api_tests PROPERTIES RESOURCE_LOCK api_port)
