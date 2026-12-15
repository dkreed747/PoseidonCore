#include <iostream>

#include "poseidon/version.hpp"

int main() {
  std::cout << "poseidon-core " << poseidon::version() << '\n';
  return 0;
}
