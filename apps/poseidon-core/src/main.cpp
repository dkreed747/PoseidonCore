#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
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
#include "poseidon/core/engine/columns.hpp"
#include "poseidon/core/engine/engine.hpp"
#include "poseidon/core/engine/loader.hpp"
#include "poseidon/core/engine/terminal.hpp"
#include "poseidon/core/engine/tree.hpp"
#include "poseidon/core/library.hpp"
#include "poseidon/core/saved_progress.hpp"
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

Library load_library(const std::filesystem::path& trees, const Registry& registry,
                     std::map<std::string, std::string>& refused_files) {
  Library library;
  std::map<std::string, std::string> files;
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
        first->second = tree;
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

TreeDef whole(const Registry& registry, const Library& library, const std::string& path,
              Arguments arguments, const std::string& advice) {
  const TreeDef read = checked(from_yaml(slurp(path), registry.types()), path);
  for (const Port& port : read.interface) {
    const auto given = arguments.find(port.name);
    if (port.direction == Port::Direction::In && given != arguments.end() &&
        given->second == Value{}) {
      arguments.erase(given);
    }
  }
  auto made = expand(read, library, registry, arguments);
  const bool lacking = std::ranges::any_of(read.interface, [&arguments](const Port& port) {
    return port.direction == Port::Direction::In && port.type.kind != Type::Optional &&
           std::holds_alternative<Unbound>(port.fallback) && !arguments.contains(port.name);
  });
  if (!made && lacking) {
    made.error().push_back(advice);
  }
  return checked(std::move(made), path);
}

Arguments arguments_in(const std::span<char*> words) {
  Arguments arguments;
  for (const std::string_view word : words) {
    const auto read = argument_from_yaml(word);
    if (!read) {
      throw std::runtime_error(read.error());
    }
    if (!arguments.emplace(read->input, read->value.value_or(Value{})).second) {
      throw std::runtime_error(std::format("input '{}' is given twice", read->input));
    }
  }
  return arguments;
}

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

std::string joined(const std::vector<std::string>& names) {
  std::string text;
  for (const std::string& name : names) {
    text += (text.empty() ? "'" : ", '") + name + "'";
  }
  return text;
}

team::Operators operators_of(const Roster& authority) {
  team::Operators operators;
  std::vector<std::string> without;
  for (const auto& [name, role] : authority.principals) {
    if (const auto number = authority.numbers.find(name); number != authority.numbers.end()) {
      operators[number->second] = {.name = name, .role = std::to_underlying(role)};
    } else if (role >= Role::Operator) {
      without.push_back(name);
    }
  }
  if (!without.empty()) {
    throw std::runtime_error(
        "links need a 'number' from 1 to 254 for each operator and supervisor in the authority "
        "file, the same in every robot's. Without one: " +
        joined(without));
  }
  return operators;
}

Team team(const Registry& registry, const Config& config, const Identity& identity,
          const Roster& authority, std::uint64_t start) {
  const auto found = config.core.find("number");
  const bool numbered = found != config.core.end();
  std::int64_t number = 0;
  Id mine;
  team::Operators operators;
  if (!config.links.empty()) {
    constexpr std::int64_t kMost = 254;
    number = numbered ? setting<std::int64_t>(*found, Type::Int) : 0;
    if (number < 1 || number > kMost) {
      throw std::runtime_error(
          "links need the core setting 'number', from 1 to 254 and another one for each robot");
    }
    mine = setting<Id>(*config.core.find("id"), Type::Id);
    operators = operators_of(authority);
  } else if (numbered) {
    std::cerr << "the core setting 'number' does nothing without 'links'\n";
  }
  return {registry,
          config.links,
          {.number = static_cast<std::uint8_t>(number),
           .id = mine,
           .name = identity.name,
           .run = static_cast<std::uint8_t>(start),
           .operators = std::move(operators)},
          [](const std::string& line) { std::cerr << line << '\n'; }};
}

LastOfEachPeer peers_of(const Team& links, double start_of_clock) {
  return [&links, start_of_clock](const PeerKey& wanted) {
    std::vector<PeerValue> all;
    for (team::Heard& heard : links.last_of({.role = wanted.role, .key = wanted.key})) {
      all.push_back({.source = heard.source,
                     .arrival = heard.arrival,
                     .value = std::move(heard.value),
                     .written = heard.written - start_of_clock});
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

void share(Team& links, const Engine& engine, std::uint8_t holder,
           const std::vector<Event>& happened) {
  links.tell_role(engine.role());
  links.tell_reads(engine.keys_read_of_peers());
  links.tell_mission(state_of(engine.mission().phase));
  links.tell_holder(holder);
  for (const Event& event : happened) {
    if (const auto* written = std::get_if<KeyWritten>(&event)) {
      links.tell(written->key, written->value->value());
    }
  }
}

void share_silence(Team& links, const Engine& engine, double start) {
  if (!engine.waits_for_telemetry()) {
    links.tell_silence(
        engine.silent_until().transform([start](double until) { return until + start; }));
  }
}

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

void warn_unprovided(const Registry& registry) {
  for (const std::string& line : unprovided(registry)) {
    std::cerr << "warning: " << line << '\n';
  }
}

Registry chosen(const Registry& loaded, const Config& config) {
  Registry named;
  for (const NodeManifest& node : loaded.nodes()) {
    named.add(node);
  }
  for (const IoManifest& platform : loaded.ios()) {
    if (config.ios.empty() || config.ios.contains(platform.name) || platform.name == kTeamIo) {
      named.add(platform);
    } else {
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

Fallback configure(Engine& engine, const Config& config, const Registry& registry,
                   const Library& library, const std::string& path) {
  Fallback fallback;
  for (const auto& entry : config.core) {
    if (entry.first == "fallback") {
      const std::string file =
          std::filesystem::path{path}.replace_filename(setting<std::string>(entry, Type::String));
      fallback.def = whole(registry, library, file, {},
                           "nothing gives the fallback tree values: write each input a default");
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
  explicit Watchdog(const Config& config) {
    const auto found = config.core.find("watchdog_seconds");
    limit_ = found == config.core.end() ? 2.0 : setting<double>(*found, Type::Float);
    const bool fits = limit_ >= kLeast && limit_ <= kMost;
    if (!fits) {
      throw std::runtime_error("core setting 'watchdog_seconds' must be from 0.5 to 3600");
    }
    thread_ = std::jthread{[this](const std::stop_token& stop) { watch(stop); }};
  }
  [[nodiscard]] double limit() const { return limit_; }
  void beat() { ++tick_; }
  void beat_api() { ++api_; }
  void closing() { closing_ = true; }

 private:
  static constexpr double kLeast = 5 * kTickSeconds;
  static constexpr double kMost = 3600;
  static constexpr int kDiskLooks = 10;

  void watch(const std::stop_token& stop) const {
    std::mutex mutex;
    std::condition_variable_any ended;
    std::unique_lock lock{mutex};
    struct Watched {
      const std::atomic<std::uint64_t>* beats;
      std::string_view name;
      int most;
      std::uint64_t seen = 0;
      int missed = 0;
    };
    std::array watched{Watched{.beats = &tick_, .name = "tick", .most = 2},
                       Watched{.beats = &api_, .name = "API", .most = kDiskLooks}};
    int closing = 0;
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
  std::jthread thread_;
};

class FlightClock {
 public:
  explicit FlightClock(bool real_time) : real_time_{real_time} {}
  [[nodiscard]] double now() const {
    return real_time_ ? std::chrono::duration<double>{Clock::now() - begin_}.count()
                      : static_cast<double>(tick_) * kTickSeconds;
  }
  [[nodiscard]] double start() const {
    return std::chrono::duration<double>{begin_.time_since_epoch()}.count();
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
  if (roster->trust_names) {
    std::cerr << file
              << " says trust_names: whoever reaches this Core commands it under any name\n";
  }
  return *std::move(roster);
}

bool stays_idle(const Config& config) {
  const auto policy = config.core.find("restart");
  if (policy == config.core.end()) {
    return false;
  }
  if (!config.core.contains("state")) {
    throw std::runtime_error(
        "core setting 'restart' needs the core setting 'state', the folder that says what flew");
  }
  const auto chosen = setting<std::string>(*policy, Type::String);
  if (chosen != "resume" && chosen != "idle") {
    throw std::runtime_error("core setting 'restart' must be resume or idle");
  }
  return chosen == "idle";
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

constexpr const char* kUncounted =
    ". This restart could not be counted: check the disk of the 'state' folder";

std::string held_for(const std::vector<std::string>& telemetry) {
  return telemetry.empty() ? ""
                           : std::format(", held at first for {}, {} s at most", joined(telemetry),
                                         Engine::kLongestWaitForTelemetry);
}

constexpr std::int64_t kMostMinutesAgo = 5;

std::string spelled_out(std::int64_t seconds) {
  using std::chrono::days;
  using std::chrono::hours;
  using std::chrono::minutes;
  const std::chrono::seconds time{seconds};
  if (time >= days{2}) {
    return std::format("{} days", floor<days>(time).count());
  }
  if (time >= hours{2}) {
    return std::format("{} h", floor<hours>(time).count());
  }
  return std::format("{} min", floor<minutes>(time).count());
}

std::string too_long_ago(const std::expected<std::int64_t, std::string>& seconds_ago) {
  if (!seconds_ago) {
    return "how long ago cannot be known, as " + seconds_ago.error();
  }
  if (*seconds_ago > kMostMinutesAgo * 60) {
    return std::format(
        "it was last seen flying over {} ago, and after {} min nothing flies by "
        "itself",
        spelled_out(*seconds_ago), kMostMinutesAgo);
  }
  return "";
}

std::string too_many(int restarts) {
  return std::format("that is restart {} in a row, with less than an hour up between them",
                     restarts);
}

class Restart {
 public:
  Restart(Engine& engine, Api& api, SavedState& state, std::function<void()> settle)
      : engine_{&engine}, api_{&api}, state_{&state}, settle_{std::move(settle)} {}

  Mission stay_idle(Mission left, const std::string& why) {
    report(left,
           why + ". The Core stays idle. Start a mission to fly again" + what_a_start_flies(left));
    left.restarts = SavedState::kLeftIdle;
    left.phase = Phase::Mission;
    return left;
  }

  Mission go_on(Mission left, const std::expected<Progress, std::string>& from) {
    const std::string why =
        left.restarts > SavedState::kMostRestarts ? too_many(left.restarts) : resume(left, from);
    if (why.empty()) {
      report(left, "it went on where it was" + held_for(engine_->telemetry_waited_for()));
      return {};
    }
    left.phase = Phase::Recovery;
    left.restarts = 0;
    return fall_back(left, why);
  }

  Mission fall_back(const Mission& left, const std::string& why = "") {
    if (left.restarts > SavedState::kMostRestarts) {
      return stay_idle(left, too_many(left.restarts));
    }
    const std::string before = why.empty() ? "" : why + ", and ";
    if (!left.wants_fallback) {
      return stay_idle(left, before + "it wants no fallback tree");
    }
    const std::string uncounted = counts(left) ? "" : kUncounted;
    try {
      if (!engine_->fall_back(left, why.empty() ? "it failed before the last restart of the Core, "
                                                  "and why is not known any more"
                                                : "a restart of the Core interrupted it")) {
        return stay_idle(left, before + "there is no fallback tree");
      }
    } catch (const std::exception& error) {
      return stay_idle(left, before + error.what());
    }
    report(left, before + "the fallback tree took over" +
                     held_for(engine_->telemetry_waited_for()) + uncounted +
                     what_a_start_flies(left));
    return {};
  }

 private:
  bool counts(const Mission& left, std::shared_ptr<const Progress> from = nullptr) {
    state_->keep(left, 0, std::move(from));
    if (!state_->behind()) {
      settle_();
    }
    return !state_->behind();
  }

  std::string resume(const Mission& left, const std::expected<Progress, std::string>& from) {
    if (!from) {
      return from.error();
    }
    return counts(left, std::make_shared<const Progress>(*from))
               ? api_->resume(*engine_, *from, left.restarts)
               : "what is on record may be old";
  }

  [[nodiscard]] std::string what_a_start_flies(const Mission& left) const {
    if (!left.edits) {
      return "";
    }
    const auto& mission = api_->flew();
    return mission ? std::format(". `poseidon start {}` flies it with its edits", *mission)
                   : ". A start flies it without its edits";
  }

  void report(const Mission& left, const std::string& next) {
    const std::string note =
        std::format("a restart of the Core interrupted mission '{}'{}: {}", left.name,
                    left.edits ? ", edited since its save" : "", next);
    std::cerr << note << '\n';
    engine_->fault(note);
    api_->set_restart_note(note);
  }

  Engine* engine_;
  Api* api_;
  SavedState* state_;
  std::function<void()> settle_;
};

Mission recover(Restart restart, const SavedState& state,
                const std::expected<Progress, std::string>& from, bool idle) {
  Mission left = state.interrupted();
  if (left.name.empty()) {
    return {};
  }
  if (left.restarts == SavedState::kLeftIdle) {
    return restart.stay_idle(left, "an earlier start left it idle, and its log says why");
  }
  ++left.restarts;
  if (idle) {
    return restart.stay_idle(left, "the core setting 'restart' is idle");
  }
  if (const std::string why = too_long_ago(state.interrupted_seconds_ago()); !why.empty()) {
    return restart.stay_idle(left, why);
  }
  return left.phase == Phase::Mission ? restart.go_on(left, from) : restart.fall_back(left);
}

const Key& tracked_key(const Registry& registry, const std::string& name) {
  for (const IoManifest& platform : registry.ios()) {
    const auto found = std::ranges::find(platform.telemetry, name, &Key::name);
    if (found != platform.telemetry.end()) {
      return *found;
    }
  }
  throw std::runtime_error("core setting 'track': no Io declares telemetry key '" + name + "'");
}

void refuse_unwritable(const std::string& path) {
  const bool is_new = !std::filesystem::exists(std::filesystem::symlink_status(path));
  if (!std::ofstream{path, std::ios::app}) {
    throw std::runtime_error("cannot write " + path);
  }
  if (is_new) {
    std::filesystem::remove(path);
  }
}

void flush(std::ofstream& file, const std::string& path) {
  if (!file.flush()) {
    throw std::runtime_error("cannot write " + path);
  }
}

struct Recorder {
  Recorder(const Config& config, const Registry& registry) {
    if (const auto named = config.core.find("track"); named != config.core.end()) {
      for (const Value& name : setting<List>(*named, type_of<std::vector<std::string>>())) {
        const Key& key = tracked_key(registry, std::get<std::string>(name));
        try {
          columns += csv_columns_after_comma(key.name, key.type);
        } catch (const std::exception& error) {
          throw std::runtime_error(std::format("core setting 'track': {}", error.what()));
        }
        keys.push_back({.key = &key});
      }
    } else {
      std::cerr << "the track has no position: no core setting 'track' lists its keys\n";
    }
  }
  void open(const std::string& path) {
    track.open(path);
    track << "time" << columns << ",tree,node,behavior\n";
    flush(track, path);
  }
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
      } else if (const auto* fault = std::get_if<Fault>(&event)) {
        std::cerr << "fault at " << now << " s: " << fault->what << '\n';
      }
    }
    track << now;
    for (const Tracked& tracked : keys) {
      const bool in_force = tracked.value && now - tracked.written <= tracked.key->max_age_s;
      track << csv_cells_after_comma(tracked.key->type,
                                     in_force ? &tracked.value->value() : nullptr);
    }
    track << ',' << behavior << '\n';
  }

  void report(double now, const PhaseChanged& ended) {
    const bool mission = ended.from == Phase::Mission;
    const bool completed = ended.cause == Cause::Completed;
    succeeded = mission && completed;
    std::cout << (mission ? "mission" : "fallback") << (completed ? " succeeded" : " failed")
              << " after " << now << " s" << why(ended) << '\n';
    for (const auto& [port, value] : ended.outputs) {
      std::cout << std::format("output {}={}\n", port, to_text(value));
    }
  }

  [[nodiscard]] std::string why(const PhaseChanged& ended) const {
    if (!ended.error) {
      return "";
    }
    std::string node;
    if (ended.error->node) {
      const Tree& tree = trees.at(ended.from == Phase::Recovery ? 1 : 0);
      const Tree::Node& failed = tree.nodes.at(*ended.error->node);
      node = std::format(": node {} ({})", failed.path, failed.type);
    }
    return ended.error->what.empty() ? node : node + ": " + ended.error->what;
  }

  void warn_unwritten() const {
    for (const Tracked& tracked : keys) {
      if (tracked.value == nullptr) {
        std::cerr << "warning: the track has nothing for '" << tracked.key->name
                  << "': it never had a value\n";
      }
    }
  }

  struct Tracked {
    const Key* key;
    std::shared_ptr<const Stored> value = nullptr;
    double written = 0;
  };

  std::ofstream track;
  std::vector<Tracked> keys;
  std::string columns;
  std::vector<Tree> trees;
  bool fallback = false;
  bool succeeded = false;
  std::string behavior = ",,";
};

void wait_for_telemetry(Engine& engine, const Tree& tree, FlightClock& clock, Watchdog& watchdog) {
  const std::chrono::duration<double> longest{Engine::kLongestWaitForTelemetry};
  const auto end = std::chrono::steady_clock::now() + longest;
  std::vector<std::string> missing = engine.required_telemetry_without_value(tree);
  if (!missing.empty()) {
    std::cerr << std::format("the mission waits for {}, {} at most\n", joined(missing), longest);
  }
  while (!missing.empty() && std::chrono::steady_clock::now() < end) {
    clock.wait();
    watchdog.beat();
    engine.tick(clock.now());
    clock.skip_missed(engine);
    missing = engine.required_telemetry_without_value(tree);
  }
}

bool fly(const Registry& loaded, const Library& library, const Config& config,
         const std::span<char*> paths, const Arguments& arguments) {
  const std::string flown = std::string{paths[1]} + ".yaml";
  for (std::size_t read = 0; read < paths.size(); read += 2) {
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
  const TreeDef mission = whole(registry, library, paths[0], arguments,
                                "give each input its value after the files: input=value");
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
  refuse_unwritable(paths[1]);
  std::ofstream record{flown};
  record << "# What was flown, with the nodes of each subtree below the node that uses it, and "
            "paths for\n"
            "# ids. It is no mission file. To fly it again, fly the mission's own.\n"
         << to_yaml(mission);
  if (mission.wants_fallback && !fallback.tree.nodes.empty()) {
    record << "---\n" << to_yaml(fallback.def);
  }
  flush(record, flown);
  recorder.open(paths[1]);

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
  flush(recorder.track, paths[1]);
  std::cout << "track in " << paths[1] << '\n';
  recorder.warn_unwritten();
  return recorder.succeeded;
}

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::atomic<bool> g_ended{false};
static_assert(std::atomic<bool>::is_always_lock_free, "a signal handler may only set a lock-free");

Identity identity_of(const Config& config) {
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
  return identity;
}

void say_whether_behind(bool behind, Engine& engine) {
  const std::string what =
      behind ? "cannot write in the 'state' folder, or not in time. The Core keeps trying: until "
               "it can, a restart may not know what flew, and other robots may not notice it"
             : "the 'state' folder is up to date again";
  std::cerr << what << '\n';
  if (behind) {
    engine.fault(what);
  }
}

void serve(const Registry& loaded, const Library& library,
           const std::map<std::string, std::string>& refused_files, const Config& config,
           const std::string& path) {
  const Registry registry = chosen(loaded, config);
  const Identity identity = identity_of(config);
  std::vector<Event> happened;
  Watchdog watchdog{config};
  Engine engine{
      registry,
      [&happened](double /*now*/, const std::vector<Event>& events) { happened = events; },
      config.ios};
  const Fallback fallback = configure(engine, config, registry, library, path);
  const auto folder = state_folder(config, path);
  std::signal(SIGINT, [](int /*signal*/) { g_ended = true; });
  std::signal(SIGTERM, [](int /*signal*/) { g_ended = true; });
  if (!folder && !config.links.empty()) {
    throw std::runtime_error(
        "links need the core setting 'state', a folder where this Core counts its starts");
  }
  const std::chrono::duration<double> patience{std::min(watchdog.limit() / 2, 1.0)};
  SavedState state{folder.value_or(std::filesystem::path{}), patience};
  const std::uint64_t start = state.next_start();
  const bool idles = stays_idle(config);
  MissionLibrary missions{registry, library, folder ? &state : nullptr, refused_files};
  for (const std::string& line : missions.report()) {
    std::cerr << "library: " << line << '\n';
  }
  const Roster authority = roster_of(config, path);
  const auto left_at = state.interrupted_progress();
  Api api{registry,
          missions,
          library,
          identity,
          authority,
          fallback,
          watchdog.limit(),
          [&watchdog] { watchdog.beat_api(); },
          [&state, patience] { state.settle(patience); },
          state.interrupted(),
          left_at};
  watchdog.beat();
  Team links = team(registry, config, identity, authority, start);
  engine.set_team([&links] { return links.peers(); });
  watchdog.beat();
  const auto settle = [&] {
    state.settle(patience);
    watchdog.beat();
  };
  Mission idle = recover({engine, api, state, settle}, state, left_at, idles);
  state.count_start(start);
  std::cout << "serving poseidon/" << identity.id << "/v1\n";
  FlightClock clock{/*real_time=*/true};
  engine.set_peers(peers_of(links, clock.start()));
  double now = 0;
  LatestProgress progress;
  const auto put_on_record = [&] {
    if (engine.active()) {
      idle = {};
    }
    state.keep(idle.name.empty() ? engine.mission() : idle, now,
               folder ? progress.after(engine, happened, now) : nullptr);
  };
  bool started = false;
  bool behind = false;
  while (!g_ended) {
    clock.wait();
    watchdog.beat();
    api.apply(engine);
    now = clock.now();
    engine.tick(now);
    const auto holder = authority.numbers.find(api.holder());
    share(links, engine, holder == authority.numbers.end() ? 0 : holder->second, happened);
    share_silence(links, engine, clock.start());
    links.look_for_lost();
    put_on_record();
    if (state.behind() != behind) {
      behind = !behind;
      say_whether_behind(behind, engine);
    }
    api.publish(now, happened, engine.world_in_order_of_declared_keys());
    if (std::exchange(started, true)) {
      clock.skip_missed(engine);
    } else {
      clock.skip_start();
    }
  }
  engine.stop();
  engine.tick(now);
  put_on_record();
  watchdog.closing();
}

}  // namespace

int main(int argc, char** argv) {
  const EscapedLines output{std::cout};
  const EscapedLines errors{std::cerr};
  try {
    std::cout << "poseidon-core " << version() << '\n';
    const std::span<char*> words = std::span{argv, static_cast<std::size_t>(argc)}.subspan(1);
    const auto first_value =
        std::ranges::find_if(words, [](const std::string_view word) { return word.contains('='); });
    const std::span<char*> paths{words.begin(), first_value};
    const std::span<char*> values{first_value, words.end()};
    if (paths.size() > 3 || (!values.empty() && paths.size() < 2)) {
      throw std::runtime_error(
          "usage: poseidon-core [<platform.yaml> | <mission.yaml> <track.csv> [<platform.yaml>] "
          "[<input>=<value>]...]");
    }
    const Arguments arguments = arguments_in(values);
    const Config config{paths.size() == 1 || paths.size() == 3 ? paths.back() : ""};
    Registry registry;
    add_composites(registry);
    add_team(registry);
    const std::vector<std::string> refused = load_plugins(plugin_folder(config), registry);
    for (const std::string& error : refused) {
      std::cerr << "plugin refused: " << error << '\n';
    }
    if (!refused.empty()) {
      return 1;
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
      return fly(registry, library, config, paths, arguments) ? 0 : 1;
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
