#include "poseidon/core/api.hpp"

#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <format>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>
#include <zenoh.hxx>

#include "poseidon/core/api/call.hpp"
#include "poseidon/core/api/catalog.hpp"
#include "poseidon/core/api/commands.hpp"
#include "poseidon/core/api/exchange.hpp"
#include "poseidon/core/api/failure.hpp"
#include "poseidon/core/api/flight.hpp"
#include "poseidon/core/api/proofs.hpp"
#include "poseidon/core/api/replies.hpp"
#include "poseidon/core/api/reply.hpp"
#include "poseidon/core/api/trees.hpp"
#include "poseidon/core/api/values.hpp"
#include "poseidon/core/authority.hpp"
#include "poseidon/core/engine/failure_recorder.hpp"
#include "poseidon/triton/principal.hpp"
#include "poseidon/triton/v1/triton.pb.h"

// https://github.com/eclipse-zenoh/zenoh/pull/2934
// NOLINTNEXTLINE(readability-identifier-length)
extern "C" [[gnu::visibility("default")]] int setsockopt(int fd, int level, int optname,
                                                         const void* optval,
                                                         socklen_t optlen) noexcept {
  if (level == SOL_SOCKET && optname == SO_LINGER) {
    return 0;
  }
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
  return static_cast<int>(syscall(SYS_setsockopt, fd, level, optname, optval, optlen));
}

namespace poseidon {
namespace {
namespace msg = triton::v1;
using api::Exchange;
using api::invalid;
using api::refuse;

constexpr double kSummaryPeriod = 1.0;
constexpr std::chrono::milliseconds kPatience{100};

std::recursive_mutex& handover() {
  static std::recursive_mutex lock;
  return lock;
}
void hand_over() { const std::scoped_lock seen{handover()}; }

zenoh::Session open(double watchdog_seconds) {
  setenv("ZENOH_RUNTIME", "(rx: (worker_threads: 16), tx: (worker_threads: 16))", 0);
  zenoh::init_log_from_env_or("error");
  zenoh::Config config = std::getenv("ZENOH_CONFIG") != nullptr ? zenoh::Config::from_env()
                                                                : zenoh::Config::create_default();
  const double wait = std::min(watchdog_seconds / 2, 5.0);
  config.insert_json5("transport/link/tx/queue/congestion_control/block/wait_before_close",
                      std::format("{:.0f}", wait * 1e6));
  config.insert_json5("transport/link/rx/max_message_size", "16777216");
  return zenoh::Session::open(std::move(config));
}

zenoh::Session::QueryableOptions complete() {
  zenoh::Session::QueryableOptions options;
  options.complete = true;
  return options;
}

struct TickSide {
  TickSide(const Registry& registry, std::uint32_t boot, const Tree& fallback,
           const zenoh::Session& session, const std::string& prefix,
           std::shared_ptr<Exchange> meeting)
      : flight{boot, fallback},
        recorder{registry},
        exchange{std::move(meeting)},
        summaries{publisher(session, prefix + "status/summary", msg::Summary{})},
        events{publisher(session, prefix + "status/events", msg::ChangeEventBatch{})} {}

  static zenoh::Publisher publisher(const zenoh::Session& session, const std::string& key,
                                    const google::protobuf::Message& message) {
    zenoh::Session::PublisherOptions options;
    options.encoding = api::encoding(message);
    return session.declare_publisher(zenoh::KeyExpr{key}, std::move(options));
  }

  void apply(Engine& engine) {
    while (!flight.changed()) {
      auto order = exchange->take();
      if (!order) {
        break;
      }
      order->taken = flight.apply(engine, std::move(order->command), order->principal);
      taken.push_back(*std::move(order));
    }
  }

  [[nodiscard]] std::shared_ptr<const msg::GetMissionStateReply> snapshot() const {
    auto now = std::make_shared<msg::GetMissionStateReply>();
    flight.show(*now);
    return now;
  }
  void record(double now, const std::vector<Event>& happened) {
    recorder.record(now, happened);
    if (const auto& last = recorder.last_failure();
        last && (!last_failure || last_failure->record != last)) {
      last_failure = std::make_shared<const api::Failure>(last, flight.summary().library_id(),
                                                          flight.summary().revision(),
                                                          std::chrono::system_clock::now());
    }
  }
  void publish(double now, const msg::ChangeEventBatch& batch, std::vector<Latest> world) {
    if (batch.events_size() > 0) {
      events.put(batch.SerializeAsString());
    }
    const msg::Summary& summary = flight.summary();
    if (summary.state() != published.state() ||
        summary.fallback_active() != published.fallback_active() ||
        summary.holder() != published.holder() || summary.lease() != published.lease() ||
        now - summarized >= kSummaryPeriod) {
      summaries.put(summary.SerializeAsString());
      published = summary;
      summarized = now;
    }
    const bool changed = batch.events_size() > 0 || !taken.empty() || !exchange->snapshot();
    exchange->publish(std::exchange(taken, {}), changed ? snapshot() : nullptr,
                      std::make_shared<api::World>(batch.tick(), std::move(world), last_failure));
  }

  api::Flight flight;
  FailureRecorder recorder;
  std::shared_ptr<const api::Failure> last_failure;
  std::vector<api::Order> taken;
  msg::Summary published;
  double summarized = -std::numeric_limits<double>::infinity();
  std::shared_ptr<Exchange> exchange;
  zenoh::Publisher summaries;
  zenoh::Publisher events;
};

struct ApiSide {
  template <class Reply>
  using Then = std::move_only_function<void(const api::Taken&, Reply&)>;
  template <class Reply>
  struct Step {
    api::Command command;
    Then<Reply> then;
  };

  ApiSide(const Registry& nodes, MissionLibrary& library, const Library& hand_written,
          const TreeDef& fallback, const api::Catalog& about, Roster roster,
          const zenoh::Session& network, std::string keys, std::shared_ptr<Exchange> meeting,
          std::function<void()> beat, std::function<void()> on_record, const Mission& left,
          const std::expected<Progress, std::string>& left_at)
      : registry{&nodes},
        catalog{&about},
        library{&library},
        trees{nodes, library, fallback, hand_written},
        values{nodes, about.boot()},
        flew{trees.take_up(left)},
        interrupted{trees.interrupted(flew, left_at)},
        proofs{std::make_shared<api::Proofs>(roster.keys)},
        authority{std::move(roster), std::chrono::steady_clock::now()},
        exchange{std::move(meeting)},
        recorded{std::move(on_record)},
        prefix{std::move(keys)},
        session{&network} {
    declare_stop();
    declare_identity();
    command<From::Anyone>(&ApiSide::control, Exchange::Turn::First);
    read<msg::RenewControlRequest, msg::RenewControlReply>(*this, &ApiSide::renew);
    read<msg::ListNodesRequest, msg::ListNodesReply>(*catalog, &api::Catalog::nodes);
    read<msg::ListTypesRequest, msg::ListTypesReply>(*catalog, &api::Catalog::types);
    read<msg::ListKeysRequest, msg::ListKeysReply>(*catalog, &api::Catalog::keys);
    read<msg::ReadKeysRequest, msg::ReadKeysReply>(*this, &ApiSide::read_keys);
    read<msg::ListSavedTreesRequest, msg::ListSavedTreesReply>(trees, &api::Trees::list);
    read<msg::GetSavedTreeRequest, msg::GetSavedTreeReply>(trees, &api::Trees::file);
    read<msg::CheckTreeRequest, msg::CheckTreeReply>(trees, &api::Trees::check);
    read<msg::GetTreeRequest, msg::GetTreeReply>(trees, &api::Trees::get);
    command(&ApiSide::edit);
    command(&ApiSide::start);
    command(&ApiSide::save);
    command(&ApiSide::remove);
    command(&ApiSide::clean);
    read<msg::GetMissionStateRequest, msg::GetMissionStateReply>(*this, &ApiSide::state);
    read<msg::GetFailureRequest, msg::GetFailureReply>(*this, &ApiSide::last_failure);
    thread = std::jthread{
        [this, beat = std::move(beat)](const std::stop_token& ended) { answer(ended, beat); }};
  }
  ApiSide(const ApiSide&) = delete;
  ApiSide& operator=(const ApiSide&) = delete;
  ApiSide(ApiSide&&) = delete;
  ApiSide& operator=(ApiSide&&) = delete;
  ~ApiSide() {
    thread.request_stop();
    thread.join();
    operations.clear();
    exchange->close();
  }

  void answer(const std::stop_token& ended, const std::function<void()>& beat) {
    while (!ended.stop_requested()) {
      beat();
      try {
        if (auto work = exchange->next(ended, kPatience)) {
          (*work)();
        }
        announce({});
      } catch (const std::exception& error) {
        std::cerr << "api: a request failed: " << error.what() << '\n';
      } catch (...) {
        std::cerr << "api: a request failed\n";
      }
    }
  }

  void listen(const std::string& key, auto callback) {
    const std::scoped_lock making{handover()};
    operations.push_back(session->declare_queryable(
        zenoh::KeyExpr{key},
        [callback = std::move(callback)](const zenoh::Query& query) {
          hand_over();
          callback(query);
          hand_over();
        },
        [] { hand_over(); }, complete()));
  }
  template <class Request, class Reply, class Handle>
  void declare(Exchange::Turn turn, Handle handle) {
    const std::string key = prefix + api::Call<Request, Reply>::label().key();
    listen(key, [exchange = exchange, proofs = proofs, handle, turn, key,
                 operation = operations.size()](const zenoh::Query& query) {
      api::Call<Request, Reply> call{query.clone(), key};
      if (!call.fits()) {
        return;
      }
      const std::size_t bytes = call.bytes();
      std::string principal = proven_in(*proofs, call, call.first_header());
      if (!exchange->receive(
              {.operation = operation,
               .bytes = bytes,
               .turn = turn,
               .principal = std::move(principal),
               .answer = [handle, call = std::move(call)](std::uint64_t stops) mutable {
                 if (call.read()) {
                   handle(std::move(call), stops);
                 }
               }})) {
        api::Call<Request, Reply>{query.clone(), key}.refuse(
            msg::RESULT_CODE_BUSY, "too many requests wait for this Core: ask again");
      }
    });
  }
  void declare_stop() {
    using Stop = api::Call<msg::StopMissionRequest, msg::StopMissionReply>;
    const std::string key = prefix + Stop::label().key();
    listen(key, [exchange = exchange, recorded = recorded, proofs = proofs,
                 key](const zenoh::Query& query) {
      Stop call{query.clone(), key};
      call.read_or_clear();
      const std::size_t bytes = call.bytes();
      std::string principal = proven_in(*proofs, call, call.request.header());
      if (!triton::is_principal(principal)) {
        principal.clear();
      }
      exchange->stop({.command = api::Stop{},
                      .principal = std::move(principal),
                      .finish =
                          [call = std::move(call), recorded, proofs](const auto& taken) mutable {
                            recorded();
                            call.reply.set_outcome(taken.effect);
                            send(*proofs, call);
                          },
                      .taken = {},
                      .bytes = bytes});
    });
  }

  void declare_identity() {
    using Identity = api::Call<msg::GetIdentityRequest, msg::GetIdentityReply>;
    const std::string key = prefix + Identity::label().key();
    msg::GetIdentityReply known;
    catalog->identity({}, known);
    listen(key, [known = std::move(known), proofs = proofs, key](const zenoh::Query& query) {
      Identity call{query.clone(), key};
      if (call.fits() && call.read() && has_id(call)) {
        call.reply = known;
        send(*proofs, call);
      }
    });
  }

  static std::string doubt(api::Proofs& proofs, const auto& call,
                           const msg::RequestHeader& header) {
    return header.principal().empty()
               ? std::string{}
               : proofs.doubt(call.key, header, call.payload(), std::chrono::steady_clock::now());
  }
  static std::string proven_in(api::Proofs& proofs, const auto& call,
                               const msg::RequestHeader& header) {
    return doubt(proofs, call, header).empty() ? header.principal() : std::string{};
  }
  static void send(api::Proofs& proofs, auto& call) {
    const msg::RequestHeader& asked = call.request.header();
    const std::string newest = proofs.newest(std::chrono::steady_clock::now());
    if (!asked.principal().empty() && asked.challenge() != newest) {
      call.reply.mutable_header()->set_challenge(newest);
    }
    call.send();
  }
  bool is_proven(auto& call) {
    const std::string why = doubt(*proofs, call, call.request.header());
    if (!why.empty()) {
      refuse(*call.reply.mutable_header(), msg::RESULT_CODE_UNPROVEN, why);
      send(*proofs, call);
    }
    return why.empty();
  }

  static bool has_id(auto& call) {
    if (call.request.header().request_id().size() == 16) {
      return true;
    }
    call.refuse(msg::RESULT_CODE_INVALID_ARGUMENT, "the header needs a request_id of 16 bytes");
    return false;
  }

  Authority::Time caught_up() {
    const Authority::Time now = std::chrono::steady_clock::now();
    authority.heard(authority.holder(), exchange->heard(authority.holder()));
    authority.alone_from(exchange->alone_from());
    return now;
  }

  void attempt(auto& reply, const auto& work) {
    library->begin_request();
    try {
      work();
    } catch (const NotNow& error) {
      reply.Clear();
      refuse(*reply.mutable_header(), msg::RESULT_CODE_NOT_WRITABLE, error.what());
    }
  }

  template <class Request, class Reply, class Subject, class Handle>
  void read(Subject& subject, Handle handle) {
    declare<Request, Reply>(
        Exchange::Turn::Any,
        [this, &subject, handle](api::Call<Request, Reply> call, std::uint64_t /*stops*/) {
          constexpr bool kRenews = std::is_same_v<Request, msg::RenewControlRequest>;
          if (has_id(call) && (!kRenews || is_proven(call))) {
            attempt(call.reply, [&] { (subject.*handle)(call.request, call.reply); });
            send(*proofs, call);
          }
        });
  }

  enum class From : std::uint8_t { Anyone, Holder };
  template <From from = From::Holder, class Request, class Reply>
  void command(std::optional<Step<Reply>> (ApiSide::*handle)(const Request&, Reply&),
               Exchange::Turn turn = Exchange::Turn::Command) {
    static_assert(api::NeedControl::kHas<Request> == (from == From::Holder));
    declare<Request, Reply>(
        turn, [this, handle](api::Call<Request, Reply> call, std::uint64_t stops) {
          if (!has_id(call) || !is_proven(call)) {
            return;
          }
          const std::string principal = call.request.header().principal();
          std::string asked = principal + call.request.header().request_id() + call.key;
          if (const std::string* before = replies.find(asked)) {
            call.reply.ParseFromString(*before);
            send(*proofs, call);
            return;
          }
          if (!proofs->first_use(principal, call.payload())) {
            call.refuse(msg::RESULT_CODE_UNPROVEN,
                        "this request came before and was answered: ask anew");
            return;
          }
          if constexpr (from == From::Holder) {
            const std::string why = authority.refused(principal, caught_up(), call.label().key());
            if (!why.empty()) {
              call.refuse(msg::RESULT_CODE_PERMISSION_DENIED, why);
              return;
            }
          }
          std::optional<Step<Reply>> step;
          attempt(call.reply, [&] { step = (this->*handle)(call.request, call.reply); });
          if (!step) {
            conclude(std::move(asked), call);
            return;
          }
          exchange->send({.command = std::move(step->command),
                          .principal = principal,
                          .stops = stops,
                          .finish =
                              [this, then = std::move(step->then), asked = std::move(asked),
                               call = std::move(call)](const api::Taken& taken) mutable {
                                then(taken, call.reply);
                                conclude(std::move(asked), call);
                              },
                          .taken = {}});
        });
  }
  void conclude(std::string asked, auto& call) {
    const msg::ResultCode code = call.reply.header().code();
    if (code == msg::RESULT_CODE_OK || code == msg::RESULT_CODE_STOPPED) {
      replies.keep(std::move(asked), call.reply.SerializeAsString());
    }
    send(*proofs, call);
  }

  std::optional<Step<msg::EditTreeReply>> edit(const msg::EditTreeRequest& request,
                                               msg::EditTreeReply& reply) {
    const std::uint32_t flying = api::running(exchange->snapshot()->summary());
    auto made = trees.edit(request, reply, flying);
    if (!made) {
      return std::nullopt;
    }
    const std::uint32_t mission = request.library_id();
    api::Edit live{
        .library_id = mission, .revision = made->draft.revision, .tree = std::move(made->tree)};
    Then<msg::EditTreeReply> then = [this, mission, draft = std::move(made->draft)](
                                        const api::Taken& taken,
                                        msg::EditTreeReply& answer) mutable {
      if (taken.code != msg::RESULT_CODE_OK) {
        refuse(*answer.mutable_header(), taken.code, taken.why);
        answer.clear_assigned();
        return;
      }
      if (taken.effect == msg::OUTCOME_APPLIED) {
        recorded();
      }
      answer.set_live(taken.effect == msg::OUTCOME_APPLIED);
      answer.set_revision(draft.revision);
      trees.keep(mission, std::move(draft));
    };
    if (flying != mission) {
      then({}, reply);
      return std::nullopt;
    }
    return Step<msg::EditTreeReply>{.command = std::move(live), .then = std::move(then)};
  }

  // NOLINTNEXTLINE(readability-make-member-function-const)
  std::optional<Step<msg::StartMissionReply>> start(const msg::StartMissionRequest& request,
                                                    msg::StartMissionReply& reply) {
    const auto mission = trees.draft(request.library_id(), *reply.mutable_header());
    if (!mission) {
      return std::nullopt;
    }
    trees.refuse_during_a_change(*mission, request.library_id(), 0);
    reply.set_revision(mission->revision);
    auto arguments = trees.arguments(request, *reply.mutable_header());
    if (!arguments) {
      return std::nullopt;
    }
    auto tree = trees.fly(*mission, *arguments);
    if (!tree) {
      invalid(*reply.mutable_header(), tree.error());
      return std::nullopt;
    }
    return Step<msg::StartMissionReply>{
        .command = api::Start{.library_id = request.library_id(),
                              .revision = mission->revision,
                              .tree = *std::move(tree),
                              .arguments = trees.show(request.library_id(), *arguments)},
        .then = [this, arguments = *std::move(arguments)](const api::Taken& taken,
                                                          msg::StartMissionReply& answer) mutable {
          recorded();
          if (taken.code != msg::RESULT_CODE_OK) {
            refuse(*answer.mutable_header(), taken.code, taken.why);
            answer.set_active_library_id(taken.running);
          } else {
            answer.set_outcome(taken.effect);
            trees.started(std::move(arguments));
          }
        }};
  }

  std::optional<Step<msg::SaveTreeReply>> save(const msg::SaveTreeRequest& request,
                                               msg::SaveTreeReply& reply) {
    trees.save(request, reply, api::running(exchange->snapshot()->summary()),
               authority.refused(request.header().principal(), caught_up(), "tree/edit"));
    return std::nullopt;
  }

  std::optional<Step<msg::DeleteTreeReply>> remove(const msg::DeleteTreeRequest& request,
                                                   msg::DeleteTreeReply& reply) {
    trees.erase(request, reply, api::running(exchange->snapshot()->summary()));
    return std::nullopt;
  }

  std::optional<Step<msg::CleanLibraryReply>> clean(const msg::CleanLibraryRequest& request,
                                                    msg::CleanLibraryReply& reply) {
    const msg::Summary summary = exchange->snapshot()->summary();
    trees.clean(request, reply, api::running(summary) != 0 || summary.fallback_active());
    return std::nullopt;
  }

  std::optional<Step<msg::SetControlReply>> control(const msg::SetControlRequest& request,
                                                    msg::SetControlReply& reply) {
    const std::string& sender = request.header().principal();
    if (const std::string why = authority.hand(sender, request.holder(), caught_up());
        !why.empty()) {
      refuse(*reply.mutable_header(), msg::RESULT_CODE_PERMISSION_DENIED, why);
    } else {
      announce(sender);
    }
    show_holder(reply);
    return std::nullopt;
  }

  void renew(const msg::RenewControlRequest& request, msg::RenewControlReply& reply) {
    if (const std::string why = authority.refused(request.header().principal(), caught_up());
        !why.empty()) {
      refuse(*reply.mutable_header(), msg::RESULT_CODE_PERMISSION_DENIED, why);
    }
    show_holder(reply);
  }

  void show_holder(auto& reply) const {
    reply.set_holder(authority.holder());
    reply.set_lease_ms(static_cast<std::uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(authority.lease_length()).count()));
  }

  [[nodiscard]] msg::Lease lease() {
    switch (authority.lease(caught_up())) {
      case Authority::Lease::Unheld:
        return msg::LEASE_UNHELD;
      case Authority::Lease::Held:
        return msg::LEASE_HELD;
      case Authority::Lease::Lapsed:
        return msg::LEASE_LAPSED;
    }
    std::unreachable();
  }
  void announce(const std::string& sender) {
    api::Handoff now{.holder = authority.holder(), .lease = lease()};
    if (now.holder == announced.holder && now.lease == announced.lease) {
      return;
    }
    announced = std::move(now);
    exchange->send({.command = announced, .principal = sender, .finish = {}, .taken = {}});
  }

  void state(const msg::GetMissionStateRequest& /*request*/, msg::GetMissionStateReply& reply) {
    reply = *exchange->snapshot();
    reply.mutable_summary()->set_holder(authority.holder());
    reply.mutable_summary()->set_lease(lease());
  }

  void read_keys(const msg::ReadKeysRequest& request, msg::ReadKeysReply& reply) {
    values.read(request, reply, *exchange->world());
  }

  void last_failure(const msg::GetFailureRequest& request, msg::GetFailureReply& reply) {
    const auto world = exchange->world();
    if (!world->last_failure) {
      refuse(*reply.mutable_header(), msg::RESULT_CODE_NOT_FOUND,
             "no mission has failed since this Core started");
      return;
    }
    const std::size_t most =
        msg::GetFailureRequest::descriptor()->options().GetExtension(msg::operation).reply_max();
    const std::size_t kept = world->last_failure->record->ticks.size();
    if (!api::show(reply, *world->last_failure, request.last_ticks(), *registry, most)) {
      reply.clear_keys();
      reply.clear_ticks();
      refuse(
          *reply.mutable_header(), msg::RESULT_CODE_UNSUPPORTED,
          std::format(
              "the last {} ticks are over the {} bytes of a reply: ask for fewer",
              request.last_ticks() == 0 ? kept : std::min<std::size_t>(kept, request.last_ticks()),
              most));
    }
  }

  const Registry* registry;
  const api::Catalog* catalog;
  MissionLibrary* library;
  api::Trees trees;
  api::Values values;
  const std::expected<std::uint32_t, std::string> flew;
  std::expected<api::Start, std::string> interrupted;
  std::shared_ptr<api::Proofs> proofs;
  Authority authority;
  api::Handoff announced{.holder = {}, .lease = msg::LEASE_UNHELD};
  api::Replies replies;
  std::shared_ptr<Exchange> exchange;
  std::function<void()> recorded;
  std::string prefix;
  const zenoh::Session* session;
  std::vector<zenoh::Queryable<void>> operations;
  std::jthread thread;
};
}  // namespace

struct Api::State {
  State(const Registry& registry, MissionLibrary& library, const Library& hand_written,
        const Identity& identity, Roster roster, const Fallback& fallback, double watchdog_seconds,
        std::function<void()> beat, std::function<void()> recorded, const Mission& interrupted,
        const std::expected<Progress, std::string>& left_at)
      : catalog{registry, library, identity},
        prefix{"poseidon/" + identity.id + "/v1/"},
        session{open(watchdog_seconds)},
        tick{registry, catalog.boot(), fallback.tree, session, prefix, exchange},
        api{registry,
            library,
            hand_written,
            fallback.def,
            catalog,
            std::move(roster),
            session,
            prefix,
            exchange,
            std::move(beat),
            std::move(recorded),
            interrupted,
            left_at},
        alive{session.liveliness_declare_token(zenoh::KeyExpr{prefix + "alive"})} {}

  api::Catalog catalog;
  std::string prefix;
  std::shared_ptr<Exchange> exchange = std::make_shared<Exchange>();
  zenoh::Session session;
  TickSide tick;
  ApiSide api;
  zenoh::LivelinessToken alive;
};

Api::Api(const Registry& registry, MissionLibrary& library, const Library& hand_written,
         const Identity& identity, Roster roster, const Fallback& fallback, double watchdog_seconds,
         std::function<void()> beat, std::function<void()> recorded, const Mission& interrupted,
         const std::expected<Progress, std::string>& left_at)
    : state_{std::make_unique<State>(registry, library, hand_written, identity, std::move(roster),
                                     fallback, watchdog_seconds, std::move(beat),
                                     std::move(recorded), interrupted, left_at)} {}

Api::~Api() = default;

std::string Api::resume(Engine& engine, const Progress& from, int restarts) {
  auto& mission = state_->api.interrupted;
  if (!mission) {
    return mission.error();
  }
  try {
    return state_->tick.flight.resume(engine, *std::move(mission), from, restarts)
               ? ""
               : "the engine did not take it";
  } catch (const std::exception& error) {
    return error.what();
  }
}

const std::expected<std::uint32_t, std::string>& Api::flew() const { return state_->api.flew; }

void Api::set_restart_note(std::string note) {
  state_->tick.flight.set_restart_note(std::move(note));
}

void Api::apply(Engine& engine) { state_->tick.apply(engine); }

const std::string& Api::holder() const { return state_->tick.flight.summary().holder(); }

void Api::publish(double now, const std::vector<Event>& events, std::vector<Latest> world) {
  TickSide& tick = state_->tick;
  const msg::ChangeEventBatch batch = tick.flight.record(events);
  tick.record(now, events);
  tick.publish(now, batch, std::move(world));
}

}  // namespace poseidon
