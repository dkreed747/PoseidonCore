# The API server: Triton requests over Zenoh, answered on a thread of its own. The Core's only user
# of Zenoh. Others include `api.hpp` and `authority.hpp`. The headers in `api/` are its parts.
find_package(zenohc REQUIRED)
find_package(zenohcxx REQUIRED)
add_library(core_api STATIC src/api.cpp src/authority.cpp src/catalog.cpp src/exchange.cpp
  src/failure.cpp src/flight.cpp src/nodes.cpp src/replies.cpp src/reply.cpp src/trees.cpp
  src/values.cpp)
add_library(Poseidon::core_api ALIAS core_api)
target_include_directories(core_api PUBLIC include)
target_link_libraries(core_api PUBLIC Poseidon::core_library
  PRIVATE Poseidon::core_yaml Poseidon::triton_values zenohcxx::zenohc)

add_executable(core_api_tests tests/api_test.cpp tests/authority_test.cpp tests/catalog_test.cpp
  tests/exchange_test.cpp tests/failure_test.cpp tests/flight_test.cpp tests/replies_test.cpp
  tests/reply_test.cpp tests/trees_test.cpp tests/key_values_test.cpp)
target_link_libraries(core_api_tests PRIVATE Poseidon::core_api Poseidon::triton_values
  zenohcxx::zenohc GTest::gtest_main)
gtest_discover_tests(core_api_tests)
