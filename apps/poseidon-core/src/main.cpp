#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "poseidon/core/api.hpp"
#include "poseidon/core/authority.hpp"
#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/engine/loader.hpp"
#include "poseidon/core/engine/terminal.hpp"
#include "poseidon/core/engine/tree.hpp"
#include "poseidon/core/library.hpp"
#include "poseidon/core/saved_state.hpp"
#include "poseidon/core/team/team.hpp"
#include "poseidon/core/yaml.hpp"
#include "poseidon/version.hpp"

namespace {
using namespace poseidon;

constexpr double kTickSeconds = 0.1;

std::string slurp(const std::string& path) {
  std::ifstream file{path};
  if (!file) {
    throw std::runtime_error("cannot read " + path);
  }
  return {std::istreambuf_iterator<char>{file}, {}};
}

// The value of a parse or a compile, or all of its errors as one exception.
template <class T>
T checked(std::expected<T, std::vector<std::string>> result, const std::string& what) {
  if (!result) {
    std::string all = what + " is not valid:";
    for (const std::string& error : result.error()) {
      all += "\n  " + error;
    }
    throw std::runtime_error(all);
  }
  return *std::move(result);
}

// The trees someone put in the directory by hand: those of its .yaml files, by name. An entry that
// cannot be read or is not a tree is reported, and still takes its name, or its file's if it has
// none, unless another file is a tree of that name: a start of it must not fly an older revision. A
// tree with the name of a node type or of an earlier tree, or with a name the library cannot save,
// is reported and left out.
Library load_library(const std::filesystem::path& trees, const Registry& registry,
                     std::map<std::string, std::string>& refused_files) {
  Library library;
  std::map<std::string, std::string> files;  // which one each tree of the library is from
  for (const auto& file : std::set<std::filesystem::path>{
           std::filesystem::directory_iterator{trees}, std::filesystem::directory_iterator{}}) {
    if (file.extension() != ".yaml") {
      continue;
    }
    TreeDef tree{.name = file.stem().string(), .keys = {}, .root = {}};
    std::string text;
    try {
      text = slurp(file.string());
      if (auto read = from_yaml(text, registry.types())) {
        tree = *std::move(read);
      } else {
        tree.refused = Refused{.why = read.error().front(), .text = text};
        if (std::string name = name_from_yaml(text); !name.empty()) {
          tree.name = std::move(name);
        }
      }
    } catch (const std::exception& error) {
      tree.refused = Refused{.why = error.what(), .text = text};
    }
    std::string refused = misnamed(tree.name, registry);
    if (refused.empty()) {
      const auto [first, added] = library.emplace(tree.name, tree);
      if (added || (first->second.refused && !tree.refused)) {
        first->second = tree;  // a broken copy beside it must not take its name
        files[tree.name] = file.filename().string();
      } else {
        refused = std::format("a second '{}'. The one in {} is used", tree.name, files[tree.name]);
      }
    }
    if (tree.refused || !refused.empty()) {
      refused_files.emplace(file.filename().string(), text);
      std::cerr << "tree refused: " << file.string() << ": "
                << (tree.refused ? tree.refused->why : refused) << '\n';
    }
  }
  return library;
}

// A tree file with its subtrees expanded: the tree as it is flown.
TreeDef whole(const Registry& registry, const Library& library, const std::string& path) {
  const TreeDef read = checked(from_yaml(slurp(path), registry.types()), path);
  auto made = expand(read, library, registry);
  const bool lacking = std::ranges::any_of(read.interface, [](const Port& port) {
    return port.direction == Port::Direction::In && port.type.kind != Type::Optional &&
           std::holds_alternative<Unbound>(port.fallback);
  });
  if (!made && lacking) {
    made.error().emplace_back(
        "nothing gives its inputs a value here: write each a default, or start it over the API");
  }
  return checked(std::move(made), path);
}

// A Core setting from the configuration file, as the type it must have.
template <class T>
T setting(const Settings::value_type& entry, const Type& type) {
  const auto fitted = coerce(entry.second, type);
  if (!fitted) {
    throw std::runtime_error("core setting '" + entry.first + "' " + fitted.error());
  }
  return std::get<T>(*fitted);
}

enum class UsedBy : std::uint8_t { Both, Served, Headless };

constexpr std::array<std::pair<std::string_view, UsedBy>, 12> kCoreSettings{
    {{"authority", UsedBy::Served},
     {"id", UsedBy::Served},
     {"name", UsedBy::Served},
     {"number", UsedBy::Served},
     {"state", UsedBy::Served},
     {"restart", UsedBy::Served},
     {"fallback", UsedBy::Both},
     {"max_seconds", UsedBy::Both},
     {"watchdog_seconds", UsedBy::Both},
     {"plugins", UsedBy::Both},
     {"track", UsedBy::Headless},
     {"real_time", UsedBy::Headless}}};

// The configuration file: the settings of each Io under its name, the Core's under `core`, and
// those of each link, by the name the file gives it, under `links`.
struct Config {
  explicit Config(const std::string& path)
      : ios{path.empty() ? IoSettings{} : checked(io_settings_from_yaml(slurp(path)), path)},
        core{std::exchange(ios["core"], {})},
        links{std::exchange(ios["links"], {})} {
    ios.erase("core");
    ios.erase("links");
    if (ios.contains(kTeamIo)) {
      throw std::runtime_error(std::format(
          "'{}' in the platform file is no Io to choose or set: the Core always runs it", kTeamIo));
    }
    for (const auto& entry : core) {
      if (!std::ranges::contains(kCoreSettings | std::views::keys, entry.first)) {
        throw std::runtime_error("unknown core setting '" + entry.first + "'");
      }
    }
  }
  IoSettings ios;
  Settings core;
  Settings links;
};

// The links of the platform file, which speak from now on.
Team team(const Registry& registry, const Config& config, const Identity& identity,
          std::uint64_t start) {
  const auto found = config.core.find("number");
  const bool numbered = found != config.core.end();
  std::int64_t number = 0;
  Id mine;
  if (!config.links.empty()) {
    constexpr std::int64_t kMost = 254;
    number = numbered ? setting<std::int64_t>(*found, Type::Int) : 0;
    if (number < 1 || number > kMost) {
      throw std::runtime_error(
          "links need the core setting 'number', from 1 to 254 and another one for each robot");
    }
    mine = setting<Id>(*config.core.find("id"), Type::Id);
  } else if (numbered) {
    std::cerr << "the core setting 'number' does nothing without 'links'\n";
  }
  return {registry,
          config.links,
          {.number = static_cast<std::uint8_t>(number),
           .id = mine,
           .name = identity.name,
           .run = static_cast<std::uint8_t>(start)},
          [](const std::string& line) { std::cerr << line + '\n'; }};
}

std::uint64_t start_for_links(bool has_folder, const SavedState& state) {
  if (!has_folder) {
    throw std::runtime_error(
        "links need the core setting 'state', a folder where this Core counts its starts");
  }
  return state.next_start();
}

LastOfEachPeer peers_of(const Team& links) {
  return [&links](const PeerKey& wanted) {
    std::vector<PeerValue> all;
    for (team::Heard& heard : links.last_of({.role = wanted.role, .key = wanted.key})) {
      all.push_back({.source = heard.source,
                     .arrival = heard.arrival,
                     .value = std::move(heard.value),
                     .age = heard.age});
    }
    return all;
  };
}

team::MissionState state_of(Phase phase) {
  switch (phase) {
    case Phase::Idle:
      return team::MissionState::Idle;
    case Phase::Mission:
      return team::MissionState::Running;
    case Phase::Recovery:
      return team::MissionState::Recovering;
  }
  std::unreachable();
}

void share(Team& links, const Engine& engine, const std::vector<Event>& happened) {
  links.tell_role(engine.role());
  links.tell_mission(state_of(engine.mission().phase));
  for (const Event& event : happened) {
    if (const auto* written = std::get_if<KeyWritten>(&event)) {
      links.tell(written->key, *written->value);
    }
  }
}

// The folder whose plugins this Core loads: $POSEIDON_PLUGINS, or lib/poseidon/plugins beside the
// installed bin/. The core setting `plugins` names another folder beside that one, so the platform
// file alone says which vehicle this is, installed or in a build tree. Says which one it is.
std::filesystem::path plugin_folder(const Config& config) {
  const char* given = std::getenv("POSEIDON_PLUGINS");
  std::filesystem::path folder =
      given != nullptr
          ? given
          : std::filesystem::canonical("/proc/self/exe").parent_path() / "../lib/poseidon/plugins";
  std::string_view named_by;
  if (const auto named = config.core.find("plugins"); named != config.core.end()) {
    const auto name = setting<std::string>(*named, Type::String);
    if (name.empty() || name == "." || name == ".." || name.contains('/') || name.contains('\0')) {
      throw std::runtime_error(
          "core setting 'plugins' must be the name of a folder, not a path: '" + name + "'");
    }
    folder = folder / ".." / name;
    named_by = ", named by the platform file";
  }
  folder = std::filesystem::weakly_canonical(folder);
  std::cout << "plugins from " << folder.string() << named_by << '\n';
  return folder;
}

// Says which nodes this platform cannot run as they are: see unprovided.
void warn_unprovided(const Registry& registry) {
  for (const std::string& line : unprovided(registry)) {
    std::cerr << "warning: " << line << '\n';
  }
}

// The registry the Core flies with: every node, and the Ios the configuration file names. A file
// that names none, or no file, runs every Io. So a second platform adapter can be mounted beside
// the simulator, and the file says which of the two runs. Each Io left out is reported.
Registry chosen(const Registry& loaded, const Config& config) {
  Registry named;
  for (const NodeManifest& node : loaded.nodes()) {
    named.add(node);
  }
  for (const IoManifest& platform : loaded.ios()) {
    if (config.ios.empty() || config.ios.contains(platform.name) || platform.name == kTeamIo) {
      named.add(platform);
    } else {  // said aloud: a mounted adapter the file forgot would otherwise just not run
      std::cerr << "io " << platform.name
                << " is loaded but does not run: the platform file names others\n";
    }
  }
  for (const LinkManifest& link : loaded.links()) {
    named.add(link);
  }
  warn_unprovided(named);
  return named;
}

struct Fallback {
  TreeDef def;  // expanded
  Tree tree;    // without a node if there is none
};

// Gives the engine the Core's settings that are its own, and returns the fallback tree, empty if
// there is none. `path` is the configuration file: the fallback is a mission file beside it.
Fallback configure(Engine& engine, const Config& config, const Registry& registry,
                   const Library& library, const std::string& path) {
  Fallback fallback;
  for (const auto& entry : config.core) {
    if (entry.first == "fallback") {
      const std::string file =
          std::filesystem::path{path}.replace_filename(setting<std::string>(entry, Type::String));
      fallback.def = whole(registry, library, file);
      if (!fallback.def.role.empty()) {
        throw std::runtime_error(
            file +
            ": the fallback tree has a 'role'. Take it out: a robot whose mission failed "
            "takes no part in a team");
      }
      fallback.tree = checked(compile(fallback.def, registry), file);
      engine.set_fallback(fallback.tree);
    } else if (entry.first == "max_seconds") {
      const auto limit = setting<double>(entry, Type::Float);
      const bool ends = limit > 0;
      if (!ends) {
        throw std::runtime_error("core setting 'max_seconds' must be above 0");
      }
      engine.set_time_limit(limit);
    }
  }
  return fallback;
}

class Watchdog {
 public:
  // `config` may set the limit, in seconds without a tick, as the core setting `watchdog_seconds`.
  explicit Watchdog(const Config& config) {
    const auto found = config.core.find("watchdog_seconds");
    limit_ = found == config.core.end() ? 2.0 : setting<double>(*found, Type::Float);
    const bool fits = limit_ >= kLeast && limit_ <= kMost;  // false for NaN
    if (!fits) {
      throw std::runtime_error("core setting 'watchdog_seconds' must be from 0.5 to 3600");
    }
    thread_ = std::jthread{[this](const std::stop_token& stop) { watch(stop); }};
  }
  // In seconds.
  [[nodiscard]] double limit() const { return limit_; }
  // Call once a tick.
  void beat() { ++tick_; }
  // Call on the API's thread, between two requests. A headless flight never does.
  void beat_api() { ++api_; }
  // Call once the vehicle is told that nobody commands. From here on no beat is due.
  void closing() { closing_ = true; }

 private:
  static constexpr double kLeast = 5 * kTickSeconds;  // a look must span several ticks
  static constexpr double kMost = 3600;
  static constexpr int kDiskLooks = 10;

  void watch(const std::stop_token& stop) const {
    std::mutex mutex;
    std::condition_variable_any ended;
    std::unique_lock lock{mutex};
    struct Watched {
      const std::atomic<std::uint64_t>* beats;
      std::string_view name;
      int most;  // looks in a row, half a limit apart, that may find no new beat
      std::uint64_t seen = 0;
      int missed = 0;
    };
    std::array watched{Watched{.beats = &tick_, .name = "tick", .most = 2},
                       Watched{.beats = &api_, .name = "API", .most = kDiskLooks}};
    int closing = 0;  // looks since the Core began to close
    while (!ended.wait_for(lock, stop, std::chrono::duration<double>{limit_ / 2},
                           [&stop] { return stop.stop_requested(); })) {
      if (closing_) {
        if (++closing == kDiskLooks) {
          std::cerr << "poseidon-core: the mission has ended, but an Io, a link, the API or the "
                       "disk still holds up the end of the Core after "
                    << kDiskLooks * limit_ / 2 << " s. Aborting\n";
          std::abort();
        }
        continue;
      }
      for (auto& [beats, name, most, seen, missed] : watched) {
        missed = seen != 0 && *beats == seen ? missed + 1 : 0;
        seen = *beats;
        if (missed == most) {
          std::cerr << "poseidon-core: no beat of the " << name << " thread for "
                    << most * limit_ / 2 << " s, it has hung. Aborting\n";
          std::abort();
        }
      }
    }
  }

  double limit_ = 0;
  std::atomic<std::uint64_t> tick_{0};
  std::atomic<std::uint64_t> api_{0};
  std::atomic<bool> closing_{false};
  std::jthread thread_;  // last, so it stops before what it reads
};

class FlightClock {
 public:
  explicit FlightClock(bool real_time) : real_time_{real_time} {}
  [[nodiscard]] double now() const {
    return real_time_ ? std::chrono::duration<double>{Clock::now() - begin_}.count()
                      : static_cast<double>(tick_) * kTickSeconds;
  }
  void wait() {
    ++tick_;
    if (real_time_) {
      std::this_thread::sleep_until(begin_ + tick_ * kPeriod);
    }
  }
  void skip_missed(Engine& engine) {
    if (const std::int64_t skipped = skip(); skipped > 0) {
      engine.fault(std::format("the tick overran its period: {} skipped", skipped));
    }
  }
  void skip_start() { skip(); }

 private:
  using Clock = std::chrono::steady_clock;
  static constexpr std::chrono::duration<double> kPeriod{kTickSeconds};

  std::int64_t skip() {
    const auto current = static_cast<std::int64_t>((Clock::now() - begin_) / kPeriod);
    return real_time_ && current > tick_ ? current - std::exchange(tick_, current) : 0;
  }

  bool real_time_;
  Clock::time_point begin_ = Clock::now();
  std::int64_t tick_ = 0;
};

// The folder for what must outlive the Core, which the core setting `state` names, or nothing.
// `path` is the configuration file: a relative folder is beside it.
std::optional<std::filesystem::path> state_folder(const Config& config, const std::string& path) {
  const auto state = config.core.find("state");
  if (state == config.core.end()) {
    return std::nullopt;
  }
  std::filesystem::path folder =
      std::filesystem::path{path}.replace_filename(setting<std::string>(*state, Type::String));
  if (!std::filesystem::is_directory(folder)) {
    throw std::runtime_error("core setting 'state' is not a directory: " + folder.string());
  }
  return folder;
}

// Who may command this Core: the authority file, which the core setting `authority` names, beside
// the configuration file. Without one, nobody.
Roster roster_of(const Config& config, const std::string& path) {
  const auto named = config.core.find("authority");
  if (named == config.core.end()) {
    std::cerr << "no core setting 'authority' names an authority file: this Core takes reads and "
                 "stops only\n";
    return {};
  }
  const std::string file =
      std::filesystem::path{path}.replace_filename(setting<std::string>(*named, Type::String));
  if (!std::filesystem::is_regular_file(file)) {
    throw std::runtime_error("the core setting 'authority' names no file: " + file);
  }
  auto roster = roster_from_yaml(slurp(file));
  if (!roster) {
    throw std::runtime_error(file + " " + roster.error());
  }
  return *std::move(roster);
}

// Whether the core setting `restart` says to wait after a restart that interrupted a mission, and
// not to fly the fallback tree.
bool waits(const Config& config) {
  const auto policy = config.core.find("restart");
  const auto chosen =
      policy == config.core.end() ? "fallback" : setting<std::string>(*policy, Type::String);
  if (chosen != "fallback" && chosen != "idle") {
    throw std::runtime_error("core setting 'restart' must be fallback or idle");
  }
  return chosen == "idle";
}

constexpr std::string_view kStaysIdle = ". The Core stays idle. Start a mission to fly again";

// What a restart that interrupted this mission leads to, as clients and the log have it.
std::string restart_note(const Mission& left, std::string_view next) {
  return std::format("a restart of the Core interrupted mission '{}': {}", left.name, next);
}

// Says it in the log, as a fault and to every client that asks. `waits`: see Api.
void report(Engine& engine, Api& api, const std::string& note, bool waits = false) {
  std::cerr << note << '\n';
  engine.fault(note);
  api.set_restart_note(note, waits);
}

// What a restart that found a mission interrupted has yet to do. All empty: nothing.
struct Aftermath {
  // The mission whose count a slow disk has not written yet, for fall_back to go on with.
  Mission waiting;
  // Why the Core stays idle. The record says so until a mission starts, and every start until then
  // says it again.
  std::string idle;
  std::chrono::steady_clock::time_point flies_without_telemetry_at =
      std::chrono::steady_clock::time_point::max();
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::vector<std::string> telemetry_said_to_be_missing = {};
};

constexpr std::chrono::seconds kLongestWaitForTelemetry{10};

std::string joined(const std::vector<std::string>& names) {
  std::string text;
  for (const std::string& name : names) {
    text += (text.empty() ? "'" : ", '") + name + "'";
  }
  return text;
}

void name_unused_settings(const Config& config, UsedBy way) {
  std::vector<std::string> unused;
  for (const auto& [name, used_by] : kCoreSettings) {
    if (used_by != UsedBy::Both && used_by != way && config.core.contains(name)) {
      unused.emplace_back(name);
    }
  }
  if (!unused.empty()) {
    std::cerr << "core settings that do nothing in a "
              << (way == UsedBy::Served ? "Core that serves the API: " : "headless flight: ")
              << joined(unused) << '\n';
  }
}

// Flies the fallback tree for the mission that a restart interrupted, unless its count could not be
// written, and reports it. Call it once that write has ended.
Aftermath fall_back(Engine& engine, Api& api, const Mission& left, bool counted) {
  std::string idle;  // why the Core stays idle, if it does
  if (!counted) {
    idle =
        "the restarts cannot be counted, as the 'state' folder cannot be written: check its disk";
  } else {
    try {
      idle = engine.fall_back(left) ? "" : "there is no fallback tree";
    } catch (const std::exception& error) {
      idle = error.what();
    }
  }
  const std::string note = restart_note(
      left, idle.empty() ? "the fallback tree took over" : idle + std::string{kStaysIdle});
  report(engine, api, note);
  return {.waiting = {}, .idle = idle.empty() ? "" : note};
}

void fall_back_once_it_has_telemetry(Engine& engine, Api& api, SavedState& state,
                                     const Tree& fallback, Aftermath& after) {
  const std::vector<std::string> missing = engine.required_telemetry_without_value(fallback);
  if (missing.empty() || state.behind() ||
      std::chrono::steady_clock::now() >= after.flies_without_telemetry_at) {
    after = fall_back(engine, api, Mission{after.waiting}, !state.behind());
  } else if (missing != after.telemetry_said_to_be_missing) {
    const bool waits = true;
    const std::string note = restart_note(
        after.waiting, std::format("the fallback tree waits for {}, {} at most, and then flies by "
                                   "itself. A stop or a mission ends the wait",
                                   joined(missing), kLongestWaitForTelemetry));
    if (after.telemetry_said_to_be_missing.empty()) {
      report(engine, api, note, waits);
    } else {
      std::cerr << note << '\n';
      api.set_restart_note(note, waits);
    }
    after.telemetry_said_to_be_missing = missing;
  }
}

// The restart policy. If the last run of the Core ended with a mission or the fallback tree
// flying, says so and flies the fallback tree, unless the Core is to wait, has restarted too often,
// or cannot count its restarts. Nothing else limits them: the container's restart policy has no
// end. So the count is on file before the fallback tree's nodes are made, as one whose constructor
// ends the Core must run out of restarts too.
Aftermath recover(Engine& engine, Api& api, SavedState& state, const Tree& fallback, bool wait,
                  std::chrono::duration<double> patience) {
  std::string note = state.idle_since();
  Mission left = state.interrupted();
  if (note.empty()) {
    if (left.name.empty()) {
      return {};
    }
    ++left.restarts;
    if (wait) {
      note = restart_note(left, "the core setting 'restart' is idle" + std::string{kStaysIdle});
    } else if (left.restarts > SavedState::kMostRestarts) {
      note = restart_note(
          left, std::format("that is restart {} in a row, with less than an hour up between them{}",
                            left.restarts, kStaysIdle));
    } else if (!left.wants_fallback) {
      note = restart_note(left, "it wants no fallback tree" + std::string{kStaysIdle});
    }
  }
  if (!note.empty()) {
    report(engine, api, note);
    return {.waiting = {}, .idle = note};
  }
  state.keep(left, 0);
  Aftermath after{
      .waiting = left,
      .idle = {},
      .flies_without_telemetry_at = std::chrono::steady_clock::now() + kLongestWaitForTelemetry};
  if (!state.settle(patience)) {
    report(engine, api,
           restart_note(left,
                        "the fallback tree waits until the 'state' folder has the count of "
                        "restarts, and then flies by itself. The disk is slow. A stop or a mission "
                        "ends the wait"),
           /*waits=*/true);
  } else {
    fall_back_once_it_has_telemetry(engine, api, state, fallback, after);
  }
  return after;
}

// Goes on from there before each tick. `stopped`: a stop came since the last one.
void go_on(Engine& engine, Api& api, SavedState& state, const Tree& fallback, Aftermath& after,
           bool stopped) {
  if (engine.active()) {
    after = {};  // the fallback tree, or somebody's mission
  } else if (after.waiting.name.empty()) {
    return;
  } else if (stopped) {
    const std::string note = restart_note(after.waiting, "a stop called off the fallback tree");
    std::cerr << note << '\n';
    api.set_restart_note(note, /*waits=*/false);
    after = {};
  } else if (state.settle(std::chrono::seconds{0})) {
    fall_back_once_it_has_telemetry(engine, api, state, fallback, after);
  }
}

// The telemetry key `name`, which the core setting `track` lists.
const Key& tracked_key(const Registry& registry, const std::string& name) {
  for (const IoManifest& platform : registry.ios()) {
    const auto found = std::ranges::find(platform.telemetry, name, &Key::name);
    if (found != platform.telemetry.end()) {
      return *found;
    }
  }
  throw std::runtime_error("core setting 'track': no Io declares telemetry key '" + name + "'");
}

// Adds the track's columns for a value of this type: `name`, or `name.field` for each field of a
// struct, at any depth. A cell is a number, a bool's 0 or 1, so that the file stays one any CSV
// reader takes.
// NOLINTNEXTLINE(misc-no-recursion): as deep as the type
void add_columns(const Type& type, const std::string& name, std::vector<std::string>& columns) {
  if (type.kind == Type::Struct) {
    for (const FieldSpec& field : type.fields) {
      add_columns(field.type, name + "." + field.name, columns);
    }
  } else if (type.kind == Type::Optional) {
    add_columns(type.item.front(), name, columns);
  } else if (type.kind == Type::Int || type.kind == Type::Float || type.kind == Type::Bool) {
    columns.push_back(name);
  } else {
    throw std::runtime_error(
        std::format("core setting 'track': '{}' is a {}, not a number, a bool, or a struct or an "
                    "optional of them",
                    name, type_name(type)));
  }
}

// The track: a row per tick with the time, the values of telemetry keys, and the behavior
// (the node without children) that started running last: whether it is of the `mission` or of the
// `fallback` tree, its path and its type. The core setting `track` lists the keys. A key without a
// value, or with one past its max age, which no node could read either, has empty cells. Without
// the setting there is no such column.
struct Recorder {
  Recorder(const Config& config, const Registry& registry) {
    if (const auto named = config.core.find("track"); named != config.core.end()) {
      for (const Value& name : setting<List>(*named, type_of<std::vector<std::string>>())) {
        const Key& key = tracked_key(registry, std::get<std::string>(name));
        add_columns(key.type, key.name, columns);
        keys.push_back({.key = &key});
      }
    } else {
      std::cerr << "the track has no position: no core setting 'track' lists its keys\n";
    }
  }
  void open(const std::string& path) {
    track.open(path);
    track << "time";
    for (const std::string& column : columns) {
      track << ',' << column;
    }
    track << ",tree,node,behavior\n";
  }
  // Call for the mission, then for the fallback tree.
  void add(const Tree& tree) { trees.push_back(tree); }
  void note(double now, const KeyWritten& written) {
    for (Tracked& tracked : keys) {
      if (tracked.key->name == written.key) {
        tracked.value = written.value;
        tracked.written = now;
      }
    }
  }
  void record(double now, const std::vector<Event>& events) {
    for (const Event& event : events) {
      if (const auto* written = std::get_if<KeyWritten>(&event)) {
        note(now, *written);
      } else if (const auto* changed = std::get_if<StatusChanged>(&event)) {
        const Tree::Node& node = trees[fallback ? 1 : 0].nodes[changed->node];
        if (changed->status == Status::Running && node.children.empty()) {
          behavior =
              std::format("{},{},{}", fallback ? "fallback" : "mission", node.path, node.type);
        }
      } else if (const auto* moved = std::get_if<PhaseChanged>(&event)) {
        fallback = moved->to == Phase::Recovery;
        if (moved->from != Phase::Idle) {
          report(now, *moved);
        }
      } else {
        std::cerr << "fault at " << now << " s: " << std::get<Fault>(event).what << '\n';
      }
    }
    track << now;
    for (const Tracked& tracked : keys) {
      const bool in_force = now - tracked.written <= tracked.key->max_age_s;
      write(tracked.key->type, in_force ? tracked.value.get() : nullptr);
    }
    track << ',' << behavior << '\n';
  }

  void report(double now, const PhaseChanged& ended) {
    const bool mission = ended.from == Phase::Mission;
    const bool completed = ended.cause == Cause::Completed;
    succeeded = mission && completed;
    std::cout << (mission ? "mission" : "fallback") << (completed ? " succeeded" : " failed")
              << " after " << now << " s\n";
  }

  // Call at the end: names each key whose columns are empty all the way down.
  void warn_unwritten() const {
    for (const Tracked& tracked : keys) {
      if (tracked.value == nullptr) {
        std::cerr << "warning: the track has nothing for '" << tracked.key->name
                  << "': it never had a value\n";
      }
    }
  }

  // NOLINTNEXTLINE(misc-no-recursion)
  void write(const Type& type, const Value* value) {
    if (value != nullptr && std::holds_alternative<std::monostate>(*value)) {
      value = nullptr;
    }
    if (type.kind == Type::Optional) {
      write(type.item.front(), value);
    } else if (type.kind == Type::Struct) {
      const auto* fields = std::get_if<poseidon::Record>(value);
      for (std::size_t i = 0; i < type.fields.size(); ++i) {
        write(type.fields[i].type, fields != nullptr ? &(*fields)[i].value : nullptr);
      }
    } else {
      const bool* flag = std::get_if<bool>(value);
      track << ',';
      if (value != nullptr) {
        track << (flag != nullptr ? std::string{*flag ? "1" : "0"} : to_text(*value));
      }
    }
  }

  struct Tracked {
    const Key* key;
    std::shared_ptr<const Value> value = nullptr;  // the latest. Null: it never had one
    double written = 0;
  };

  std::ofstream track;
  std::vector<Tracked> keys;
  std::vector<std::string> columns;  // the keys', in order
  std::vector<Tree> trees;           // the mission, and the fallback tree
  bool fallback = false;             // it is the one that flies
  bool succeeded = false;
  std::string behavior = ",,";  // the last three columns
};

void wait_for_telemetry(Engine& engine, const Tree& tree, FlightClock& clock, Watchdog& watchdog) {
  const auto end = std::chrono::steady_clock::now() + kLongestWaitForTelemetry;
  std::vector<std::string> missing = engine.required_telemetry_without_value(tree);
  if (!missing.empty()) {
    std::cerr << std::format("the mission waits for {}, {} at most\n", joined(missing),
                             kLongestWaitForTelemetry);
  }
  while (!missing.empty() && std::chrono::steady_clock::now() < end) {
    clock.wait();
    watchdog.beat();
    engine.tick(clock.now());
    clock.skip_missed(engine);
    missing = engine.required_telemetry_without_value(tree);
  }
}

// Flies one mission to its end, and the fallback tree after it if it fails. Time is the tick
// count, not the wall clock, so a simulated mission runs as fast as the machine allows. The core
// setting `real_time` flies it by the clock, as a served Core does: an Io with a thread of its own
// can then keep up. Beside the track goes a record of what was flown, for whoever looks up a node
// of the track: the mission, then the fallback tree, with the nodes of each subtree below its use.
bool fly(const Registry& loaded, const Library& library, const Config& config,
         const std::span<char*> paths) {
  const std::string flown = std::string{paths[1]} + ".yaml";
  for (std::size_t read = 0; read < paths.size(); read += 2) {  // the mission, the platform file
    for (const std::string& written : {std::string{paths[1]}, flown}) {
      if (std::filesystem::weakly_canonical(written) ==
          std::filesystem::weakly_canonical(paths[read])) {
        throw std::runtime_error("the flight would overwrite " + written + ", which it reads");
      }
    }
  }
  const std::string platform = paths.size() > 2 ? paths[2] : "";
  if (!config.links.empty()) {
    std::cerr << "the links of the platform file stay closed: only a Core that serves the API "
                 "opens them\n";
  }
  const Registry registry = chosen(loaded, config);
  const TreeDef mission = whole(registry, library, paths[0]);
  Tree tree = checked(compile(mission, registry), paths[0]);
  const auto paced = config.core.find("real_time");
  const bool real_time = paced != config.core.end() && setting<bool>(*paced, Type::Bool);
  Recorder recorder{config, registry};
  recorder.add(tree);
  Watchdog watchdog{config};
  Engine engine{
      registry,
      [&recorder](double now, const std::vector<Event>& events) { recorder.record(now, events); },
      config.ios};
  const Fallback fallback = configure(engine, config, registry, library, platform);
  recorder.add(fallback.tree);
  recorder.open(paths[1]);
  std::ofstream record{flown};
  record << "# What was flown, with the nodes of each subtree below the node that uses it, and "
            "paths for\n"
            "# ids. It is no mission file. To fly it again, fly the mission's own.\n"
         << to_yaml(mission);
  if (mission.wants_fallback && !fallback.tree.nodes.empty()) {
    record << "---\n" << to_yaml(fallback.def);
  }

  FlightClock clock{real_time};
  if (real_time) {
    wait_for_telemetry(engine, tree, clock, watchdog);
  }
  engine.start(std::move(tree));
  while (engine.active()) {
    clock.wait();
    watchdog.beat();
    engine.tick(clock.now());
    clock.skip_missed(engine);
  }
  if (!recorder.track.flush()) {
    throw std::runtime_error(std::string{"cannot write "} + paths[1]);
  }
  std::cout << "track in " << paths[1] << '\n';
  recorder.warn_unwritten();
  return recorder.succeeded;
}

// Set by SIGINT and SIGTERM. Atomic, as the signal may arrive on any thread: the watchdog's or
// one of Zenoh's, while the tick thread reads it.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::atomic<bool> g_ended{false};
static_assert(std::atomic<bool>::is_always_lock_free, "a signal handler may only set a lock-free");

// Serves the API until a signal ends the process: missions start and stop when a client says so.
// Time is a steady clock, ten ticks a second. The file's `core` map names the Core: `id`, a UUID,
// and `name`. A tick that hangs ends the process: see Watchdog. What the next start then does:
// see recover.
void serve(const Registry& loaded, const Library& library,
           const std::map<std::string, std::string>& refused_files, const Config& config,
           const std::string& path) {
  const Registry registry = chosen(loaded, config);
  Identity identity;
  for (const auto& [setting_name, field] :
       {std::pair{"id", &identity.id}, {"name", &identity.name}}) {
    const auto found = config.core.find(setting_name);
    if (found == config.core.end()) {
      throw std::runtime_error(std::string{"the API needs the core setting '"} + setting_name +
                               "'");
    }
    *field = setting<std::string>(*found, Type::String);
  }
  std::vector<Event> happened;
  Watchdog watchdog{config};
  Engine engine{
      registry,
      [&happened](double /*now*/, const std::vector<Event>& events) { happened = events; },
      config.ios};
  // The fallback tree uses the hand-written subtrees only, not what was saved.
  const Tree fallback = configure(engine, config, registry, library, path).tree;
  const auto folder = state_folder(config, path);
  const std::chrono::duration<double> patience{std::min(watchdog.limit() / 2, 1.0)};
  SavedState state{folder.value_or(std::filesystem::path{}), patience};
  const std::uint64_t start = config.links.empty() ? 0 : start_for_links(folder.has_value(), state);
  const bool wait = waits(config);
  MissionLibrary missions{registry, library, folder ? &state : nullptr, refused_files};
  for (const std::string& line : missions.report()) {
    std::cerr << "library: " << line << '\n';
  }
  Api api{registry,
          missions,
          identity,
          roster_of(config, path),
          fallback,
          watchdog.limit(),
          [&watchdog] { watchdog.beat_api(); },
          [&state, patience] { state.settle(patience); }};
  watchdog.beat();  // from here a start that hangs, in a link or a fallback node, is ended
  Team links = team(registry, config, identity, start);
  engine.set_peers(peers_of(links));
  engine.set_team([&links] { return links.peers(); });
  watchdog.beat();
  Aftermath after = recover(engine, api, state, fallback, wait, patience);
  if (!config.links.empty()) {
    state.count_start(start);
  }
  std::signal(SIGINT, [](int /*signal*/) { g_ended = true; });
  std::signal(SIGTERM, [](int /*signal*/) { g_ended = true; });
  std::cout << "serving poseidon/" << identity.id << "/v1\n" << std::flush;
  FlightClock clock{/*real_time=*/true};
  double now = 0;
  const auto put_on_record = [&] {
    if (after.idle.empty()) {
      state.keep(engine.mission(), now);
    } else {
      state.keep_idle(after.idle);
    }
  };
  bool started = false;
  bool behind = false;
  while (!g_ended) {
    clock.wait();
    watchdog.beat();
    go_on(engine, api, state, fallback, after, api.apply(engine));
    now = clock.now();
    engine.tick(now);
    share(links, engine, happened);
    links.look_for_lost();
    if (after.waiting.name.empty()) {
      put_on_record();
    }
    if (state.behind() != behind) {
      behind = !behind;
      const std::string what =
          behind
              ? "cannot write in the 'state' folder, or not in time. The Core keeps trying: until "
                "it can, a restart may not know what flew, and other robots may not notice it"
              : "the 'state' folder is up to date again";
      std::cerr << what << '\n';
      if (behind) {
        engine.fault(what);
      }
    }
    api.publish(now, happened);
    if (std::exchange(started, true)) {
      clock.skip_missed(engine);
    } else {
      clock.skip_start();
    }
  }
  engine.stop();     // the vehicle first: the API may still be busy with a slow save
  engine.tick(now);  // tells every Io that nobody commands any more
  // Told to end, the Core stopped the mission itself: that is no interruption. One that was idle
  // after a restart still is when it comes back.
  put_on_record();
  watchdog.closing();
}

}  // namespace

// poseidon-core <platform.yaml>                       then serves the API on Zenoh until stopped
// poseidon-core                                       loads every plugin and prints the catalog
// poseidon-core <mission.yaml> <track.csv> [<platform.yaml>]   then flies the mission, and exits
//                                                     0 only if the mission itself succeeded
// The plugin directory: see plugin_folder.
// The tree library is $POSEIDON_TREES, or /var/lib/poseidon/trees.
int main(int argc, char** argv) {
  const ControlsEscaped output{std::cout};
  const ControlsEscaped errors{std::cerr};
  try {
    std::cout << "poseidon-core " << version() << '\n';
    const std::span<char*> paths = std::span{argv, static_cast<std::size_t>(argc)}.subspan(1);
    if (paths.size() > 3) {
      throw std::runtime_error(
          "usage: poseidon-core [<platform.yaml> | <mission.yaml> <track.csv> [<platform.yaml>]]");
    }
    // Read before the plugins, as it may name their folder.
    const Config config{paths.size() == 1 || paths.size() == 3 ? paths.back() : ""};
    Registry registry;
    add_composites(registry);
    add_team(registry);
    const std::vector<std::string> refused = load_plugins(plugin_folder(config), registry);
    for (const std::string& error : refused) {
      std::cerr << "plugin refused: " << error << '\n';
    }
    if (!refused.empty()) {
      return 1;  // a Core missing a behavior must not start
    }
    const char* trees = std::getenv("POSEIDON_TREES");
    if (trees != nullptr && !std::filesystem::is_directory(trees)) {
      throw std::runtime_error(std::string{"POSEIDON_TREES is not a directory: "} + trees);
    }
    const std::filesystem::path saved = trees != nullptr ? trees : "/var/lib/poseidon/trees";
    std::map<std::string, std::string> refused_files;
    const Library library = std::filesystem::is_directory(saved)
                                ? load_library(saved, registry, refused_files)
                                : Library{};
    if (paths.size() == 1) {
      name_unused_settings(config, UsedBy::Served);
      serve(registry, library, refused_files, config, paths[0]);
      return 0;
    }
    if (!paths.empty()) {
      name_unused_settings(config, UsedBy::Headless);
      return fly(registry, library, config, paths) ? 0 : 1;
    }
    warn_unprovided(registry);
    for (const NodeManifest& node : registry.nodes()) {
      std::cout << "node " << node.name << '\n';
    }
    for (const auto& [name, tree] : library) {
      std::cout << (tree.interface.empty() ? "mission " : "subtree ") << name << '\n';
    }
    for (const IoManifest& platform : registry.ios()) {
      std::cout << "io " << platform.name << '\n';
    }
    for (const LinkManifest& link : registry.links()) {
      std::cout << "link " << link.name << '\n';
    }
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
