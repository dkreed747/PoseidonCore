#include "poseidon/core/engine/columns.hpp"

#include <gtest/gtest.h>

#include <optional>
#include <stdexcept>
#include <string>

namespace example {
struct Course {
  double heading = 0;
  std::optional<int> speed;
};
POSEIDON_STRUCT(Course, "example.Course", heading, speed)
struct Sighting {
  Course course;
  bool seen = false;
};
POSEIDON_STRUCT(Sighting, "example.Sighting", course, seen)
}  // namespace example

namespace {
using namespace poseidon;

TEST(Columns, HaveOneForEachNumberAndBoolAtAnyDepth) {
  const Type type = type_of<example::Sighting>();
  EXPECT_EQ(csv_columns_after_comma("contact", type),
            ",contact.course.heading,contact.course.speed,contact.seen");
  EXPECT_EQ(csv_cells_after_comma(type, nullptr), ",,,");
  Value seen = example::Sighting{.course = {.heading = 0.5, .speed = 3}, .seen = true};
  EXPECT_EQ(csv_cells_after_comma(type, &seen), ",0.5,3,1");
  seen = example::Sighting{};
  EXPECT_EQ(csv_cells_after_comma(type, &seen), ",0.0,,0");
}

TEST(Columns, HaveNoneForText) {
  try {
    csv_columns_after_comma("label", Type::String);
    FAIL();
  } catch (const std::runtime_error& error) {
    EXPECT_STREQ(error.what(),
                 "'label' is a string, not a number, a bool, or a struct or an optional of them");
  }
}
}  // namespace
