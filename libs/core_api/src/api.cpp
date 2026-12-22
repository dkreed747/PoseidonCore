#include "poseidon/core/api.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <functional>
#include <limits>
#include <optional>
#include <utility>
#include <variant>
#include <zenoh.hxx>

#include "poseidon/core/api/catalog.hpp"
#include "poseidon/core/api/flight.hpp"
#include "poseidon/core/api/reply.hpp"
#include "poseidon/core/api/trees.hpp"
#include "poseidon/triton/v1/triton.pb.h"

namespace poseidon {
namespace {
namespace msg = triton::v1;
using api::invalid;
using api::refuse;
using Queryable = zenoh::Queryable<zenoh::channels::FifoHandler<zenoh::Query>>;

constexpr double kSummaryPeriod = 1.0;        // seconds
constexpr std::size_t kWaitingRequests = 16;  // per operation. Zenoh holds the rest back
constexpr std::size_t kRemembered = 64;       // replies to commands, for the client that asks again

zenoh::Encoding encoding(const google::protobuf::Message& message) {
  return zenoh::Encoding{"application/protobuf;" + message.GetTypeName()};
}

// The Zenoh session, configured by the file $ZENOH_CONFIG names if it is set. Zenoh logs its
// errors, or what $RUST_LOG asks for.
zenoh::Session open() {
  zenoh::init_log_from_env_or("error");
  return zenoh::Session::open(std::getenv("ZENOH_CONFIG") != nullptr
                                  ? zenoh::Config::from_env()
                                  : zenoh::Config::create_default());
}

zenoh::Session::QueryableOptions complete() {
  zenoh::Session::QueryableOptions options;
  options.complete = true;
  return options;
}

}  // namespace

struct Api::State {
  // Whose request an operation takes: anyone's, even without a header, there being always a way
  // to stop the robot. A client's, named in the header. Or only the holder of control's.
  enum class From : std::uint8_t { Anyone, Client, Holder };
  State(const Registry& nodes, MissionLibrary& library, const Identity& identity,
        const Tree& fallback)
      : registry{&nodes},
        missions{&library},
        catalog{nodes, library, identity},
        trees{nodes, library},
        flight{catalog.boot(), fallback},
        prefix{"poseidon/" + identity.id + "/v1/"},
        session{open()},
        summaries{
            publisher("status/summary", msg::Summary{}, zenoh::Priority::Z_PRIORITY_DATA_HIGH)},
        events{
            publisher("status/events", msg::ChangeEventBatch{}, zenoh::Priority::Z_PRIORITY_DATA)},
        alive{session.liveliness_declare_token(zenoh::KeyExpr{prefix + "alive"})} {
    // serve answers in this order, and a command that applies holds the rest for a tick. So a
    // stop is first: no queue of edits makes it wait. Then control, to take it from their sender.
    add("execution/stop", &State::stop, From::Anyone);
    add("authority/control", &State::control);
    read<msg::GetIdentityRequest, msg::GetIdentityReply>("catalog/identity", catalog,
                                                         &api::Catalog::identity);
    read<msg::ListNodesRequest, msg::ListNodesReply>("catalog/nodes", catalog,
                                                     &api::Catalog::nodes);
    read<msg::ListTypesRequest, msg::ListTypesReply>("catalog/types", catalog,
                                                     &api::Catalog::types);
    read<msg::ListSavedTreesRequest, msg::ListSavedTreesReply>("library/list", trees,
                                                               &api::Trees::list);
    read<msg::GetSavedTreeRequest, msg::GetSavedTreeReply>("library/get", trees, &api::Trees::file);
    read<msg::GetTreeRequest, msg::GetTreeReply>("tree/get", trees, &api::Trees::get);
    add("tree/edit", &State::edit, From::Holder);
    add("execution/start", &State::start, From::Holder);
    add("execution/state", &State::state);
    add("library/save", &State::save, From::Holder);  // the slow one, so nothing waits behind it
  }

  [[nodiscard]] zenoh::Publisher publisher(const std::string& suffix,
                                           const google::protobuf::Message& message,
                                           zenoh::Priority priority) const {
    zenoh::Session::PublisherOptions options;
    options.priority = priority;
    options.encoding = encoding(message);
    return session.declare_publisher(zenoh::KeyExpr{prefix + suffix}, std::move(options));
  }

  // An operation that a member of this answers.
  template <class Request, class Reply>
  void add(const std::string& suffix, void (State::*handle)(Engine&, const Request&, Reply&),
           From from = From::Client) {
    add<Request, Reply>(
        suffix,
        [this, handle](Engine& engine, const Request& request, Reply& reply) {
          (this->*handle)(engine, request, reply);
        },
        from);
  }
  // One that a subject answers by itself, without the engine.
  template <class Request, class Reply, class Subject, class Handle>
  void read(const std::string& suffix, Subject& subject, Handle handle) {
    add<Request, Reply>(
        suffix, [&subject, handle](Engine& /*engine*/, const Request& request, Reply& reply) {
          (subject.*handle)(request, reply);
        });
  }
  // Declares one operation. A payload that is not its request gets an error reply, and a request
  // without the two IDs gets INVALID_ARGUMENT, unless the operation is for anyone. An operation
  // for the holder is refused to every other client while one holds control. Everything else
  // gets what `handle` fills in. A start or an edit sent again under its request ID gets its first
  // reply again. The reply is on the operation's own key, so that a query with a wildcard, which
  // several Cores and several operations answer, gets every answer under its own name.
  template <class Request, class Reply>
  void add(const std::string& suffix, std::function<void(Engine&, const Request&, Reply&)> handle,
           From from = From::Client) {
    operations.emplace_back(
        session.declare_queryable(zenoh::KeyExpr{prefix + suffix},
                                  zenoh::channels::FifoChannel{kWaitingRequests}, complete()),
        [this, handle = std::move(handle), from, key = prefix + suffix](Engine& engine,
                                                                        zenoh::Query& query) {
          Request request;
          Reply reply;
          const auto payload = query.get_payload();
          if (!request.ParseFromString(payload ? payload->get().as_string() : std::string{})) {
            zenoh::Query::ReplyErrOptions plain;
            plain.encoding = zenoh::Encoding{"text/plain"};
            query.reply_err("the payload is not a " + request.GetTypeName(), std::move(plain));
            return;
          }
          if (from != From::Anyone && (request.header().client_id().size() != 16 ||
                                       request.header().request_id().size() != 16)) {
            refuse(*reply.mutable_header(), msg::RESULT_CODE_INVALID_ARGUMENT,
                   "the header needs a client_id and a request_id");
          } else if (from != From::Holder) {
            handle(engine, request, reply);
          } else if (!again(request.header(), key, reply)) {
            if (!holder.empty() && holder != request.header().client_id()) {
              refuse(*reply.mutable_header(), msg::RESULT_CODE_PERMISSION_DENIED,
                     "another client holds control of this Core");
            } else {
              handle(engine, request, reply);
            }
            answered.back().second = reply.SerializeAsString();
          }
          zenoh::Query::ReplyOptions sent;
          sent.encoding = encoding(reply);
          query.reply(zenoh::KeyExpr{key}, reply.SerializeAsString(), std::move(sent));
        });
  }

  // A client that got no reply sends its command again, under the same request ID. True if this
  // is such a request: the reply is then the one the first got, and nothing is done twice.
  // False: the request is new, and the last of `answered` waits for its reply.
  bool again(const msg::RequestHeader& header, const std::string& key,
             google::protobuf::Message& reply) {
    std::string asked = header.client_id() + header.request_id() + key;
    const auto found = std::ranges::find(answered, asked, &decltype(answered)::value_type::first);
    if (found != answered.end()) {
      return reply.ParseFromString(found->second);
    }
    if (answered.size() == kRemembered) {
      answered.pop_front();
    }
    answered.emplace_back(std::move(asked), std::string{});
    return false;
  }

  // A running mission takes the edit first, or nothing changes.
  void edit(Engine& engine, const msg::EditTreeRequest& request, msg::EditTreeReply& reply) {
    auto made = trees.edit(request, reply);
    if (!made) {
      return;
    }
    const api::Taken taken = flight.apply(engine,
                                          api::Edit{.library_id = request.library_id(),
                                                    .revision = made->draft.revision,
                                                    .tree = std::move(made->tree)},
                                          request.header().client_id());
    if (taken.code != msg::RESULT_CODE_OK) {
      refuse(*reply.mutable_header(), taken.code, taken.why);
      reply.clear_assigned();
      return;
    }
    reply.set_live(taken.effect == msg::OUTCOME_APPLIED);
    reply.set_revision(made->draft.revision);
    trees.keep(request.library_id(), std::move(made->draft));
  }

  void save(Engine& /*engine*/, const msg::SaveTreeRequest& request, msg::SaveTreeReply& reply) {
    worked = missions->keeps();
    trees.save(request, reply, api::running(flight.summary()));
  }

  // Control goes to the client the request names. Any client takes it for itself, which is also
  // how a station takes over from one that is out of reach. Only the holder passes it on.
  void control(Engine& engine, const msg::SetControlRequest& request, msg::SetControlReply& reply) {
    const std::string& sender = request.header().client_id();
    if (!request.holder().empty() && request.holder().size() != sender.size()) {
      refuse(*reply.mutable_header(), msg::RESULT_CODE_INVALID_ARGUMENT,
             "holder is a client ID or empty");
    } else if (request.holder() != sender && holder != sender) {
      refuse(*reply.mutable_header(), msg::RESULT_CODE_PERMISSION_DENIED,
             "only the holder passes control on or gives it up");
    } else if (request.holder() != holder) {
      holder = request.holder();
      flight.apply(engine, api::Handoff{holder}, sender);
    }
    reply.set_holder(holder);
  }

  void start(Engine& engine, const msg::StartMissionRequest& request,
             msg::StartMissionReply& reply) {
    const api::Draft* mission = trees.draft(request.library_id(), *reply.mutable_header());
    if (mission == nullptr) {
      return;
    }
    reply.set_revision(mission->revision);
    auto tree = compile(mission->def, *registry);
    if (!tree) {
      invalid(*reply.mutable_header(), tree.error());
      return;
    }
    const api::Taken taken = flight.apply(engine,
                                          api::Start{.library_id = request.library_id(),
                                                     .revision = mission->revision,
                                                     .name = mission->def.name,
                                                     .tree = *std::move(tree)},
                                          request.header().client_id());
    if (taken.code != msg::RESULT_CODE_OK) {
      refuse(*reply.mutable_header(), taken.code, taken.why);
      reply.set_active_library_id(taken.running);
      return;
    }
    reply.set_outcome(taken.effect);
  }
  void stop(Engine& engine, const msg::StopMissionRequest& request, msg::StopMissionReply& reply) {
    reply.set_outcome(flight.apply(engine, api::Stop{}, request.header().client_id()).effect);
  }
  // NOLINTNEXTLINE(readability-make-member-function-const)
  void state(Engine& /*engine*/, const msg::GetMissionStateRequest& /*request*/,
             msg::GetMissionStateReply& reply) {
    *reply.mutable_summary() = flight.summary();
    reply.set_controller(holder);
  }

  // Sends the tick's change events if it has any, and the summary if it is due.
  void send(double now, const msg::ChangeEventBatch& batch) {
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
  }

  const Registry* registry;
  const MissionLibrary* missions;
  api::Catalog catalog;
  api::Trees trees;
  api::Flight flight;
  msg::Summary published;  // the last one sent
  std::string holder;      // the client that holds control. Empty: nobody, so anyone commands
  // The last starts and edits, each as client ID + request ID + key, and the reply it got.
  std::deque<std::pair<std::string, std::string>> answered;
  // A file was compiled and perhaps written since the last tick. The next save waits for the tick:
  // several in one could take all the time the watchdog gives it.
  bool worked = false;
  double summarized = -std::numeric_limits<double>::infinity();
  std::string prefix;
  zenoh::Session session;
  zenoh::Publisher summaries;
  zenoh::Publisher events;
  zenoh::LivelinessToken alive;
  std::vector<std::pair<Queryable, std::function<void(Engine&, zenoh::Query&)>>> operations;
};

Api::Api(const Registry& registry, MissionLibrary& library, const Identity& identity,
         const Tree& fallback)
    : state_{std::make_unique<State>(registry, library, identity, fallback)} {}

Api::~Api() = default;

std::string Api::mission() const { return state_->flight.mission(); }

void Api::serve(Engine& engine) {
  for (auto& [waiting, answer] : state_->operations) {
    while (!state_->flight.changed() && !state_->worked) {
      auto query = waiting.handler().try_recv();
      if (!std::holds_alternative<zenoh::Query>(query)) {
        break;
      }
      answer(engine, std::get<zenoh::Query>(query));
    }
  }
}

void Api::publish(double now, std::optional<Status> result, const std::vector<Event>& events,
                  bool active) {
  state_->worked = false;
  state_->send(now, state_->flight.record(result, events, active));
}

}  // namespace poseidon
