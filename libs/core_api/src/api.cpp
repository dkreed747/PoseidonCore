#include "poseidon/core/api.hpp"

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
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <zenoh.hxx>

#include "poseidon/core/api/call.hpp"
#include "poseidon/core/api/catalog.hpp"
#include "poseidon/core/api/exchange.hpp"
#include "poseidon/core/api/flight.hpp"
#include "poseidon/core/api/replies.hpp"
#include "poseidon/core/api/reply.hpp"
#include "poseidon/core/api/trees.hpp"
#include "poseidon/triton/principal.hpp"
#include "poseidon/triton/v1/triton.pb.h"

namespace poseidon {
namespace {
namespace msg = triton::v1;
using api::Exchange;
using api::invalid;
using api::refuse;

using Keep = std::function<std::string(const Store::Kept&)>;
constexpr double kSummaryPeriod = 1.0;               // seconds
constexpr std::chrono::milliseconds kPatience{100};  // the API thread beats this often, or faster

// Zenoh makes sure that a callback is made before it is called, and dropped after. It does so in a
// library that ThreadSanitizer cannot see into. This lock, taken at each of the three, it can see.
// Recursive: a declaration that fails drops its callback at once.
std::recursive_mutex& handover() {
  static std::recursive_mutex lock;
  return lock;
}
void hand_over() { const std::scoped_lock seen{handover()}; }

// The Zenoh session, configured by the file $ZENOH_CONFIG names if it is set. Zenoh logs its
// errors, or what $RUST_LOG asks for.
zenoh::Session open(double watchdog_seconds) {
  // A client that has stopped reading holds one of Zenoh's threads that receive, and one of those
  // that send, until its link closes. By default there are two and one, and a stop would wait.
  setenv("ZENOH_RUNTIME", "(rx: (worker_threads: 16), tx: (worker_threads: 16))", 0);
  zenoh::init_log_from_env_or("error");
  zenoh::Config config = std::getenv("ZENOH_CONFIG") != nullptr ? zenoh::Config::from_env()
                                                                : zenoh::Config::create_default();
  // A client that has stopped reading blocks whoever replies to it once megabytes wait. Zenoh then
  // closes its link, by default after 5 s. That must come before the watchdog ends the Core. A
  // client on a slow link needs the time: it reads too, only not fast enough.
  const double wait = std::min(watchdog_seconds / 2, 5.0);
  config.insert_json5("transport/link/tx/queue/congestion_control/block/wait_before_close",
                      std::format("{:.0f}", wait * 1e6));  // microseconds
  // What Zenoh takes in before an operation's own limit is looked at. By default it is 1 GiB.
  config.insert_json5("transport/link/rx/max_message_size", "16777216");
  return zenoh::Session::open(std::move(config));
}

zenoh::Session::QueryableOptions complete() {
  zenoh::Session::QueryableOptions options;
  options.complete = true;
  return options;
}

// Three kinds of threads run this. Zenoh's receive requests and put them in the exchange. The API
// thread answers them, and the tick thread applies orders and publishes. The two have a half each,
// which the other cannot reach.

// The tick thread's half, with the flight.
struct TickSide {
  TickSide(std::uint32_t boot, const Tree& fallback, const zenoh::Session& session,
           const std::string& prefix, std::shared_ptr<Exchange> meeting)
      : flight{boot, fallback},
        exchange{std::move(meeting)},
        summaries{publisher(session, prefix + "status/summary", msg::Summary{})},
        events{publisher(session, prefix + "status/events", msg::ChangeEventBatch{})} {}

  // Both have one priority, so that Zenoh keeps the order: a summary comes after what it sums up.
  static zenoh::Publisher publisher(const zenoh::Session& session, const std::string& key,
                                    const google::protobuf::Message& message) {
    zenoh::Session::PublisherOptions options;
    options.encoding = api::encoding(message);
    return session.declare_publisher(zenoh::KeyExpr{key}, std::move(options));
  }

  bool apply(Engine& engine) {
    bool stopped = false;
    while (!flight.changed()) {
      auto order = exchange->take();
      if (!order) {
        break;
      }
      stopped = stopped || std::holds_alternative<api::Stop>(order->command);
      order->taken = flight.apply(engine, std::move(order->command), order->principal);
      taken.push_back(*std::move(order));
    }
    return stopped;
  }

  [[nodiscard]] std::shared_ptr<const msg::GetMissionStateReply> snapshot() const {
    auto now = std::make_shared<msg::GetMissionStateReply>();
    flight.show(*now);
    return now;
  }
  // Sends the tick's change events if it has any, and the summary if it is due. Then the clients
  // whose orders it took get their replies, so that what they read next is at least as new.
  void publish(double now, const msg::ChangeEventBatch& batch) {
    if (batch.events_size() > 0) {
      events.put(batch.SerializeAsString());
    }
    const msg::Summary& summary = flight.summary();
    if (summary.state() != published.state() ||
        summary.fallback_active() != published.fallback_active() ||
        now - summarized >= kSummaryPeriod) {
      summaries.put(summary.SerializeAsString());
      published = summary;
      summarized = now;
    }
    // Not every order that changes the mission makes an event: a stop just before the fallback
    // tree's first tick makes none.
    const bool changed = batch.events_size() > 0 || !taken.empty() || !exchange->snapshot();
    exchange->publish(std::exchange(taken, {}), changed ? snapshot() : nullptr);
  }

  api::Flight flight;
  std::vector<api::Order> taken;  // since the last tick
  msg::Summary published;         // the last one sent
  double summarized = -std::numeric_limits<double>::infinity();
  std::shared_ptr<Exchange> exchange;
  zenoh::Publisher summaries;
  zenoh::Publisher events;
};

// The API thread's half: the trees, who holds control and the replies it gave. What it knows of the
// flight is the snapshot that the last tick left in the exchange.
struct ApiSide {
  template <class Reply>
  using Then = std::move_only_function<void(const api::Taken&, Reply&)>;
  // What a command still needs once its request is checked: the tick, and then what completes the
  // reply.
  template <class Reply>
  struct Step {
    api::Command command;
    Then<Reply> then;
  };

  ApiSide(const Registry& nodes, MissionLibrary& saved, const api::Catalog& about,
          const zenoh::Session& network, std::string keys, std::shared_ptr<Exchange> meeting,
          std::function<void()> beat, std::function<void()> on_record, Keep on_edit)
      : registry{&nodes},
        catalog{&about},
        library{&saved},
        trees{nodes, saved},
        exchange{std::move(meeting)},
        recorded{std::move(on_record)},
        keep_edited{std::move(on_edit)},
        prefix{std::move(keys)},
        session{&network} {
    declare_stop();
    declare_identity();
    command(&ApiSide::control, From::Client, Exchange::Turn::First);
    read<msg::ListNodesRequest, msg::ListNodesReply>(*catalog, &api::Catalog::nodes);
    read<msg::ListTypesRequest, msg::ListTypesReply>(*catalog, &api::Catalog::types);
    read<msg::ListSavedTreesRequest, msg::ListSavedTreesReply>(trees, &api::Trees::list);
    read<msg::GetSavedTreeRequest, msg::GetSavedTreeReply>(trees, &api::Trees::file);
    read<msg::GetTreeRequest, msg::GetTreeReply>(trees, &api::Trees::get);
    command(&ApiSide::edit);
    command(&ApiSide::start);
    command(&ApiSide::save);
    command(&ApiSide::remove);
    read<msg::GetMissionStateRequest, msg::GetMissionStateReply>(*this, &ApiSide::state);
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
    exchange->close();  // a query must not outlive the session
  }

  // The API thread. A request that throws is answered with nothing, and the next one is served.
  void answer(const std::stop_token& ended, const std::function<void()>& beat) {
    while (!ended.stop_requested()) {
      beat();
      try {
        if (auto work = exchange->next(ended, kPatience)) {
          (*work)();
        }
      } catch (const std::exception& error) {
        std::cerr << "api: a request failed: " << error.what() << '\n';
      } catch (...) {
        std::cerr << "api: a request failed\n";
      }
    }
  }

  // Declares an operation: Zenoh calls back on a thread of its own.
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
  // Declares the operation of that request, whose label in triton.proto has its key and the size it
  // takes. `handle` gets a call whose request is read, on the API thread. A request too large, or
  // one too many, is refused on Zenoh's thread, which must do no more than that: a stop may come
  // behind on the same connection.
  template <class Request, class Reply, class Handle>
  void declare(Exchange::Turn turn, Handle handle) {
    const std::string key = prefix + api::Call<Request, Reply>::label().key();
    listen(key, [exchange = exchange, handle, turn, key,
                 operation = operations.size()](const zenoh::Query& query) {
      api::Call<Request, Reply> call{query.clone(), key};
      if (!call.fits()) {
        return;
      }
      const std::size_t bytes = call.bytes();
      if (!exchange->receive(
              {.operation = operation,
               .bytes = bytes,
               .turn = turn,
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
  // A stop needs neither the API thread nor a header: there is always a way to stop the robot. Only
  // its reply does, which also says that a restart will not find the mission in flight.
  void declare_stop() {
    using Stop = api::Call<msg::StopMissionRequest, msg::StopMissionReply>;
    const std::string key = prefix + Stop::label().key();
    listen(key, [exchange = exchange, recorded = recorded, key](const zenoh::Query& query) {
      Stop call{query.clone(), key};
      call.read_or_clear();
      const std::size_t bytes = call.bytes();
      // Whoever it says it is, it stops. The event repeats no name that is not one.
      std::string principal = call.request.header().principal();
      if (!triton::is_principal(principal)) {
        principal.clear();
      }
      exchange->stop({.command = api::Stop{},
                      .principal = std::move(principal),
                      .finish =
                          [call = std::move(call), recorded](const api::Taken& taken) mutable {
                            recorded();
                            call.reply.set_outcome(taken.effect);
                            call.send();
                          },
                      .taken = {},
                      .bytes = bytes});
    });
  }

  // Answered on Zenoh's thread as well: a client asks this first, also one that wants to stop.
  void declare_identity() {
    using Identity = api::Call<msg::GetIdentityRequest, msg::GetIdentityReply>;
    const std::string key = prefix + Identity::label().key();
    msg::GetIdentityReply known;
    catalog->identity({}, known);
    listen(key, [known = std::move(known), key](const zenoh::Query& query) {
      Identity call{query.clone(), key};
      if (call.fits() && call.read() && has_id(call)) {
        call.reply = known;
        call.send();
      }
    });
  }

  static bool nobody_or_principal(const std::string& name) {
    return name.empty() || triton::is_principal(name);
  }

  // Whether the header has a request ID. If not, says so to the client.
  static bool has_id(auto& call) {
    if (call.request.header().request_id().size() == 16) {
      return true;
    }
    call.refuse(msg::RESULT_CODE_INVALID_ARGUMENT, "the header needs a request_id of 16 bytes");
    return false;
  }

  // An operation that needs no tick, for every client.
  template <class Request, class Reply, class Subject, class Handle>
  void read(Subject& subject, Handle handle) {
    declare<Request, Reply>(Exchange::Turn::Any, [&subject, handle](api::Call<Request, Reply> call,
                                                                    std::uint64_t /*stops*/) {
      if (has_id(call)) {
        (subject.*handle)(call.request, call.reply);
        call.send();
      }
    });
  }

  // An operation that changes something. One for the holder of control is refused to every other
  // client while one holds it. A client that got no reply sends its command again, under the same
  // request ID: it then gets the reply the first got, and nothing is done twice.
  enum class From : std::uint8_t { Client, Holder };
  template <class Request, class Reply>
  void command(std::optional<Step<Reply>> (ApiSide::*handle)(const Request&, Reply&),
               From from = From::Holder, Exchange::Turn turn = Exchange::Turn::Command) {
    declare<Request, Reply>(
        turn, [this, handle, from](api::Call<Request, Reply> call, std::uint64_t stops) {
          if (!has_id(call)) {
            return;
          }
          const std::string principal = call.request.header().principal();
          if (!nobody_or_principal(principal)) {
            call.refuse(msg::RESULT_CODE_INVALID_ARGUMENT,
                        std::format("the principal's name must be {}", triton::kPrincipalRule));
            return;
          }
          std::string asked = principal + call.request.header().request_id() + call.key;
          if (const std::string* before = replies.find(asked)) {
            call.reply.ParseFromString(*before);
            call.send();
            return;
          }
          if (from == From::Holder && !holder.empty() && holder != principal) {
            call.refuse(msg::RESULT_CODE_PERMISSION_DENIED,
                        "another principal holds control of this Core");
            return;
          }
          auto step = (this->*handle)(call.request, call.reply);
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
  // Sends the reply, and remembers it if doing the same again would do more. A refusal left all as
  // it was, but for a start that a stop overtook: that one must not start on its second try.
  void conclude(std::string asked, const auto& call) {
    const msg::ResultCode code = call.reply.header().code();
    if (code == msg::RESULT_CODE_OK || code == msg::RESULT_CODE_STOPPED) {
      replies.keep(std::move(asked), call.reply.SerializeAsString());
    }
    call.send();
  }

  // Gives a tree the name that the restart record will have for it, before it flies: its revision.
  // One with edits is on the disk then. If that fails the mission flies all the same, by its bare
  // name, so the record names no revision that is not the one that flies. Returns why it failed, or
  // nothing.
  std::string keep(Tree& tree, std::uint32_t mission, const api::Draft& draft) const {
    if (draft.revision == 1) {
      tree.name = trees.key(mission);
      return "";
    }
    if (!library->keeps()) {
      return "";
    }
    std::string why;
    try {
      const Store::Kept edited = library->edited(draft.def);
      why = keep_edited(edited);
      if (why.empty()) {
        tree.name = edited.revision.key();
        return "";
      }
    } catch (const std::exception& error) {
      why = error.what();
    }
    why = std::format(
        "mission '{}' flies with edits that a restart would not have: {}. The next edit tries "
        "again",
        tree.name, why);
    std::cerr << why << '\n';
    return why;
  }

  // A running mission takes the edit first, or nothing changes.
  std::optional<Step<msg::EditTreeReply>> edit(const msg::EditTreeRequest& request,
                                               msg::EditTreeReply& reply) {
    // Only a start makes a mission run, and none is under way: no other command is.
    const std::uint32_t flying = api::running(exchange->snapshot()->summary());
    auto made = trees.edit(request, reply, flying);
    if (!made) {
      return std::nullopt;
    }
    const std::uint32_t mission = request.library_id();
    std::string unkept = flying == mission ? keep(made->tree, mission, made->draft) : "";
    api::Edit live{.library_id = mission,
                   .revision = made->draft.revision,
                   .tree = std::move(made->tree),
                   .unkept = std::move(unkept)};
    Then<msg::EditTreeReply> then = [this, mission, draft = std::move(made->draft)](
                                        const api::Taken& taken,
                                        msg::EditTreeReply& answer) mutable {
      if (taken.code != msg::RESULT_CODE_OK) {
        refuse(*answer.mutable_header(), taken.code, taken.why);
        answer.clear_assigned();
        return;
      }
      answer.set_live(taken.effect == msg::OUTCOME_APPLIED);
      if (answer.live()) {
        recorded();  // so that a client with a reply has its edit on record, or a fault
      }
      answer.set_revision(draft.revision);
      trees.keep(mission, std::move(draft));
    };
    if (flying != mission) {
      then({}, reply);
      return std::nullopt;
    }
    return Step<msg::EditTreeReply>{.command = std::move(live), .then = std::move(then)};
  }

  // NOLINTNEXTLINE(readability-make-member-function-const): `command` takes one that may change it
  std::optional<Step<msg::StartMissionReply>> start(const msg::StartMissionRequest& request,
                                                    msg::StartMissionReply& reply) {
    const auto mission = trees.draft(request.library_id(), *reply.mutable_header());
    if (!mission) {
      return std::nullopt;
    }
    reply.set_revision(mission->revision);
    auto tree = compile(mission->whole, *registry);
    if (!tree) {
      invalid(*reply.mutable_header(), tree.error());
      return std::nullopt;
    }
    std::string unkept = keep(*tree, request.library_id(), *mission);
    return Step<msg::StartMissionReply>{
        .command = api::Start{.library_id = request.library_id(),
                              .revision = mission->revision,
                              .tree = *std::move(tree),
                              .unkept = std::move(unkept)},
        .then = [this](const api::Taken& taken, msg::StartMissionReply& answer) {
          recorded();
          if (taken.code != msg::RESULT_CODE_OK) {
            refuse(*answer.mutable_header(), taken.code, taken.why);
            answer.set_active_library_id(taken.running);
          } else {
            answer.set_outcome(taken.effect);
          }
        }};
  }

  // Compiled, and synced to disk, here: the tick takes no part in it.
  std::optional<Step<msg::SaveTreeReply>> save(const msg::SaveTreeRequest& request,
                                               msg::SaveTreeReply& reply) {
    trees.save(request, reply, api::running(exchange->snapshot()->summary()));
    return std::nullopt;
  }

  std::optional<Step<msg::DeleteTreeReply>> remove(const msg::DeleteTreeRequest& request,
                                                   msg::DeleteTreeReply& reply) {
    trees.erase(request, reply, api::running(exchange->snapshot()->summary()));
    return std::nullopt;
  }

  // Control goes to the principal the request names. Whoever has a name takes it for itself, which
  // is also how a station takes over from one that is out of reach. Only the holder passes it on.
  std::optional<Step<msg::SetControlReply>> control(const msg::SetControlRequest& request,
                                                    msg::SetControlReply& reply) {
    const std::string& sender = request.header().principal();
    if (!nobody_or_principal(request.holder())) {
      refuse(*reply.mutable_header(), msg::RESULT_CODE_INVALID_ARGUMENT,
             std::format("the holder's name must be {}", triton::kPrincipalRule));
    } else if (sender.empty() || (holder != sender && request.holder() != sender)) {
      refuse(*reply.mutable_header(), msg::RESULT_CODE_PERMISSION_DENIED,
             "only the holder passes control on or gives it up");
    } else if (request.holder() != holder) {
      holder = request.holder();
      exchange->send(
          {.command = api::Handoff{holder}, .principal = sender, .finish = {}, .taken = {}});
    }
    reply.set_holder(holder);
    return std::nullopt;  // the reply need not wait for the event
  }

  void state(const msg::GetMissionStateRequest& /*request*/, msg::GetMissionStateReply& reply) {
    reply = *exchange->snapshot();
    reply.set_controller(holder);
  }

  const Registry* registry;
  const api::Catalog* catalog;
  const MissionLibrary* library;
  api::Trees trees;
  std::string holder;    // the principal that holds control. Empty: nobody, so anyone commands
  api::Replies replies;  // by principal + request ID + key
  // Shared with the callbacks, one of which may still run when its queryable is gone.
  std::shared_ptr<Exchange> exchange;
  std::function<void()> recorded;
  Keep keep_edited;
  std::string prefix;
  const zenoh::Session* session;
  std::vector<zenoh::Queryable<void>> operations;
  std::jthread thread;
};
}  // namespace

struct Api::State {
  State(const Registry& registry, MissionLibrary& library, const Identity& identity,
        const Tree& fallback, double watchdog_seconds, std::function<void()> beat,
        std::function<void()> recorded, Keep keep_edited)
      : catalog{registry, library, identity},
        prefix{"poseidon/" + identity.id + "/v1/"},
        session{open(watchdog_seconds)},
        tick{catalog.boot(), fallback, session, prefix, exchange},
        api{registry,
            library,
            catalog,
            session,
            prefix,
            exchange,
            std::move(beat),
            std::move(recorded),
            std::move(keep_edited)},
        alive{session.liveliness_declare_token(zenoh::KeyExpr{prefix + "alive"})} {}

  api::Catalog catalog;
  std::string prefix;
  std::shared_ptr<Exchange> exchange = std::make_shared<Exchange>();
  zenoh::Session session;
  TickSide tick;
  ApiSide api;
  zenoh::LivelinessToken alive;
};

Api::Api(const Registry& registry, MissionLibrary& library, const Identity& identity,
         const Tree& fallback, double watchdog_seconds, std::function<void()> beat,
         std::function<void()> recorded, Keep keep_edited)
    : state_{std::make_unique<State>(registry, library, identity, fallback, watchdog_seconds,
                                     std::move(beat), std::move(recorded),
                                     std::move(keep_edited))} {}

Api::~Api() = default;

bool Api::apply(Engine& engine) { return state_->tick.apply(engine); }

void Api::publish(double now, const std::vector<Event>& events) {
  TickSide& tick = state_->tick;
  tick.publish(now, tick.flight.record(events));
}

}  // namespace poseidon
