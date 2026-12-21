// The numbers of issue #89: what a large value costs on the blackboard. See run.sh.
//   bench steps   each step on its own: to Value, coerce, copy, from_value, and the candidates
//   bench limits  the size at which that tick takes 2, 10, 20 and 100 ms with 10 readers
//   bench ticks   the real Engine: one key pushed every tick, read by 0, 1, 10 and 100 nodes
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <format>
#include <functional>
#include <iostream>
#include <new>

#include "poseidon/core/engine/engine.hpp"
#include "poseidon/triton/v1/triton.pb.h"
#include "poseidon/triton/values.hpp"
#include "view.hpp"

namespace {
std::size_t allocations = 0;
std::size_t allocated = 0;
}  // namespace
// One thread runs, so plain counters do.
void* operator new(std::size_t size) {
  ++allocations;
  allocated += size;
  if (void* memory = std::malloc(size)) {
    return memory;
  }
  throw std::bad_alloc{};
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t /*size*/) noexcept { std::free(memory); }

namespace shapes {
struct Point {
  double north = 0;
  double east = 0;
  double depth = 0;
};
POSEIDON_STRUCT(Point, "bench.Point", north, east, depth)
// What a tracker reports: 9 leaves, 2 structs inside.
struct Contact {
  std::int64_t track = 0;
  Point at;
  Point velocity;
  double confidence = 0;
  double seen = 0;
};
POSEIDON_STRUCT(Contact, "bench.Contact", track, at, velocity, confidence, seen)
// One struct inside the other, 3 floats at each level.
template <int depth>
struct Nest {
  double a = 1;
  double b = 2;
  double c = 3;
  Nest<depth - 1> in;
};
template <>
struct Nest<1> {
  double a = 1;
  double b = 2;
  double c = 3;
};
POSEIDON_STRUCT(Nest<1>, "bench.Nest1", a, b, c)
POSEIDON_STRUCT(Nest<2>, "bench.Nest2", a, b, c, in)
POSEIDON_STRUCT(Nest<3>, "bench.Nest3", a, b, c, in)
POSEIDON_STRUCT(Nest<4>, "bench.Nest4", a, b, c, in)
POSEIDON_STRUCT(Nest<5>, "bench.Nest5", a, b, c, in)
POSEIDON_STRUCT(Nest<6>, "bench.Nest6", a, b, c, in)
}  // namespace shapes

namespace {
using namespace poseidon;
using namespace shapes;
using Contacts = std::vector<Contact>;
using Doubles = std::vector<double>;

// What a node does with the value once it has it: the nearest contact, the sum of a list.
double use(const Contacts& contacts) {
  double nearest = 1e300;
  for (const Contact& each : contacts) {
    nearest = std::min(nearest, each.at.north * each.at.north + each.at.east * each.at.east);
  }
  return nearest;
}
double use(const Doubles& list) {
  double sum = 0;
  for (const double each : list) {
    sum += each;
  }
  return sum;
}
template <int depth>
double use(const Nest<depth>& nest) {
  if constexpr (depth == 1) {
    return nest.a + nest.c;
  } else {
    return nest.a + use(nest.in);
  }
}
// The same work through a View, with no conversion.
double use(View<Contacts> contacts) {
  double nearest = 1e300;
  for (std::size_t place = 0; place < contacts.size(); ++place) {
    const auto at = contacts[place].get<&Contact::at>();
    const double north = at.get<&Point::north>();
    const double east = at.get<&Point::east>();
    nearest = std::min(nearest, north * north + east * east);
  }
  return nearest;
}
double use(View<Doubles> list) {
  double sum = 0;
  for (std::size_t place = 0; place < list.size(); ++place) {
    sum += list[place];
  }
  return sum;
}
template <int depth>
double use(View<Nest<depth>> nest) {
  if constexpr (depth == 1) {
    return nest.template get<&Nest<1>::a>() + nest.template get<&Nest<1>::c>();
  } else {
    return nest.template get<&Nest<depth>::a>() + use(nest.template get<&Nest<depth>::in>());
  }
}

template <class T>
T filled(std::size_t size) {
  T made{};
  if constexpr (requires { made.resize(size); }) {
    made.resize(size);
    for (std::size_t place = 0; place < size; ++place) {
      if constexpr (std::same_as<T, Doubles>) {
        made[place] = static_cast<double>(place) * 0.5;
      } else {
        made[place].track = static_cast<std::int64_t>(place);
        made[place].at.north = static_cast<double>(place) + 1;
      }
    }
  }
  return made;
}

using Clock = std::chrono::steady_clock;
double since(Clock::time_point start) {
  return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
}
volatile double sink = 0;

struct Cost {
  double us = 0;  // the median
  std::size_t allocations = 0;
  std::size_t bytes = 0;
};
// `run` gives its own time in us, so it can leave its setup out. Repeats for `budget` us.
Cost measure(const std::function<double()>& run, double budget = 150'000) {
  run();
  std::vector<double> times;
  Cost cost;
  const auto start = Clock::now();
  while (times.size() < 5 || (since(start) < budget && times.size() < 20'000)) {
    times.push_back(run());
  }
  std::ranges::nth_element(times, times.begin() + static_cast<std::ptrdiff_t>(times.size() / 2));
  cost.us = times[times.size() / 2];
  return cost;
}
// A step whose result is thrown away, its destruction timed too.
Cost step(const auto& make) {
  const std::size_t count = allocations;
  const std::size_t bytes = allocated;
  {
    [[maybe_unused]] const auto made = make();
  }
  const std::size_t counted = allocations - count;
  const std::size_t sized = allocated - bytes;
  Cost cost = measure([&] {
    // Small steps are below the clock's grain, so 32 at a time.
    const auto start = Clock::now();
    for (int again = 0; again < 32; ++again) {
      const auto made = make();
      asm volatile("" : : "g"(&made) : "memory");
      if (again == 0 && since(start) > 50) {
        return since(start);
      }
    }
    return since(start) / 32;
  });
  cost.allocations = counted;
  cost.bytes = sized;
  return cost;
}

void row(const std::string& shape, const std::string& what, const Cost& cost) {
  std::cout << std::format("{},{},{:.3f},{},{}", shape, what, cost.us, cost.allocations, cost.bytes)
            << std::endl;
}

template <class T>
void steps(const std::string& shape, std::size_t size) {
  const T plain = filled<T>(size);
  const Type type = type_of<T>();
  const Value value{plain};
  row(shape, "to Value", step([&] { return Value{plain}; }));
  row(shape, "coerce (check by copying)", step([&] { return coerce(value, type); }));
  row(shape, "copy a Value", step([&] { return Value{value}; }));
  row(shape, "from_value", step([&] { return from_value<T>(value); }));
  row(shape, "to wire and bytes", step([&] {
        triton::v1::Value sent;
        triton::to_wire(value, type, sent);
        return sent.SerializeAsString();
      }));
  row(shape, "candidate: check in place", step([&] { return settled(value, type); }));
  row(shape, "candidate: copy a T", step([&] { return T{plain}; }));
  row(shape, "use through T", step([&] { return use(plain); }));
  row(shape, "use through View", step([&] { return use(View<T>{value}); }));
  triton::v1::Value sent;
  triton::to_wire(value, type, sent);
  std::cout << std::format("{},wire bytes,,,{}", shape, sent.ByteSizeLong()) << std::endl;
}

struct Quiet : Io {};
template <class T>
struct Reader : Action {
  In<T> value{this, "value", "", Ref{"bench.value"}};
  Status on_tick(TickContext& ctx) override {
    const auto& read = value(ctx);
    sink = use(read);
    return Status::Running;
  }
};

template <class T>
void ticks(const std::string& shape, std::size_t size) {
  Registry registry;
  add_composites(registry);
  registry.add<Reader<T>>("Reader", "");
  registry.add(
      IoManifest{.name = "io",
                 .description = "",
                 .telemetry = {telemetry("bench.value", type_of<T>(), "", 1)},
                 .commands = {},
                 .make = [](Ingest&, const Settings&) { return std::make_unique<Quiet>(); }});
  const T plain = filled<T>(size);
  for (const std::size_t readers : {0, 1, 10, 100}) {
    Engine engine{registry, [](double, const std::vector<Event>&) {}};
    if (readers > 0) {
      NodeDef root{.type = "Parallel", .ports = {}, .children = {}};
      root.children.assign(readers, NodeDef{.type = "Reader", .ports = {}, .children = {}});
      engine.start(compile({.name = "bench", .keys = {}, .root = root}, registry).value());
    }
    double now = 0;
    std::size_t counted = 0;
    std::size_t sized = 0;
    Cost cost = measure(
        [&] {
          engine.push("bench.value", Value{plain});  // the Io's own thread pays for this
          const std::size_t count = allocations;
          const std::size_t bytes = allocated;
          const auto start = Clock::now();
          engine.tick(now += 0.01);
          const double took = since(start);
          counted = allocations - count;
          sized = allocated - bytes;
          return took;
        },
        250'000);
    cost.allocations = counted;
    cost.bytes = sized;
    row(shape, std::format("tick with {} readers", readers), cost);
  }
}

// The size at which a tick with 10 readers takes `target` us, by halving.
template <class T>
void limit(const std::string& shape, double target) {
  Registry registry;
  add_composites(registry);
  registry.add<Reader<T>>("Reader", "");
  registry.add(
      IoManifest{.name = "io",
                 .description = "",
                 .telemetry = {telemetry("bench.value", type_of<T>(), "", 1)},
                 .commands = {},
                 .make = [](Ingest&, const Settings&) { return std::make_unique<Quiet>(); }});
  NodeDef root{.type = "Parallel", .ports = {}, .children = {}};
  root.children.assign(10, NodeDef{.type = "Reader", .ports = {}, .children = {}});
  double low = 100;
  double high = 4'000'000;
  while (high / low > 1.1) {
    const double size = std::sqrt(low * high);
    const T plain = filled<T>(static_cast<std::size_t>(size));
    Engine engine{registry, [](double, const std::vector<Event>&) {}};
    engine.start(compile({.name = "bench", .keys = {}, .root = root}, registry).value());
    double now = 0;
    std::vector<double> times;
    // One tick far over the target settles it: no need to repeat the largest sizes.
    while (times.size() < 7 && (times.empty() || times.front() < 3 * target)) {
      engine.push("bench.value", Value{plain});
      const auto start = Clock::now();
      engine.tick(now += 0.01);
      times.push_back(since(start));
    }
    std::ranges::sort(times);
    (times[times.size() / 2] > target ? high : low) = size;
  }
  std::cout << std::format("{},{} ms,{:.0f},,", shape, target / 1000, low) << std::endl;
}

template <class T>
void both(const std::string& mode, const std::string& shape, std::size_t size = 0) {
  mode == "steps" ? steps<T>(shape, size) : ticks<T>(shape, size);
}
}  // namespace

int main(int argc, char** argv) {
  const std::string mode = argc > 1 ? argv[1] : "steps";
  if (mode == "limits") {
    for (const double target : {2'000., 10'000., 20'000., 100'000.}) {
      limit<Contacts>("contacts", target);
      limit<Doubles>("doubles", target);
    }
    return 0;
  }
  std::cout << std::format("shape,step,us,allocations,bytes") << std::endl;
  both<Nest<3>>(mode, "nested 3");
  both<Nest<6>>(mode, "nested 6");
  both<Contacts>(mode, "10 contacts", 10);
  both<Contacts>(mode, "1k contacts", 1'000);
  both<Contacts>(mode, "100k contacts", 100'000);
  both<Doubles>(mode, "1k doubles", 1'000);
  both<Doubles>(mode, "100k doubles", 100'000);
  both<Doubles>(mode, "1M doubles", 1'000'000);
}
