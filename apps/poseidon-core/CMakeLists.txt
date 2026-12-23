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

# A flight past a target that lies still, 30 m up the leg and 10 m to the side. The vehicle sees it
# within 20 m, so the track has its contact for the middle of the flight.
set(sighting ${CMAKE_CURRENT_BINARY_DIR}/sighting)
file(WRITE ${sighting}/mission.yaml
  "poseidon: 1\ntree: pass\nroot: { type: LocalMoveToWaypoint, ports: { target: { north: 80, east: 0 }, depth: 0 } }\n")
file(WRITE ${sighting}/platform.yaml
  "core: { track: [nav.position, detector.contact] }\nsim: { geo_origin: { latitude: 60, longitude: 5 }, detector_range: 20, target: { center: { latitude: 60, longitude: 5 }, radius: 40, start: { north: 30, east: 10 }, speed: 0 } }\n")
add_test(NAME poseidon_core_flies_past_a_target
  COMMAND poseidon-core ${sighting}/mission.yaml sighting.csv ${sighting}/platform.yaml)
set_tests_properties(poseidon_core_flies_past_a_target PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins"
  PASS_REGULAR_EXPRESSION "mission succeeded" FIXTURES_SETUP demo_track)

# Without a `geo_origin` the simulator never reports the geo position it declares. The flight says so
# of that key alone, and still records the other.
file(WRITE ${sighting}/nowhere.yaml "core: { track: [nav.position, nav.geo_position] }\nsim: {}\n")
add_test(NAME poseidon_core_names_a_track_key_without_a_value COMMAND sh -c
  "$<TARGET_FILE:poseidon-core> ${sighting}/mission.yaml nowhere.csv ${sighting}/nowhere.yaml 2>&1 | grep '^warning: the track' && tail -n 1 nowhere.csv")
set_tests_properties(poseidon_core_names_a_track_key_without_a_value PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins" PASS_REGULAR_EXPRESSION
  "^warning: the track has nothing for 'nav.geo_position': it never had a value\n[0-9.]+,7[0-9.]+,[-0-9.e]+,,,mission,1,LocalMoveToWaypoint\n$")

# A tree library that is not there is refused.
set(library ${CMAKE_CURRENT_BINARY_DIR}/library)
add_test(NAME poseidon_core_refuses_a_missing_library COMMAND poseidon-core)
set_tests_properties(poseidon_core_refuses_a_missing_library PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=$<TARGET_FILE_DIR:poseidon_standard>;POSEIDON_TREES=${library}/none"
  PASS_REGULAR_EXPRESSION "POSEIDON_TREES is not a directory")

# A position was one type with its depth, uuv.Point. A file that says so is told the types there are.
file(WRITE ${library}/old.yaml
  "poseidon: 1\ntree: old\ninterface: { inputs: { home: uuv.Point } }\nroot: { type: PlatformReady }\n")
add_test(NAME poseidon_core_names_the_position_types COMMAND poseidon-core ${library}/old.yaml old.csv)
set_tests_properties(poseidon_core_names_the_position_types PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins" PASS_REGULAR_EXPRESSION
  "'uuv.Point' is not: .*marine.GeoPosition2D, marine.LocalPosition2D")

# Where the API is served, here and in api_tests: a local port with discovery off.
set(api ${CMAKE_CURRENT_BINARY_DIR}/api)
set(zenoh "scouting: { multicast: { enabled: false } }")
file(WRITE ${api}/core.json5
  "{ mode: 'router', ${zenoh}, listen: { endpoints: ['tcp/127.0.0.1:17447'] } }\n")
file(WRITE ${api}/client.json5
  "{ mode: 'client', ${zenoh}, connect: { endpoints: ['tcp/127.0.0.1:17447'] } }\n")

# A platform file saved as Latin-1: no client could read this Core's name, so it does not start.
string(ASCII 228 umlaut)
file(WRITE ${api}/latin1.yaml
  "core: { id: 0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41, name: sp${umlaut}htrupp }\n")
add_test(NAME poseidon_core_refuses_a_name_no_client_can_read COMMAND sh -c
  "timeout 10 $<TARGET_FILE:poseidon-core> ${api}/latin1.yaml 2>&1; echo exit $?")
set_tests_properties(poseidon_core_refuses_a_name_no_client_can_read PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins"
  PASS_REGULAR_EXPRESSION "the Core's name must be UTF-8 text of 1 to 64 bytes.*exit 1")

# What a served Core and api_tests share: a mission that ends in seconds, and a Core's settings.
file(WRITE ${api}/trees/hop.yaml
  "poseidon: 1\ntree: hop\nroot: { type: Sequence, children: [{ type: LocalMoveToWaypoint, ports: { target: { north: 2, east: 0 }, depth: 0 } }] }\n")
# A fallback tree that flies for minutes, so the test can find it flying and stop it.
file(WRITE ${api}/fallback.yaml
  "poseidon: 1\ntree: away\nrole: homing\nroot: { type: LocalMoveToWaypoint, ports: { target: { north: 500, east: 0 }, depth: 0 } }\n")
set(named "id: 0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41, name: auv1, fallback: fallback.yaml")
# Who may command it: with a lease that outlasts every test, and with a short one.
set(principals "principals: [{ name: station-1, role: operator }, { name: station-2, role: operator }, { name: station-3, role: operator }, { name: lead, role: supervisor }]\nsuccession: [station-2]\n")
file(WRITE ${api}/authority.yaml "lease_seconds: 600\n${principals}")
file(WRITE ${api}/brief_authority.yaml "lease_seconds: 3\n${principals}")

# A robot with links has a number, a served Core opens them, and a headless flight leaves them
# closed, of any type.
set(laser "links: { rf: { type: laser } }\n")
file(WRITE ${api}/unnumbered.yaml "core: { ${named} }\n${laser}")
file(WRITE ${api}/number_255.yaml "core: { ${named}, number: 255 }\n${laser}")
file(WRITE ${api}/laser.yaml "core: { ${named}, number: 254 }\n${laser}")
set(refused unnumbered number_255 laser)
set(why "need the core setting 'number'" "need the core setting 'number'" "link 'rf': needs a 'type'")
foreach(file words IN ZIP_LISTS refused why)
  add_test(NAME poseidon_core_refuses_links_${file} COMMAND poseidon-core ${api}/${file}.yaml)
  set_tests_properties(poseidon_core_refuses_links_${file} PROPERTIES
    RESOURCE_LOCK api_port PASS_REGULAR_EXPRESSION "${words}"
    ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins;ZENOH_CONFIG=${api}/core.json5")
endforeach()
add_test(NAME poseidon_core_leaves_links_closed_in_a_headless_flight
  COMMAND poseidon-core ${api}/trees/hop.yaml closed.csv ${api}/unnumbered.yaml)
set_tests_properties(poseidon_core_leaves_links_closed_in_a_headless_flight PROPERTIES
  PASS_REGULAR_EXPRESSION "stay closed.*mission succeeded"
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins")

# Two Cores that a simulated link joins. One is killed and comes back: links_test.sh.
set(team ${CMAKE_CURRENT_BINARY_DIR}/team)
foreach(robot 1 2)
  file(WRITE ${team}/${robot}.yaml
    "core: { id: 0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c4${robot}, name: auv${robot}, number: ${robot} }\nlinks: { rf: { type: sim, medium: ${team}/rf, every: 0.1 } }\nsim: {}\n")
  file(WRITE ${team}/${robot}.json5
    "{ mode: 'router', ${zenoh}, listen: { endpoints: ['tcp/127.0.0.1:1744${robot}'] } }\n")
endforeach()
add_test(NAME poseidon_core_loses_a_link_and_has_it_back
  COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/links_test.sh $<TARGET_FILE:poseidon-core> ${team})
set_tests_properties(poseidon_core_loses_a_link_and_has_it_back PROPERTIES TIMEOUT 60
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins")

# A Core whose one plugin has an action that never returns from a tick, one that never returns
# from its stop, and one that is only slow. The watchdog must end the first two, flying headless
# and serving, and the third must be reported and fly on.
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
# The shell is there to see the signal: CTest fails a test that dies of one, whatever it printed.
add_test(NAME poseidon_core_ends_a_hung_flight COMMAND sh -c
  "$<TARGET_FILE:poseidon-core> ${hung}/trees/hang.yaml hung.csv ${hung}/platform.yaml; test $? -eq 134")
set_tests_properties(poseidon_core_ends_a_hung_flight PROPERTIES TIMEOUT 30
  ENVIRONMENT "POSEIDON_PLUGINS=${hung}/plugins")

# A fallback tree with a node that ends the Core as it is made, and a record of a mission that
# was flying. Three starts die of it. The fourth must stay idle and serve.
file(WRITE ${hung}/unmakeable.yaml "poseidon: 1\ntree: unmakeable\nroot: { type: Unmakeable }\n")
file(WRITE ${hung}/loop.yaml
  "core: { id: 0d9e1f6c-52a4-4c1b-9d57-6a3f0e8b2c41, name: auv1, fallback: unmakeable.yaml, state: . }\n")
add_test(NAME poseidon_core_runs_out_of_restarts COMMAND sh -c
  "echo '0 route' > ${hung}/interrupted; for n in 1 2 3; do $<TARGET_FILE:poseidon-core> ${hung}/loop.yaml; test $? -eq 134 || exit 1; done; timeout 3 $<TARGET_FILE:poseidon-core> ${hung}/loop.yaml; test $? -eq 124")
# The same tree on a disk that hangs, which is a pipe that nobody reads: the count never gets there, so
# the tree is not made, and the Core waits and serves until it is killed. GNU's timeout then says 137,
# and Ubuntu's 124.
add_test(NAME poseidon_core_counts_before_it_flies COMMAND sh -c
  "echo '0 route' > ${hung}/interrupted; rm -f ${hung}/saving.new; mkfifo ${hung}/saving.new; timeout -s KILL 4 $<TARGET_FILE:poseidon-core> ${hung}/loop.yaml; ended=$?; rm ${hung}/saving.new; test $ended -eq 124 -o $ended -eq 137")
set_tests_properties(poseidon_core_runs_out_of_restarts poseidon_core_counts_before_it_flies
  PROPERTIES TIMEOUT 60 RESOURCE_LOCK api_port
  ENVIRONMENT "POSEIDON_PLUGINS=${hung}/plugins;POSEIDON_TREES=${hung}/trees;ZENOH_CONFIG=${hung}/core.json5")

# A restart that interrupted a mission, with no fallback tree, or with one that cannot be made: the
# Core says why it stays idle, and serves.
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
    "echo '0 route' > ${hung}/interrupted; timeout 3 $<TARGET_FILE:poseidon-core> ${hung}/${named}.yaml 2>&1; echo exit $?")
  set_tests_properties(poseidon_core_stays_idle_when_${named} PROPERTIES RESOURCE_LOCK api_port
    ENVIRONMENT "POSEIDON_PLUGINS=${hung}/plugins;POSEIDON_TREES=${hung}/trees;ZENOH_CONFIG=${hung}/core.json5")
endforeach()
set_tests_properties(poseidon_core_stays_idle_when_unready PROPERTIES PASS_REGULAR_EXPRESSION
  "interrupted mission 'route': the fallback tree cannot be made: .* The Core stays idle.*serving.*exit 124")
set_tests_properties(poseidon_core_stays_idle_when_bare PROPERTIES PASS_REGULAR_EXPRESSION
  "interrupted mission 'route': there is no fallback tree. The Core stays idle.*serving.*exit 124")

# Two platform adapters mounted at once: the simulator and a twin that declares the same keys.
# The platform file names the one that runs. Naming none runs both, which cannot be.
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
  PROPERTIES PASS_REGULAR_EXPRESSION "world key '[a-z.]+' is declared twice")
# The Io the file leaves out is named, so a mounted adapter the file forgot is not silent.
set_tests_properties(poseidon_core_runs_the_io_named_sim PROPERTIES
  PASS_REGULAR_EXPRESSION "io twin is loaded but does not run.*mission succeeded")
set_tests_properties(poseidon_core_runs_the_io_named_twin PROPERTIES
  PASS_REGULAR_EXPRESSION "io sim is loaded but does not run.*mission succeeded")

# An Io with a thread of its own, as the plugin guide advises for a slow device, flown headless. Its
# device keeps its own time, so the flight must too. At the end the device hears that nobody commands.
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

# The time that nodes see, read off two tracks: that of the flight past a target, and that of a
# real-time flight whose every tick overruns, until its time limit.
file(WRITE ${hung}/paced.yaml "core: { real_time: true, max_seconds: 2 }\n")
add_test(NAME poseidon_core_flies_slow_ticks
  COMMAND poseidon-core trees/slow.yaml slow.csv paced.yaml WORKING_DIRECTORY ${hung})
set_tests_properties(poseidon_core_flies_slow_ticks PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${hung}/plugins"
  PASS_REGULAR_EXPRESSION "mission failed after" FIXTURES_SETUP demo_track)
add_executable(clock_tests tests/clock_test.cpp)
target_compile_definitions(clock_tests PRIVATE
  TRACK="${CMAKE_CURRENT_BINARY_DIR}/sighting.csv" SLOW_TRACK="${hung}/slow.csv")
target_link_libraries(clock_tests PRIVATE GTest::gtest_main)
gtest_discover_tests(clock_tests PROPERTIES FIXTURES_REQUIRED demo_track)

# The track's key is a core setting. One that is no telemetry key, or is text, is refused.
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
# A flight refused for its track key has written no file.
add_test(NAME poseidon_core_leaves_no_file_of_a_refused_track COMMAND sh -c
  "$<TARGET_FILE:poseidon-core> ${twin}/ready.yaml none.csv ${twin}/untracked.yaml; test $? -eq 1 && test ! -e none.csv && test ! -e none.csv.yaml")
set_tests_properties(poseidon_core_leaves_no_file_of_a_refused_track PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${twin}/plugins")

# Behaviors with no platform under them: each key they default to and no Io declares is named.
add_test(NAME poseidon_core_names_what_no_io_provides COMMAND poseidon-core)
set_tests_properties(poseidon_core_names_what_no_io_provides PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=$<TARGET_FILE_DIR:poseidon_behaviors>" PASS_REGULAR_EXPRESSION
  "warning: no Io declares 'nav.position': LocalMoveToWaypoint.position, LocalDrift.position, LocalLoiter.position")

# The tests from here on need demo/ or deploy/. The image build has neither: a test that needs
# neither goes above, and runs there too.
set(demo ${PROJECT_SOURCE_DIR}/demo)
if(NOT EXISTS ${demo})
  return()
endif()

# The demo mission, flown against the simulator with every in-tree plugin loaded.
add_test(NAME poseidon_core_flies_the_demo
  COMMAND poseidon-core ${demo}/mission.yaml track.csv ${demo}/platform.yaml)
add_test(NAME poseidon_core_refuses_a_bad_mission
  COMMAND poseidon-core ${demo}/platform.yaml track.csv)
# The same mission with a fault injected: it fails, and the fallback tree brings the vehicle home.
add_test(NAME poseidon_core_flies_the_fallback
  COMMAND poseidon-core ${demo}/mission.yaml fault.csv ${demo}/fault.yaml)
set_tests_properties(poseidon_core_flies_the_demo poseidon_core_refuses_a_bad_mission
  poseidon_core_flies_the_fallback PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins;POSEIDON_TREES=${demo}/trees")
set_tests_properties(poseidon_core_flies_the_demo PROPERTIES
  PASS_REGULAR_EXPRESSION "mission succeeded" FIXTURES_SETUP demo_track)
set_tests_properties(poseidon_core_flies_the_fallback PROPERTIES FIXTURES_SETUP demo_track
  PASS_REGULAR_EXPRESSION "mission failed after [0-9.]+ s\nfallback succeeded")
set_tests_properties(poseidon_core_refuses_a_bad_mission PROPERTIES
  PASS_REGULAR_EXPRESSION "has no 'root'")
# A mission with an input that nothing gives a value.
add_test(NAME poseidon_core_refuses_a_missing_argument
  COMMAND poseidon-core ${demo}/trees/loiter_for.yaml loiter.csv ${demo}/platform.yaml)
set_tests_properties(poseidon_core_refuses_a_missing_argument PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins"
  PASS_REGULAR_EXPRESSION "input 'center' is required.*nothing gives its inputs a value")

# The same mission on a torpedo: it steers only under way, and floats up when it stops.
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/torpedo-platform.yaml
  "sim: { current: [-0.1, 0.25], min_speed: 0.7, yaw_rate: 0.0873, rise_rate: 0.15 }\n")
add_test(NAME poseidon_core_flies_a_torpedo
  COMMAND poseidon-core ${demo}/mission.yaml torpedo.csv torpedo-platform.yaml)
set_tests_properties(poseidon_core_flies_a_torpedo PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins;POSEIDON_TREES=${demo}/trees"
  PASS_REGULAR_EXPRESSION "mission succeeded")

# A mission without a depth, flown on the same subtrees and with the same environment. The platform
# file alone makes it a surface vehicle: it names the folder beside `plugins`. An underwater one
# refuses the mission, at the behavior and inside the subtree.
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
  "plugins from [^\n]*/plugins\n.*LocalMoveToWaypoint.: port 'depth' is required.*LocalDrift.: port 'depth' is required.*LocalLoiter.: port 'depth' is required")

# The surface vehicle's shipped configuration, whose fallback tree must fit its plugins too. The
# slash at the end of the variable changes nothing.
add_test(NAME poseidon_core_takes_the_surface_configuration
  COMMAND poseidon-core ${demo}/surface.yaml shipped.csv
  ${PROJECT_SOURCE_DIR}/deploy/config/surface.yaml)
set_tests_properties(poseidon_core_takes_the_surface_configuration PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins/;POSEIDON_TREES=${demo}/trees"
  PASS_REGULAR_EXPRESSION "mission succeeded")

# A plugin folder that is not there is refused by name, and so is a path in place of a name. A
# misspelt setting is refused as that, not as the depth that the wrong plugins then want.
set(folders ${CMAKE_CURRENT_BINARY_DIR}/folders)
file(WRITE ${folders}/missing.yaml "core: { plugins: nowhere }\n")
file(WRITE ${folders}/path.yaml "core: { plugins: ../surface }\n")
file(WRITE ${folders}/misspelt.yaml "core: { plugin: surface }\n")
file(WRITE ${folders}/parent.yaml "core: { plugins: .. }\n")
file(WRITE ${folders}/cut.yaml "core: { plugins: \"..\\0\" }\n")  # a path ends at a null character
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

# The catalog lists the tree library, and leaves out what is not a tree: a folder, a file that is
# no tree, a tree with a node type's name. Of two files with one tree's name it takes the first, and
# names both. None of them stops the Core.
file(COPY ${demo}/mission.yaml ${demo}/platform.yaml DESTINATION ${library})
file(MAKE_DIRECTORY ${library}/folder.yaml)
file(WRITE ${library}/second.yaml "poseidon: 1\ntree: demo\nroot: { type: Sequence }\n")
file(WRITE ${library}/sequence.yaml "poseidon: 1\ntree: Sequence\nroot: { type: Sequence }\n")
add_test(NAME poseidon_core_lists_the_library COMMAND poseidon-core)
set_tests_properties(poseidon_core_lists_the_library PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=$<TARGET_FILE_DIR:poseidon_standard>;POSEIDON_TREES=${library}"
  PASS_REGULAR_EXPRESSION
  "refused: [^\n]*folder.yaml.*refused: [^\n]*platform.yaml.*/second.yaml: a second 'demo'. The one in mission.yaml is used\n.*refused: [^\n]*node type.*mission demo")
# The flown mission goes to <track>.yaml. Neither it nor the track may be a file the flight reads.
add_test(NAME poseidon_core_keeps_the_mission_file COMMAND poseidon-core ${library}/mission.yaml
  ${library}/mission.yaml)
add_test(NAME poseidon_core_keeps_the_platform_file COMMAND poseidon-core ${library}/mission.yaml
  ${library}/platform ${library}/platform.yaml)
set_tests_properties(poseidon_core_keeps_the_mission_file poseidon_core_keeps_the_platform_file
  PROPERTIES ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins"
  PASS_REGULAR_EXPRESSION "would overwrite")

# What the demo flight recorded, held against the trees as flown.
add_executable(demo_tests tests/demo_test.cpp)
target_compile_definitions(demo_tests PRIVATE
  TRACK="${CMAKE_CURRENT_BINARY_DIR}/track.csv" FAULT_TRACK="${CMAKE_CURRENT_BINARY_DIR}/fault.csv"
  SURFACE_TRACK="${CMAKE_CURRENT_BINARY_DIR}/surface.csv"
  SIGHTING_TRACK="${CMAKE_CURRENT_BINARY_DIR}/sighting.csv")
target_link_libraries(demo_tests PRIVATE Poseidon::marine Poseidon::core_yaml GTest::gtest_main)
gtest_discover_tests(demo_tests PROPERTIES FIXTURES_REQUIRED demo_track)

# The missions of the docs site's guide, flown as it tells a reader to, and guide_tests on their
# tracks. The two that are refused say what the guide shows, word for word.
foreach(mission first keys guard band try survey watch patrol until areas)
  add_test(NAME poseidon_core_flies_the_guides_${mission}
    COMMAND poseidon-core guide/${mission}.yaml ${CMAKE_CURRENT_BINARY_DIR}/guide_${mission}.csv
    platform.yaml WORKING_DIRECTORY ${demo})
  set_tests_properties(poseidon_core_flies_the_guides_${mission} PROPERTIES
    PASS_REGULAR_EXPRESSION "mission succeeded")
  list(APPEND guide_flights poseidon_core_flies_the_guides_${mission})
endforeach()
add_test(NAME poseidon_core_flies_the_guides_fallback
  COMMAND poseidon-core guide/guard.yaml ${CMAKE_CURRENT_BINARY_DIR}/guide_fault.csv fault.yaml
  WORKING_DIRECTORY ${demo})
set_tests_properties(poseidon_core_flies_the_guides_fallback PROPERTIES
  PASS_REGULAR_EXPRESSION "mission failed after [0-9.]+ s\nfallback succeeded")
list(APPEND guide_flights poseidon_core_flies_the_guides_fallback)
foreach(mission unread refused)
  add_test(NAME poseidon_core_answers_the_guides_${mission} COMMAND sh -c
    "$<TARGET_FILE:poseidon-core> guide/${mission}.yaml ${CMAKE_CURRENT_BINARY_DIR}/no.csv platform.yaml 2>&1 | sed -n '/is not valid/,$p' | diff guide/${mission}.txt -"
    WORKING_DIRECTORY ${demo})
  list(APPEND guide_refusals poseidon_core_answers_the_guides_${mission})
endforeach()
set_tests_properties(${guide_flights} PROPERTIES FIXTURES_SETUP guide_tracks)
set_tests_properties(${guide_flights} ${guide_refusals} PROPERTIES
  ENVIRONMENT "POSEIDON_PLUGINS=${PROJECT_BINARY_DIR}/plugins;POSEIDON_TREES=${demo}/trees")
add_executable(guide_tests tests/guide_test.cpp)
target_compile_definitions(guide_tests PRIVATE TRACKS="${CMAKE_CURRENT_BINARY_DIR}/guide_")
target_link_libraries(guide_tests PRIVATE GTest::gtest_main)
gtest_discover_tests(guide_tests PROPERTIES FIXTURES_REQUIRED guide_tracks)

# The API, from a second process: api_tests starts the Core as a child and is its client over
# Zenoh, on a local port with discovery off. The saved trees are the demo's and four small
# missions: one that ends in seconds, one with a leg to edit, one that fails at once, one that
# does not compile.
file(COPY ${demo}/trees/drift_for.yaml ${demo}/trees/loiter_for.yaml DESTINATION ${api}/trees)
file(COPY_FILE ${demo}/mission.yaml ${api}/trees/demo.yaml)
file(WRITE ${api}/trees/route.yaml
  "poseidon: 1\ntree: route\nrole: scout\nroot: { type: Sequence, children: [{ type: LocalMoveToWaypoint, ports: { target: { north: 10, east: 0 }, depth: 0, speed: 2 } }, { type: LocalMoveToWaypoint, ports: { target: { north: 500, east: 0 }, depth: 0, speed: 2 } }] }\n")
file(WRITE ${api}/trees/sink.yaml
  "poseidon: 1\ntree: sink\nroot: { type: PlatformReady, ports: { reserve: 1 } }\n")
file(WRITE ${api}/trees/broken.yaml "poseidon: 1\ntree: broken\nroot: { type: Nowhere }\n")
file(WRITE ${api}/platform.yaml "core: { ${named}, authority: authority.yaml }\n")
file(WRITE ${api}/brief.yaml "core: { ${named}, authority: brief_authority.yaml }\n")
file(WRITE ${api}/unlisted.yaml "core: { ${named} }\n")  # nobody may command it
# The same Core with a folder for its restart record, and one whose restart policy is to wait.
file(MAKE_DIRECTORY ${api}/state)
file(WRITE ${api}/restart.yaml "core: { ${named}, authority: authority.yaml, state: state }\n")
file(WRITE ${api}/idle.yaml "core: { ${named}, authority: authority.yaml, state: state, restart: idle }\n")

add_executable(api_tests tests/api_test.cpp)
add_dependencies(api_tests hung_plugin)
target_compile_definitions(api_tests PRIVATE CORE="$<TARGET_FILE:poseidon-core>" API_DIR="${api}"
  PLUGINS="${PROJECT_BINARY_DIR}/plugins" HUNG_DIR="${hung}")
target_link_libraries(api_tests PRIVATE Poseidon::triton_zenoh GTest::gtest_main)
gtest_discover_tests(api_tests PROPERTIES RESOURCE_LOCK api_port)
