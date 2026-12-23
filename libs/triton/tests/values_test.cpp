#include "poseidon/triton/values.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <optional>
#include <string>
#include <vector>

namespace survey {
struct Point {
  double x = 0;
  double y = 0;
  double z = 0;
};
POSEIDON_STRUCT(Point, "survey.Point", x, y, z)
enum class Gait : std::uint8_t { Transit, Survey };
POSEIDON_ENUM(Gait, "survey.Gait", Transit, Survey)
struct Plan {
  std::vector<Point> route;
  Gait gait = Gait::Survey;
  poseidon::Duration dwell = std::chrono::seconds{90};
  std::optional<poseidon::Time> start;
  std::optional<int> laps = 2;
  poseidon::Id owner;
  std::string note = "none";
  bool armed = false;
};
POSEIDON_STRUCT(Plan, "survey.Plan", route, gait, dwell, start, laps, owner, note, armed)
}  // namespace survey

namespace {
using namespace poseidon;
namespace msg = triton::v1;

// What the Core does with a value a client sent.
std::expected<Value, std::string> received(const msg::Value& sent, const Type& type) {
  return triton::from_wire(sent, type).and_then([&type](const Value& read) {
    return coerce(read, type);
  });
}

TEST(Wire, EveryShapeOfValueCrossesAndReadsBackTheSame) {
  survey::Plan plan;
  plan.route = {survey::Point{}, survey::Point{}};
  plan.route.at(1).z = 5;
  plan.gait = survey::Gait::Transit;
  plan.start = Time{std::chrono::seconds{1'797'000'000}};
  plan.owner.bytes.fill(7);
  plan.armed = true;
  const Type type = type_of<survey::Plan>();

  msg::Value sent;
  triton::to_wire(plan, type, sent);
  // No name is sent: a struct is its fields in order, and an enum its symbol's place.
  ASSERT_EQ(sent.struct_value().items_size(), 8);
  EXPECT_EQ(
      sent.struct_value().items(0).list_value().items(1).struct_value().items(2).float_value(), 5);
  EXPECT_EQ(sent.struct_value().items(1).kind_case(), msg::Value::kEnumValue);
  EXPECT_EQ(sent.struct_value().items(1).enum_value(), 0);
  EXPECT_EQ(sent.struct_value().items(2).duration_ns(), 90'000'000'000);
  EXPECT_EQ(sent.struct_value().items(3).time_ns(), 1'797'000'000'000'000'000);
  EXPECT_EQ(sent.struct_value().items(4).int_value(), 2);
  EXPECT_EQ(sent.struct_value().items(5).id_value(), std::string(16, '\x07'));
  EXPECT_EQ(received(sent, type), Value{plan});

  // An empty optional is a value with nothing set, alone or in a list.
  const Type laps = type_of<std::vector<std::optional<int>>>();
  const Value some{List{Value{}, std::int64_t{3}}};
  msg::Value list;
  triton::to_wire(some, laps, list);
  EXPECT_EQ(list.list_value().items(0).kind_case(), msg::Value::KIND_NOT_SET);
  EXPECT_EQ(received(list, laps), some);
  EXPECT_EQ(received(msg::Value{}, type_of<std::optional<survey::Plan>>()), Value{});

  // What the Core holds but could not fit, a symbol the enum lacks, is sent as the text it is.
  msg::Value sprint;
  triton::to_wire(Value{"Sprint"}, type_of<survey::Gait>(), sprint);
  EXPECT_EQ(sprint.string_value(), "Sprint");
}

TEST(Wire, AFieldLeftOffOrSentAsNothingTakesItsDefault) {
  msg::Value sent;
  msg::ValueList& fields = *sent.mutable_struct_value();
  // route: one point, of which only x is sent, and as an int.
  fields.add_items()
      ->mutable_list_value()
      ->add_items()
      ->mutable_struct_value()
      ->add_items()
      ->set_int_value(60);
  fields.add_items();  // gait: nothing, so its default
  fields.add_items()->set_duration_ns(5);
  fields.add_items();  // start: nothing, as an optional can be
  fields.add_items();  // laps: nothing, though its default is 2
  survey::Plan plan;
  plan.route = {survey::Point{}};
  plan.route.at(0).x = 60;
  plan.dwell = Duration{5};
  plan.laps = std::nullopt;
  EXPECT_EQ(received(sent, type_of<survey::Plan>()), Value{plan});
}

TEST(Wire, AValueOfAnotherShapeIsRefusedInWords) {
  const auto refusal = [](const msg::Value& sent, const Type& type) {
    const auto read = received(sent, type);
    return read ? "" : read.error();
  };
  msg::Value sent;
  sent.set_enum_value(2);
  EXPECT_EQ(refusal(sent, type_of<survey::Gait>()),
            "holds enum value 2, and survey.Gait has 2, from 0");
  EXPECT_EQ(refusal(sent, Type::Int), "holds enum value 2, not the int wanted");
  sent.set_id_value("short");
  EXPECT_EQ(refusal(sent, Type::Id), "holds an id of 5 bytes, not 16");
  sent.mutable_list_value()->add_items()->set_string_value("north");
  EXPECT_EQ(refusal(sent, type_of<survey::Point>()), "holds a list, not the survey.Point wanted");
  EXPECT_EQ(refusal(sent, type_of<std::vector<double>>()),
            "item '[0]' holds \"north\", not the float wanted");
  // One that only the wire can get wrong, however deep.
  sent.mutable_list_value()->mutable_items(0)->set_enum_value(1);
  sent.mutable_list_value()->add_items()->set_enum_value(2);
  EXPECT_EQ(refusal(sent, type_of<std::vector<survey::Gait>>()),
            "item '[1]' holds enum value 2, and survey.Gait has 2, from 0");
  msg::Value plan;
  plan.mutable_struct_value()->add_items()->mutable_list_value()->add_items()->set_enum_value(1);
  EXPECT_EQ(refusal(plan, type_of<survey::Plan>()),
            "item 'route[0]' holds enum value 1, not the survey.Point wanted");
  msg::ValueList& fields = *sent.mutable_struct_value();
  fields.add_items()->set_float_value(1);
  fields.add_items()->set_bool_value(true);
  EXPECT_EQ(refusal(sent, type_of<survey::Point>()),
            "field 'y' holds a bool, not the float wanted");
  EXPECT_EQ(refusal(sent, Type::Float), "holds a struct, not the float wanted");
  fields.add_items();
  fields.add_items();
  EXPECT_EQ(refusal(sent, type_of<survey::Point>()), "holds 4 fields, and survey.Point has 3");
}

TEST(Wire, ATypeIsDescribedWithItsFieldsTheirDefaultsAndItsHash) {
  const Type plan = type_of<survey::Plan>();
  msg::TypeDescriptor described;
  triton::to_wire(plan, described);
  EXPECT_EQ(described.name(), "survey.Plan");
  EXPECT_EQ(described.kind(), msg::TYPE_KIND_STRUCT);
  EXPECT_EQ(described.hash(), type_hash(plan));
  ASSERT_EQ(described.fields_size(), 8);
  EXPECT_EQ(described.fields(0).name(), "route");
  EXPECT_EQ(described.fields(0).type().kind(), msg::TYPE_KIND_LIST);
  EXPECT_EQ(described.fields(0).type().element().kind(), msg::TYPE_KIND_STRUCT);
  EXPECT_EQ(described.fields(0).type().element().name(), "survey.Point");
  EXPECT_TRUE(described.fields(0).default_value().has_list_value());
  EXPECT_EQ(described.fields(1).default_value().enum_value(), 1);
  EXPECT_EQ(described.fields(3).type().kind(), msg::TYPE_KIND_OPTIONAL);
  EXPECT_EQ(described.fields(3).type().element().kind(), msg::TYPE_KIND_TIME);
  EXPECT_EQ(described.fields(4).default_value().int_value(), 2);
  EXPECT_EQ(described.fields(6).default_value().string_value(), "none");

  // A client makes the same types of the catalog, whatever order it lists them in.
  google::protobuf::RepeatedPtrField<msg::TypeDescriptor> listed;
  for (const Type& type : {plan, type_of<survey::Gait>(), type_of<survey::Point>()}) {
    triton::to_wire(type, *listed.Add());
  }
  const TypeTable read = triton::from_wire(listed);
  ASSERT_EQ(read.size(), 3);
  EXPECT_EQ(read.at("survey.Plan"), plan);
  EXPECT_EQ(type_hash(read.at("survey.Plan")), type_hash(plan));
  EXPECT_EQ(triton::from_wire(described.fields(0).type(), read),
            type_of<std::vector<survey::Point>>());
  listed.DeleteSubrange(2, 1);  // without Point there is no Plan, and no list of Point
  EXPECT_EQ(triton::from_wire(listed).size(), 1);
  EXPECT_FALSE(triton::from_wire(described.fields(0).type(), triton::from_wire(listed)));

  msg::TypeDescriptor gait;
  triton::to_wire(type_of<survey::Gait>(), gait);
  EXPECT_EQ(gait.kind(), msg::TYPE_KIND_ENUM);
  ASSERT_EQ(gait.labels_size(), 2);
  EXPECT_EQ(gait.labels(1), "Survey");
  EXPECT_EQ(gait.fields_size(), 0);
}
TEST(Text, IsUtf8WhereEveryCharacterIsOneOfUnicode) {
  for (const std::string text :
       {"", "auv 1", "Zo\xC3\xAB", "\xC2\x80", "\xE0\xA0\x80", "\xED\x9F\xBF", "\xEE\x80\x80",
        "\xF0\x90\x80\x80", "\xF4\x8F\xBF\xBF"}) {
    EXPECT_TRUE(triton::is_utf8(text)) << testing::PrintToString(text);
    EXPECT_EQ(triton::as_utf8(text), text);
  }
  EXPECT_TRUE(triton::is_utf8(std::string_view{"a\0b", 3}));
  for (const std::string text :
       {"Zo\xEB", "\x80", "\xC0\x80", "\xC1\xBF", "\xC3", "\xC3(", "\xE0\x9F\xBF", "\xE2\x82",
        "\xE2\x82(", "\xED\xA0\x80", "\xF0\x8F\xBF\xBF", "\xF0\x90\x80", "\xF4\x90\x80\x80",
        "\xF5\x80\x80\x80", "\xFF"}) {
    EXPECT_FALSE(triton::is_utf8(text)) << testing::PrintToString(text);
  }
  EXPECT_EQ(triton::as_utf8("Zo\xEB!"), "Zo?!");
}

}  // namespace
