#include "poseidon/core/api.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <exception>
#include <functional>
#include <limits>
#include <optional>
#include <regex>
#include <stdexcept>
#include <utility>
#include <variant>
#include <zenoh.hxx>

#include "poseidon/core/api/reply.hpp"
#include "poseidon/core/api/trees.hpp"
#include "poseidon/triton/v1/triton.pb.h"
#include "poseidon/triton/values.hpp"
#include "poseidon/version.hpp"

namespace poseidon {
namespace {
namespace msg = triton::v1;
using api::invalid;
using api::refuse;
using Queryable = zenoh::Queryable<zenoh::channels::FifoHandler<zenoh::Query>>;

constexpr std::uint32_t kSchemaRevision = 6;  // 6: library/save, library/get, SHA-256
constexpr double kSummaryPeriod = 1.0;        // seconds
constexpr std::size_t kWaitingRequests = 16;  // per operation. Zenoh holds the rest back
constexpr std::size_t kRemembered = 64;       // replies to commands, for the client that asks again

// The 16 bytes of a UUID written as text.
std::string uuid_bytes(const std::string& text) {
  if (!std::regex_match(text, std::regex{"[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}"})) {
    throw std::invalid_argument("the Core's id is not a lowercase UUID: '" + text + "'");
  }
  std::string bytes;
  for (std::size_t at = 0; at < text.size(); at += 2) {
    at += text[at] == '-' ? 1 : 0;
    bytes.push_back(static_cast<char>(std::stoi(text.substr(at, 2), nullptr, 16)));
  }
  return bytes;
}

zenoh::Encoding encoding(const google::protobuf::Message& message) {
  return zenoh::Encoding{"application/protobuf;" + message.GetTypeName()};
}

void describe(msg::NodeManifest& node, const std::string& type, msg::NodeKind kind,
              const std::vector<Port>& ports) {
  node.set_type(type);
  node.set_kind(kind);
  for (const Port& port : ports) {
    msg::PortSpec& spec = *node.add_ports();
    spec.set_name(port.name);
    spec.set_direction(port.direction == Port::Direction::In ? msg::PORT_DIRECTION_INPUT
                                                             : msg::PORT_DIRECTION_OUTPUT);
    spec.set_description(port.description);
    triton::to_wire(port.type, *spec.mutable_type());
  }
}

// How the events show each node of a tree, by its index in the engine.
struct Shown {
  std::uint32_t id;  // on the wire. Never 0, which means "no node"
  bool leaf;         // a behavior: a node without children
};
// A tree whose nodes have no IDs, the fallback tree, shows them as their index plus one.
std::vector<Shown> shape_of(const Tree& tree) {
  std::vector<Shown> shape;
  shape.reserve(tree.nodes.size());
  for (const Tree::Node& node : tree.nodes) {
    const auto place = static_cast<std::uint32_t>(shape.size() + 1);
    shape.push_back({.id = node.id != 0 ? node.id : place, .leaf = node.children.empty()});
  }
  return shape;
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
        trees{nodes, library},
        shapes{std::vector<Shown>{}, shape_of(fallback)},
        prefix{"poseidon/" + identity.id + "/v1/"},
        session{open()},
        summaries{publisher("status/summary", summary, zenoh::Priority::Z_PRIORITY_DATA_HIGH)},
        events{publisher("status/events", batch, zenoh::Priority::Z_PRIORITY_DATA)},
        alive{session.liveliness_declare_token(zenoh::KeyExpr{prefix + "alive"})} {
    whoami.set_participant_id(uuid_bytes(identity.id));
    whoami.set_participant_name(identity.name);
    whoami.set_core_version(std::string{version()});
    whoami.set_schema_revision(kSchemaRevision);
    whoami.set_forge_abi_version(kForgeAbi);
    whoami.set_type_table_hash(type_hash(nodes.types()));
    // The time of the start counts up across restarts, and needs no file to remember it.
    whoami.set_boot(
        static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::seconds>(
                                       std::chrono::system_clock::now().time_since_epoch())
                                       .count()));
    summary.set_boot(whoami.boot());
    summary.set_state(msg::MISSION_STATE_IDLE);
    batch.set_boot(whoami.boot());
    // serve answers in this order, and a command that applies holds the rest for a tick. So a
    // stop is first: no queue of edits makes it wait. Then control, to take it from their sender.
    add("execution/stop", &State::stop, From::Anyone);
    add("authority/control", &State::control);
    add("catalog/identity", &State::identify);
    add("catalog/nodes", &State::list_nodes);
    add("catalog/types", &State::list_types);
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

  // NOLINTNEXTLINE(readability-make-member-function-const): the shape of every operation
  void identify(Engine& /*engine*/, const msg::GetIdentityRequest& /*request*/,
                msg::GetIdentityReply& reply) {
    reply = whoami;
  }
  // NOLINTNEXTLINE(readability-make-member-function-const): the shape of every operation
  void list_nodes(Engine& /*engine*/, const msg::ListNodesRequest& /*request*/,
                  msg::ListNodesReply& reply) {
    static constexpr std::array kKinds{msg::NODE_KIND_ACTION, msg::NODE_KIND_CONDITION,
                                       msg::NODE_KIND_DECORATOR,
                                       msg::NODE_KIND_COMPOSITE};  // in the order of Kind
    for (const NodeManifest& node : registry->nodes()) {
      msg::NodeManifest& listed = *reply.add_nodes();
      describe(listed, node.name, kKinds.at(std::to_underlying(node.kind)), node.ports);
      listed.set_description(node.description);
    }
    for (const auto& [name, tree] : missions->newest()) {
      if (tree->interface) {
        describe(*reply.add_nodes(), name, msg::NODE_KIND_SUBTREE, *tree->interface);
      }
    }
  }
  // NOLINTNEXTLINE(readability-make-member-function-const): the shape of every operation
  void list_types(Engine& /*engine*/, const msg::ListTypesRequest& /*request*/,
                  msg::ListTypesReply& reply) {
    for (const auto& entry : registry->types()) {
      triton::to_wire(entry.second, *reply.add_types());
    }
    reply.set_type_table_hash(whoami.type_table_hash());
  }
  // A running mission takes the edit first, or nothing changes.
  void edit(Engine& engine, const msg::EditTreeRequest& request, msg::EditTreeReply& reply) {
    auto made = trees.edit(request, reply);
    if (!made) {
      return;
    }
    if (summary.state() == msg::MISSION_STATE_RUNNING &&
        summary.library_id() == request.library_id()) {
      std::vector<Shown> shape = shape_of(made->tree);
      try {
        if (!engine.edit(std::move(made->tree))) {  // no op changes a key: a bug in the Core
          refuse(*reply.mutable_header(), msg::RESULT_CODE_INTERNAL,
                 "the running mission did not take the edit");
          reply.clear_assigned();
          return;
        }
      } catch (const std::exception& error) {  // a node that cannot be made: nothing changed
        invalid(*reply.mutable_header(), {error.what()});
        reply.clear_assigned();
        return;
      }
      edited = std::move(shape);
      summary.set_revision(made->draft.revision);
      commander = request.header().client_id();
      commanded = true;
      reply.set_live(true);
    }
    reply.set_revision(made->draft.revision);
    trees.keep(request.library_id(), std::move(made->draft));
  }

  void save(Engine& /*engine*/, const msg::SaveTreeRequest& request, msg::SaveTreeReply& reply) {
    worked = missions->keeps();
    const bool flies = summary.state() == msg::MISSION_STATE_RUNNING;
    trees.save(request, reply, flies ? summary.library_id() : 0);
  }

  // Control goes to the client the request names. Any client takes it for itself, which is also
  // how a station takes over from one that is out of reach. Only the holder passes it on.
  void control(Engine& /*engine*/, const msg::SetControlRequest& request,
               msg::SetControlReply& reply) {
    const std::string& sender = request.header().client_id();
    if (!request.holder().empty() && request.holder().size() != sender.size()) {
      refuse(*reply.mutable_header(), msg::RESULT_CODE_INVALID_ARGUMENT,
             "holder is a client ID or empty");
    } else if (request.holder() != sender && holder != sender) {
      refuse(*reply.mutable_header(), msg::RESULT_CODE_PERMISSION_DENIED,
             "only the holder passes control on or gives it up");
    } else if (request.holder() != holder) {
      holder = request.holder();
      msg::ControlChanged& changed = *batch.add_events()->mutable_control();
      changed.set_holder(holder);
      changed.set_client_id(sender);
    }
    reply.set_holder(holder);
  }

  // The start policy is to refuse while another mission runs. The fallback tree is no mission.
  void start(Engine& engine, const msg::StartMissionRequest& request,
             msg::StartMissionReply& reply) {
    const std::uint32_t wanted = request.library_id();
    const api::Draft* mission = trees.draft(wanted, *reply.mutable_header());
    const bool busy = summary.state() == msg::MISSION_STATE_RUNNING;
    if (mission == nullptr) {
      return;
    }
    reply.set_revision(mission->revision);
    if (busy && summary.library_id() == wanted) {
      reply.set_outcome(msg::OUTCOME_NO_EFFECT);
    } else if (busy) {
      reply.set_active_library_id(summary.library_id());
      refuse(*reply.mutable_header(), msg::RESULT_CODE_BUSY, "another mission is running");
    } else {
      launch(engine, *mission, wanted, reply);
    }
    if (reply.outcome() == msg::OUTCOME_APPLIED) {
      commander = request.header().client_id();
    }
  }
  void launch(Engine& engine, const api::Draft& mission, std::uint32_t wanted,
              msg::StartMissionReply& reply) {
    auto tree = compile(mission.def, *registry);
    if (!tree) {
      invalid(*reply.mutable_header(), tree.error());
      return;
    }
    std::vector<Shown> shape = shape_of(*tree);
    try {
      engine.start(std::move(*tree));
    } catch (const std::exception& error) {  // a node that cannot be made: nothing changed
      invalid(*reply.mutable_header(), {error.what()});
      return;
    }
    shapes[0] = std::move(shape);
    summary.set_state(msg::MISSION_STATE_RUNNING);
    summary.set_library_id(wanted);
    summary.set_revision(mission.revision);
    commanded = true;
    reply.set_outcome(msg::OUTCOME_APPLIED);
  }
  void stop(Engine& engine, const msg::StopMissionRequest& request, msg::StopMissionReply& reply) {
    reply.set_outcome(engine.active() ? msg::OUTCOME_APPLIED : msg::OUTCOME_NO_EFFECT);
    commanded = engine.active();
    engine.stop();
    if (summary.state() == msg::MISSION_STATE_RUNNING) {
      summary.set_state(msg::MISSION_STATE_STOPPED);
      commander = request.header().client_id();
    }
  }
  // NOLINTNEXTLINE(readability-make-member-function-const)
  void state(Engine& /*engine*/, const msg::GetMissionStateRequest& /*request*/,
             msg::GetMissionStateReply& reply) {
    *reply.mutable_summary() = summary;
    reply.set_controller(holder);
  }

  // Records a change of the mission's state as a change event.
  void mission(msg::MissionState state, msg::MissionCause cause) {
    summary.set_state(state);
    msg::MissionChanged& changed = *batch.add_events()->mutable_mission();
    changed.set_state(state);
    changed.set_library_id(summary.library_id());
    changed.set_revision(summary.revision());
    changed.set_cause(cause);
    if (cause == msg::MISSION_CAUSE_COMMAND || cause == msg::MISSION_CAUSE_EDITED) {
      changed.set_client_id(commander);
    }
  }

  // How the events show the node at that index of the tree being ticked.
  [[nodiscard]] const Shown& shown(std::size_t index) const {
    return shapes.at(summary.fallback_active() ? 1 : 0).at(index);
  }
  // Turns what the engine did in one tick into change events, in order.
  void record(const std::vector<Event>& happened) {
    static constexpr std::array kStatuses{msg::NODE_STATUS_SUCCESS, msg::NODE_STATUS_FAILURE,
                                          msg::NODE_STATUS_RUNNING};  // in the order of Status
    for (const Event& event : happened) {
      if (const auto* changed = std::get_if<StatusChanged>(&event)) {
        const Shown& node = shown(changed->node);
        msg::NodeStatusChanged& status = *batch.add_events()->mutable_node_status();
        status.set_node(node.id);
        status.set_status(changed->status ? kStatuses.at(std::to_underlying(*changed->status))
                                          : msg::NODE_STATUS_IDLE);
        if (changed->status == Status::Running && node.leaf) {
          summary.set_active_node(status.node());
        } else if (changed->status != Status::Running && summary.active_node() == status.node()) {
          summary.set_active_node(0);
        }
      } else if (const auto* fault = std::get_if<Fault>(&event)) {
        msg::FaultRaised& raised = *batch.add_events()->mutable_fault();
        raised.set_node(fault->node ? shown(*fault->node).id : 0);
        raised.set_description(fault->what);
        summary.set_fault_count(summary.fault_count() + 1);
      } else if (std::holds_alternative<Edited>(event)) {
        shapes[0] = std::move(edited);  // the events before it named the nodes as they were
        mission(msg::MISSION_STATE_RUNNING, msg::MISSION_CAUSE_EDITED);
      } else if (const auto* started = std::get_if<Started>(&event)) {
        if (started->fallback) {
          mission(msg::MISSION_STATE_FAILED, msg::MISSION_CAUSE_FAILED);
          mission(msg::MISSION_STATE_FAILED, msg::MISSION_CAUSE_FALLBACK);
        } else {
          mission(msg::MISSION_STATE_RUNNING, msg::MISSION_CAUSE_COMMAND);
        }
        summary.set_fallback_active(started->fallback);
        summary.set_active_node(0);  // the new tree's nodes have yet to report
      }
    }
  }
  // Sends the tick's change events if it has any, and the summary if it is due.
  void send(double now) {
    batch.set_tick(batch.tick() + 1);
    if (batch.events_size() > 0) {
      batch.set_first_sequence(summary.latest_sequence() + 1);
      summary.set_latest_sequence(summary.latest_sequence() + batch.events_size());
      events.put(batch.SerializeAsString());
      batch.clear_events();
    }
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
  api::Trees trees;
  std::array<std::vector<Shown>, 2> shapes;  // of the mission, of the fallback tree
  std::vector<Shown> edited;  // of the mission once the engine reports the edit it has taken
  msg::GetIdentityReply whoami;
  msg::Summary summary;         // also the Api's own record of the mission
  msg::Summary published;       // the last one sent
  msg::ChangeEventBatch batch;  // the events since the last one sent
  std::string commander;        // the client whose command last changed the mission
  std::string holder;           // the client that holds control. Empty: nobody, so anyone commands
  // The last starts and edits, each as client ID + request ID + key, and the reply it got.
  std::deque<std::pair<std::string, std::string>> answered;
  // A start, a stop or a live edit was applied since the last tick. The requests behind it wait for
  // the tick, so the engine's events never mix two commands.
  bool commanded = false;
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

std::string Api::mission() const {
  const std::uint32_t started = state_->summary.library_id();
  return started == 0 ? "" : state_->trees.name(started);
}

void Api::serve(Engine& engine) {
  for (auto& [waiting, answer] : state_->operations) {
    while (!state_->commanded && !state_->worked) {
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
  State& state = *state_;
  msg::Summary& summary = state.summary;
  const bool stopped = summary.state() == msg::MISSION_STATE_STOPPED && state.commanded;
  state.record(events);
  if (stopped) {
    state.mission(msg::MISSION_STATE_STOPPED, msg::MISSION_CAUSE_COMMAND);
  } else if (summary.state() == msg::MISSION_STATE_RUNNING && result && result != Status::Running) {
    const bool done = result == Status::Success;
    state.mission(done ? msg::MISSION_STATE_SUCCEEDED : msg::MISSION_STATE_FAILED,
                  done ? msg::MISSION_CAUSE_COMPLETED : msg::MISSION_CAUSE_FAILED);
  }
  summary.set_fallback_active(summary.fallback_active() && active);
  state.commanded = false;
  state.worked = false;

  state.send(now);
}

}  // namespace poseidon
