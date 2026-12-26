# The client's half of Triton on Zenoh: keys, the request header, timeouts and retries. What the
# CLI and the API test are clients with.
find_package(zenohc REQUIRED)
find_package(zenohcxx REQUIRED)
add_library(triton_zenoh STATIC src/client.cpp)
add_library(Poseidon::triton_zenoh ALIAS triton_zenoh)
target_include_directories(triton_zenoh PUBLIC include)
target_link_libraries(triton_zenoh PUBLIC Poseidon::triton zenohcxx::zenohc
  PRIVATE Poseidon::triton_proof)
