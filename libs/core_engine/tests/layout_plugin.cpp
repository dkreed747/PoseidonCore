#include <cstdint>
#include <memory>

#include "poseidon/registry.hpp"

// Built twice, with other numbers in the struct, as two authors might write one type. The Core
// takes both: how wide a number is in C++ is no part of the type. Not in an anonymous namespace,
// so that both libraries have the same symbols.
namespace example {
struct Contact {
  REAL range = 0;
  WHOLE id = 0;
};
POSEIDON_STRUCT(Contact, "example.Contact", range, id)

// Whether it reads the contact that the test sends.
class Reads : public poseidon::Condition {
 public:
  bool evaluate(poseidon::TickContext& ctx) override {
    const Contact& contact = contact_(ctx);
    return contact.range == 2.5 && contact.id == 7;
  }

 private:
  poseidon::In<Contact> contact_{this, "contact", ""};
};
}  // namespace example

POSEIDON_PLUGIN(registry) {
#ifdef WITH_IO
  registry.add(poseidon::IoManifest{
      .name = "sonar",
      .description = "",
      .telemetry = {},
      .commands = {},
      .make = [](poseidon::Ingest& /*ingest*/, const poseidon::Settings& /*settings*/) {
        return std::make_unique<poseidon::Io>();
      }});
#endif
  registry.add<example::Reads>(NODE, "");
}
