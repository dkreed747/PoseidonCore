#include "poseidon/core/team/team.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "poseidon/core/team/frame.hpp"

namespace {
using namespace poseidon;

// A link that is spoken over by hand.
struct Wire : Link {
  Wire(Mesh& core, Settings settings) : mesh{&core}, given{std::move(settings)} {}
  [[nodiscard]] Capacity capacity() const override { return can; }
  Mesh* mesh;
  Settings given;
  static inline Capacity can;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
};

struct TeamTest : testing::Test {
  TeamTest() {
    Wire::can = {.frame = 32, .turn_s = 1, .air_s = 0};
    registry.add(LinkManifest{
        .name = "wire", .description = "", .make = [this](Mesh& mesh, const Settings& settings) {
          auto made = std::make_unique<Wire>(mesh, settings);
          wires.push_back(made.get());
          return made;
        }});
  }
  std::unique_ptr<Team> make(const Settings& links, std::uint8_t number = 1) {
    return std::make_unique<Team>(registry, links, number,
                                  [this](const std::string& line) { log.push_back(line); });
  }
  std::string refusal(const Settings& links) {
    try {
      make(links);
    } catch (const std::invalid_argument& error) {
      return error.what();
    }
    return "";
  }
  Registry registry;
  std::vector<Wire*> wires;
  std::vector<std::string> log;
};
const Value kWire = Record{{"type", "wire"}};

TEST_F(TeamTest, MakesEveryEntryWithItsOwnSettings) {
  const auto team = make({{"rf", Record{{"type", "wire"}, {"rate", 5}}}, {"sound", kWire}});
  ASSERT_EQ(wires.size(), 2);
  EXPECT_EQ(wires[0]->given, (Settings{{"rate", 5}}));
  EXPECT_EQ(wires[1]->given, Settings{});
  EXPECT_THROW(static_cast<void>(team->heard("radio")), std::out_of_range);
}

TEST_F(TeamTest, HearsARobotOverTheLinkItSpeaksOn) {
  const auto one = make({{"rf", kWire}, {"sound", kWire}});
  const auto two = make({{"rf", kWire}}, 2);
  wires[0]->mesh->hear(wires[2]->mesh->next_frame());
  wires[0]->mesh->hear(wires[2]->mesh->next_frame());
  EXPECT_EQ(one->heard("rf").size(), 1);
  EXPECT_TRUE(one->heard("rf").contains(2));
  EXPECT_TRUE(one->heard("sound").empty());
  EXPECT_EQ(log, std::vector<std::string>{"link rf: hears robot 2"});

  wires[0]->mesh->hear(wires[0]->mesh->next_frame());  // its own echo
  wires[0]->mesh->hear(std::vector<std::byte>(9));     // noise
  // From robot 3, and whole, but larger than any link carries.
  const auto huge = team::encode(team::Frame{
      .sender = 3,
      .count = 1,
      .items = {{.id = team::ValueId{.source = 3}, .part = {}, .content = team::Bytes(65'536)}}});
  wires[0]->mesh->hear(huge);
  EXPECT_EQ(one->heard("rf").size(), 1);
}

TEST_F(TeamTest, MeasuresLossFromTheCounterAlsoWhereItTurnsOver) {
  const auto one = make({{"rf", kWire}});
  const auto two = make({{"rf", kWire}}, 2);
  const auto send = [this](int frames, int each) {  // of which only every `each`th arrives
    for (int sent = 1; sent <= frames; ++sent) {
      const auto frame = wires[1]->mesh->next_frame();
      if (sent % each == 0) {
        wires[0]->mesh->hear(frame);
        wires[0]->mesh->hear(frame);  // twice is once
      }
    }
  };
  send(600, 1);
  EXPECT_EQ(one->heard("rf").at(2).loss, 0);
  send(600, 2);
  EXPECT_NEAR(one->heard("rf").at(2).loss, 0.5, 0.03);
  send(50, 1);
  EXPECT_LT(one->heard("rf").at(2).loss, 0.01);
}

TEST_F(TeamTest, NamesTheEntryItCannotMake) {
  EXPECT_EQ(refusal({{"rf", Record{{"type", "laser"}}}}),
            "link 'rf': needs a 'type' that a plugin has: wire");
  EXPECT_EQ(refusal({{"rf", 5}}), "link 'rf': needs a 'type' that a plugin has: wire");
  Wire::can.frame = 31;
  EXPECT_EQ(refusal({{"rf", kWire}}),
            "link 'rf': carries 31 bytes in a frame, not from 32 to 65536");
  Wire::can = {.frame = 32, .turn_s = 0, .air_s = 0};
  EXPECT_TRUE(refusal({{"rf", kWire}}).contains("how long its turns"));
}
}  // namespace
