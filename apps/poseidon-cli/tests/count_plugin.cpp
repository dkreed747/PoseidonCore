#include <memory>
#include <optional>
#include <string>

#include "poseidon/io.hpp"
#include "poseidon/registry.hpp"

namespace sign {
struct Spot {
  double x = 0;
  double y = 0;
};
POSEIDON_STRUCT(Spot, "sign.Spot", x, y)
struct Sign {
  std::string text;
  Spot at{.x = 1, .y = 1};
  std::optional<Spot> next;
};
POSEIDON_STRUCT(Sign, "sign.Sign", text, at, next)
}  // namespace sign

namespace {
// Reads an integer narrower than the 64 bits a value holds.
class Count : public poseidon::Condition {
 public:
  bool evaluate(poseidon::TickContext& ctx) override { return n_(ctx) > 0; }

 private:
  poseidon::In<int> n_{this, "n", "A count."};
};
// Reads a struct with a string, a struct and an optional struct inside.
class Post : public poseidon::Condition {
 public:
  bool evaluate(poseidon::TickContext& ctx) override { return !sign_(ctx).text.empty(); }

 private:
  poseidon::In<sign::Sign> sign_{this, "sign", "A sign.",
                                 sign::Sign{.text = "stop", .at = {.x = 1, .y = 1}, .next = {}}};
};
}  // namespace

POSEIDON_PLUGIN(registry) {
  registry.add(poseidon::IoManifest{
      .name = "counter",
      .description = "Counts once, and never again.",
      .telemetry = {poseidon::telemetry("count.first", poseidon::Type::Int, "A count.")},
      .commands = {},
      .make = [](poseidon::Ingest& ingest, const poseidon::Settings& /*settings*/) {
        ingest.push("count.first", 7);
        return std::make_unique<poseidon::Io>();
      }});
  registry.add<Count>("Count", "Succeeds while n is above zero.");
  registry.add<Post>("Post", "Succeeds if the sign has a text.");
}
