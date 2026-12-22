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
#include <memory>
#include <mutex>
#include <optional>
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
#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/engine/loader.hpp"
#include "poseidon/core/engine/tree.hpp"
#include "poseidon/core/library.hpp"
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
Library load_library(const std::filesystem::path& trees, const Registry& registry) {
  Library library;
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
      if (!added && first->second.refused && !tree.refused) {
        first->second = tree;  // a broken copy beside it must not take its name
      } else if (!added) {
        refused = "a second '" + tree.name + "'";
      }
    }
    if (tree.refused || !refused.empty()) {
      std::cerr << "tree refused: " << file.string() << ": "
                << (tree.refused ? tree.refused->why : refused) << '\n';
    }
  }
  return library;
}

// A tree file with its subtrees expanded: the tree as it is flown.
TreeDef whole(const Registry& registry, const Library& library, const std::string& path) {
  const auto read = from_yaml(slurp(path), registry.types());
  return checked(expand(checked(read, path), library, registry), path);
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

// Every setting the `core` map may hold.
constexpr std::array<std::string_view, 9> kCoreSettings{
    "id",    "name",    "fallback", "max_seconds", "watchdog_seconds",
    "state", "restart", "track",    "plugins"};

// The configuration file: the settings of each Io under its name, and the Core's under `core`.
struct Config {
  explicit Config(const std::string& path)
      : ios{path.empty() ? IoSettings{} : checked(io_settings_from_yaml(slurp(path)), path)},
        core{std::exchange(ios["core"], {})} {
    ios.erase("core");
    for (const auto& entry : core) {
      if (!std::ranges::contains(kCoreSettings, entry.first)) {
        throw std::runtime_error("unknown core setting '" + entry.first + "'");
      }
    }
  }
  IoSettings ios;
  Settings core;
};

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
    if (config.ios.empty() || config.ios.contains(platform.name)) {
      named.add(platform);
    } else {  // said aloud: a mounted adapter the file forgot would otherwise just not run
      std::cerr << "io " << platform.name
                << " is loaded but does not run: the platform file names others\n";
    }
  }
  warn_unprovided(named);
  return named;
}

// Gives the engine the Core's settings that are its own, and returns the fallback tree, empty if
// there is none. `path` is the configuration file: the fallback is a mission file beside it.
Tree configure(Engine& engine, const Config& config, const Registry& registry,
               const Library& library, const std::string& path) {
  Tree fallback;
  for (const auto& entry : config.core) {
    if (entry.first == "fallback") {
      const std::string file =
          std::filesystem::path{path}.replace_filename(setting<std::string>(entry, Type::String));
      fallback = checked(compile(whole(registry, library, file), registry), file);
      engine.set_fallback(fallback);
    } else if (entry.first == "max_seconds") {
      engine.set_time_limit(setting<double>(entry, Type::Float));
    }
  }
  return fallback;
}

// Ends the process when the tick thread stops ticking, or the API's thread stops serving. A node or
// an output that blocks would otherwise leave a Core that commands nothing and stops for nobody,
// while it still looks alive. The abort hands over to what can act: the platform's command timeout
// and the container's restart policy. It looks twice, half the limit apart, so a process that was
// itself suspended and has just woken is not taken for a hung tick: the abort comes 1 to 1.5 limits
// after the last tick. The API's thread has five times as long: it waits for the disk, which may be
// slow, and the mission flies on and can be stopped without it. Make it before the engine. It then
// waits for the first tick, so a slow start is not a hang, and it still watches while the engine
// stops its nodes on the way out.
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

 private:
  static constexpr double kLeast = 5 * kTickSeconds;  // a look must span several ticks
  static constexpr double kMost = 3600;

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
                       Watched{.beats = &api_, .name = "API", .most = 10}};
    while (!ended.wait_for(lock, stop, std::chrono::duration<double>{limit_ / 2},
                           [&stop] { return stop.stop_requested(); })) {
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
  std::jthread thread_;  // last, so it stops before what it reads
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

// The starts in a row that may find a record and fly the fallback tree. The next stays idle.
constexpr int kMostRestarts = 3;
// A Core that has ticked this often since its start stayed up: the count begins again.
constexpr std::int64_t kSteadyTicks = 100;

// What survives a restart of the Core: a file in the `state` folder that names the mission for as
// long as it, or the fallback tree after it, is flying. A start that finds the file knows that a
// mission was interrupted. The file also counts the starts in a row that found it and did not
// stay up, so a tree that ends the Core every time is not flown forever.
class Record {
 public:
  // Reads what the last run left. Without a `state` folder nothing is kept. `restart` is what a
  // start does that finds a record: `fallback`, the default, flies the fallback tree if there is
  // one, `idle` waits.
  Record(const Config& config, const std::string& path) {
    if (const auto policy = config.core.find("restart"); policy != config.core.end()) {
      const auto chosen = setting<std::string>(*policy, Type::String);
      if (chosen != "fallback" && chosen != "idle") {
        throw std::runtime_error("core setting 'restart' must be fallback or idle");
      }
      idle_ = chosen == "idle";
    }
    if (const auto folder = state_folder(config, path)) {
      file_ = *folder / "interrupted";
      // A record that cannot be read, or whose count the Core never writes, is still a record:
      // something was flying.
      if (std::ifstream left{file_}; left) {
        const bool read = static_cast<bool>(std::getline(left >> restarts_ >> std::ws, mission_));
        if (!read || restarts_ < 0 || restarts_ > kMostRestarts) {
          restarts_ = 0;
          mission_ = "unknown";
        }
      }
    }
  }
  [[nodiscard]] const std::string& mission() const { return mission_; }
  [[nodiscard]] int restarts() const { return restarts_; }
  [[nodiscard]] bool idle() const { return idle_; }
  // Makes the file say this. No mission: no file. False if the file could not be changed.
  bool keep(const std::string& mission, int restarts) {
    restarts = mission.empty() ? 0 : restarts;
    if (file_.empty() || (mission == mission_ && restarts == restarts_)) {
      return true;
    }
    mission_ = mission;
    restarts_ = restarts;
    std::error_code failed;
    if (mission.empty()) {
      std::filesystem::remove(file_, failed);
      return !failed;
    }
    // Written whole beside it, then renamed: a Core killed here leaves the old file or the new.
    const std::filesystem::path whole = file_.string() + ".new";
    std::ofstream draft{whole};
    draft << restarts << ' ' << mission << '\n';
    draft.close();
    std::filesystem::rename(whole, file_, failed);
    return draft.good() && !failed;
  }

 private:
  std::filesystem::path file_;  // empty: nothing is kept
  std::string mission_;
  int restarts_ = 0;
  bool idle_ = false;
};

// The restart policy. If the last run of the Core ended with a mission or the fallback tree
// flying, says so as a fault and flies the fallback tree, unless the policy or the count of
// restarts says to stay idle.
void recover(Engine& engine, Record& record) {
  if (record.mission().empty()) {
    return;
  }
  // The count is on file before the fallback tree's nodes are made: a node whose constructor
  // ends the Core must still run out of restarts.
  const std::string mission = record.mission();
  const int restarts = record.restarts() + 1;
  bool kept = restarts > kMostRestarts || record.keep(mission, restarts);
  std::string then = "the Core stays idle";
  if (restarts > kMostRestarts) {
    then = std::format("that is restart {} in a row, so the Core stays idle", restarts);
  } else if (!record.idle() && engine.fall_back()) {
    then = "the fallback tree flies";
  }
  const std::string what =
      std::format("a restart of the Core interrupted mission '{}': {}", mission, then);
  std::cerr << what << '\n';
  engine.fault(what);
  kept = (engine.active() || record.keep("", 0)) && kept;
  if (!kept) {
    engine.fault("cannot write the restart record in the 'state' folder");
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
  } else if (type.kind == Type::Int || type.kind == Type::Float || type.kind == Type::Bool) {
    columns.push_back(name);
  } else {
    throw std::runtime_error(
        std::format("core setting 'track': '{}' is a {}, not a number, a bool or a struct of them",
                    name, type_name(type)));
  }
}

// The track: a row per tick with the time, the values of telemetry keys, and the id and type of the
// behavior (the leaf node) that was running. The fallback tree's ids go on from the
// mission's. The core setting `track` lists the keys. A key without a value, or with one past its
// max age, which no node could read either, has empty cells. Without the setting there is no such
// column.
struct Recorder {
  // The file is made by open, so that a setting that is refused leaves no file. The registry must
  // outlive the recorder.
  Recorder(const Config& config, const Registry& registry) {
    if (const auto named = config.core.find("track"); named != config.core.end()) {
      for (const Value& name : setting<List>(*named, type_of<std::vector<std::string>>())) {
        const Key& key = tracked_key(registry, std::get<std::string>(name));
        const std::size_t before = columns.size();
        add_columns(key.type, key.name, columns);
        keys.push_back({.key = &key, .cells = columns.size() - before});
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
    track << ",node,behavior\n";
  }
  // Call for the mission, then for the fallback tree.
  void add(const Tree& tree) {
    mission_nodes = leaves.size();
    leaves.reserve(leaves.size() + tree.nodes.size());
    for (const Tree::Node& node : tree.nodes) {
      leaves.push_back(node.children.empty() ? node.manifest->name : "");
    }
  }
  void record(double now, const std::vector<Event>& events) {
    for (const Event& event : events) {
      if (const auto* written = std::get_if<KeyWritten>(&event)) {
        for (Tracked& tracked : keys) {
          if (tracked.key->name == written->key) {
            tracked.value = written->value;
            tracked.written = now;
          }
        }
      } else if (const auto* changed = std::get_if<StatusChanged>(&event)) {
        if (changed->status == Status::Running && !leaves[first + changed->node].empty()) {
          behavior = first + changed->node;
        }
      } else if (const auto* started = std::get_if<Started>(&event)) {
        first = started->fallback ? mission_nodes : 0;
      } else {
        std::cerr << "fault at " << now << " s: " << std::get<Fault>(event).what << '\n';
      }
    }
    track << now;
    for (const Tracked& tracked : keys) {
      if (tracked.value && now - tracked.written <= tracked.key->max_age_s) {
        write(*tracked.value);
      } else {
        track << std::string(tracked.cells, ',');
      }
    }
    track << ',' << behavior << ',' << leaves[behavior] << '\n';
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

  // NOLINTNEXTLINE(misc-no-recursion): as deep as the type
  void write(const Value& value) {
    if (const auto* fields = std::get_if<poseidon::Record>(&value)) {
      for (const Field& field : *fields) {
        write(field.value);
      }
      return;
    }
    const bool* flag = std::get_if<bool>(&value);
    track << ',' << (flag != nullptr ? std::string{*flag ? "1" : "0"} : to_text(value));
  }

  struct Tracked {
    const Key* key;
    std::size_t cells;                             // how many columns it has
    std::shared_ptr<const Value> value = nullptr;  // the latest. Null: it never had one
    double written = 0;
  };

  std::ofstream track;
  std::vector<Tracked> keys;
  std::vector<std::string> columns;  // the keys', in order
  std::vector<std::string> leaves;   // by track id. Empty for a node with children
  std::size_t mission_nodes = 0;
  std::size_t first = 0;     // the track id of the running tree's root
  std::size_t behavior = 0;  // the track id of the leaf that started running last
};

// Flies one mission to its end, and the fallback tree after it if it fails. Time is the tick
// count, not the wall clock, so a simulated mission runs as fast as the machine allows. Beside
// the track goes the mission as flown, its subtrees expanded: the tree the track's ids count in.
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
  const Registry registry = chosen(loaded, config);
  const TreeDef mission = whole(registry, library, paths[0]);
  Tree tree = checked(compile(mission, registry), paths[0]);
  Recorder recorder{config, registry};
  std::ofstream{flown} << to_yaml(mission);
  recorder.open(paths[1]);
  recorder.add(tree);
  Watchdog watchdog{config};
  Engine engine{
      registry,
      [&recorder](double now, const std::vector<Event>& events) { recorder.record(now, events); },
      config.ios};
  recorder.add(configure(engine, config, registry, library, platform));

  engine.start(std::move(tree));
  bool succeeded = false;
  std::string_view flying = "mission";
  for (int ticks = 1; engine.active(); ++ticks) {
    watchdog.beat();
    const std::optional<Status> status = engine.tick(ticks * kTickSeconds);
    if (status != Status::Running) {
      succeeded = flying == "mission" && status == Status::Success;
      std::cout << flying << (status == Status::Success ? " succeeded" : " failed") << " after "
                << ticks * kTickSeconds << " s\n";
      flying = "fallback";
    }
  }
  if (!recorder.track.flush()) {
    throw std::runtime_error(std::string{"cannot write "} + paths[1]);
  }
  std::cout << "track in " << paths[1] << '\n';
  recorder.warn_unwritten();
  return succeeded;
}

// Set by SIGINT and SIGTERM. Atomic, as the signal may arrive on any thread: the watchdog's or
// one of Zenoh's, while the tick thread reads it.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::atomic<bool> g_ended{false};
static_assert(std::atomic<bool>::is_always_lock_free, "a signal handler may only set a lock-free");

// Serves the API until a signal ends the process: missions start and stop when a client says so.
// Time is a steady clock, ten ticks a second. The file's `core` map names the Core: `id`, a UUID,
// and `name`. A tick that hangs ends the process: see Watchdog. What the next start then does:
// see Record.
void serve(const Registry& loaded, const Library& library, const Config& config,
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
  const Tree fallback = configure(engine, config, registry, library, path);
  std::optional<FolderStore> store;
  if (const auto folder = state_folder(config, path)) {
    store.emplace(*folder / "library");
  }
  MissionLibrary missions{registry, library, store ? &*store : nullptr};
  for (const std::string& line : missions.report()) {
    std::cerr << "library: " << line << '\n';
  }
  Api api{registry, missions,         identity,
          fallback, watchdog.limit(), [&watchdog] { watchdog.beat_api(); }};
  Record record{config, path};
  watchdog.beat();  // from here a start that hangs, in a fallback node's constructor, is ended
  recover(engine, record);
  std::signal(SIGINT, [](int /*signal*/) { g_ended = true; });
  std::signal(SIGTERM, [](int /*signal*/) { g_ended = true; });
  std::cout << "serving poseidon/" << identity.id << "/v1\n" << std::flush;
  // Tick `due` is due that many periods after the start. A node sees the time its tick really
  // began, so an age or a Timeout counts seconds, not ticks. A tick that runs past its period
  // is reported, and the ticks it ran over are skipped: catching up would send a burst of
  // commands built from one stale reading.
  using Clock = std::chrono::steady_clock;
  const std::chrono::duration<double> period{kTickSeconds};
  const auto begin = Clock::now();
  double now = 0;
  for (std::int64_t due = 1; !g_ended; ++due) {
    std::this_thread::sleep_until(begin + due * period);
    watchdog.beat();
    api.apply(engine);
    now = std::chrono::duration<double>{Clock::now() - begin}.count();
    const std::optional<Status> result = engine.tick(now);
    // The record names what flies: the mission, also while the fallback tree flies after it. It
    // is written before the tick is published, so a mission a client saw running is on record.
    std::string flying = engine.active() ? api.mission() : "";
    if (engine.active() && flying.empty()) {
      flying = record.mission();  // the fallback tree after a restart
    }
    if (!record.keep(flying, due > kSteadyTicks ? 0 : record.restarts())) {
      engine.fault("cannot write the restart record in the 'state' folder");
    }
    api.publish(now, result, happened, engine.active());
    const auto current = static_cast<std::int64_t>((Clock::now() - begin) / period);
    if (current > due) {
      engine.fault(std::format("the tick overran its period: {} skipped", current - due));
      due = current;
    }
  }
  engine.stop();       // the vehicle first: the API may still be busy with a slow save
  engine.tick(now);    // tells every Io that nobody commands any more
  record.keep("", 0);  // told to end, the Core stops the mission itself: nothing was interrupted
}

}  // namespace

// poseidon-core <platform.yaml>                       then serves the API on Zenoh until stopped
// poseidon-core                                       loads every plugin and prints the catalog
// poseidon-core <mission.yaml> <track.csv> [<platform.yaml>]   then flies the mission, and exits
//                                                     0 only if the mission itself succeeded
// The plugin directory: see plugin_folder.
// The tree library is $POSEIDON_TREES, or /var/lib/poseidon/trees.
int main(int argc, char** argv) {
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
    const Library library =
        std::filesystem::is_directory(saved) ? load_library(saved, registry) : Library{};
    if (paths.size() == 1) {
      serve(registry, library, config, paths[0]);
      return 0;
    }
    if (!paths.empty()) {
      return fly(registry, library, config, paths) ? 0 : 1;
    }
    warn_unprovided(registry);
    for (const NodeManifest& node : registry.nodes()) {
      std::cout << "node " << node.name << '\n';
    }
    for (const auto& [name, tree] : library) {
      std::cout << (tree.interface ? "subtree " : "mission ") << name << '\n';
    }
    for (const IoManifest& platform : registry.ios()) {
      std::cout << "io " << platform.name << '\n';
    }
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
