#include "poseidon/core/team/operators.hpp"

#include <gtest/gtest.h>

#include "poseidon/core/team/wire.hpp"

namespace {
using namespace poseidon::team;

const Operators kTwo{{1, {.name = "station-1", .role = 1}}, {12, {.name = "lead", .role = 2}}};

TEST(Operators, TheCheckIsTheHashOfALineForEach) {
  EXPECT_EQ(check_of(kTwo), name_hash("1 station-1 1\n12 lead 2\n"));
  EXPECT_EQ(check_of(Operators{}), 0);
}

TEST(Operators, ANumberANameOrARoleThatDiffersIsSeen) {
  Operators number = kTwo;
  number[2] = number.at(1);
  number.erase(1);
  Operators name = kTwo;
  name.at(1).name = "station-2";
  Operators role = kTwo;
  role.at(1).role = 2;
  Operators more = kTwo;
  more[3] = {.name = "station-3", .role = 1};
  for (const Operators& other : {number, name, role, more}) {
    EXPECT_NE(check_of(other), check_of(kTwo));
  }
}
}  // namespace
