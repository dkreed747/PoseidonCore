#include "poseidon/core/api.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <limits>
#include <regex>
#include <stdexcept>
#include <utility>
#include <variant>
#include <zenoh.hxx>

#include "poseidon/triton/v1/triton.pb.h"
#include "poseidon/version.hpp"

namespace poseidon {
namespace {
namespace msg = triton::v1;
using Queryable = zenoh::Queryable<zenoh::channels::FifoHandler<zenoh::Query>>;

constexpr std::uint32_t kSchemaRevision = 1;
constexpr std::uint32_t kRevision = 1;  // a saved tree has one revision until trees are edited
constexpr double kSummaryPeriod = 1.0;  // seconds
constexpr std::size_t kWaitingRequests = 16;  // per operation. Zenoh holds the rest back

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
  static constexpr std::array kKinds{msg::TYPE_KIND_BOOL, msg::TYPE_KIND_INTEGER,
                                     msg::TYPE_KIND_FLOAT, msg::TYPE_KIND_STRING,
                                     msg::TYPE_KIND_LIST};  // in the order of Type
  node.set_type(type);
  node.set_kind(kind);
  for (const Port& port : ports) {
    msg::PortSpec& spec = *node.add_ports();
    spec.set_name(port.name);
    spec.set_direction(port.direction == Port::Direction::In ? msg::PORT_DIRECTION_INPUT
                                                             : msg::PORT_DIRECTION_OUTPUT);
    spec.set_description(port.description);
    spec.mutable_type()->set_kind(kKinds.at(std::to_underlying(port.type)));
    if (port.type == Type::Vec) {
      spec.mutable_type()->mutable_element()->set_kind(msg::TYPE_KIND_FLOAT);
    }
  }
}

// A node's ID on the wire: its index in the engine's tree plus one, so that 0 can mean "no node".
std::uint32_t wire_id(std::size_t index) { return static_cast<std::uint32_t>(index + 1); }

// Which nodes are behaviors: the ones without children.
std::vector<bool> leaves_of(const Tree& tree) {
  std::vector<bool> leaves;
  leaves.reserve(tree.nodes.size());
  for (const Tree::Node& node : tree.nodes) {
    leaves.push_back(node.children.empty());
  }
  return leaves;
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

template <class Reply>
void refuse(Reply& reply, msg::ResultCode code, const std::string& message) {
  reply.mutable_header()->set_code(code);
  reply.mutable_header()->set_message(message);
}
}  // namespace

struct Api::State {
  State(const Registry& nodes, const Library& trees, const Identity& identity, const Tree& fallback)
      : registry{&nodes},
        library{&trees},
        leaves{std::vector<bool>{}, leaves_of(fallback)},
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
    // The time of the start counts up across restarts, and needs no file to remember it.
    whoami.set_boot(
        static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::seconds>(
                                       std::chrono::system_clock::now().time_since_epoch())
                                       .count()));
    summary.set_boot(whoami.boot());
    summary.set_state(msg::MISSION_STATE_IDLE);
    batch.set_boot(whoami.boot());
    for (const auto& entry : trees) {  // a library ID is the tree's place in name order, from 1
      saved.push_back(&entry);
    }
    add("catalog/identity", &State::identify);
    add("catalog/nodes", &State::list_nodes);
    add("library/list", &State::list_trees);
    add("execution/start", &State::start);
    add("execution/stop", &State::stop);
    add("execution/state", &State::state);
  }

  [[nodiscard]] zenoh::Publisher publisher(const std::string& suffix,
                                           const google::protobuf::Message& message,
                                           zenoh::Priority priority) const {
    zenoh::Session::PublisherOptions options;
    options.priority = priority;
    options.encoding = encoding(message);
    return session.declare_publisher(zenoh::KeyExpr{prefix + suffix}, std::move(options));
  }

  // Declares one operation. A payload that is not its request gets an error reply, and a request
  // without the two IDs gets INVALID_ARGUMENT. Everything else gets what `handle` fills in. The
  // reply is on the operation's own key, so that a query with a wildcard, which several Cores and
  // several operations answer, gets every answer under its own name.
  template <class Request, class Reply>
  void add(const std::string& suffix, void (State::*handle)(Engine&, const Request&, Reply&)) {
    operations.emplace_back(
        session.declare_queryable(zenoh::KeyExpr{prefix + suffix},
                                  zenoh::channels::FifoChannel{kWaitingRequests}, complete()),
        [this, handle, key = prefix + suffix](Engine& engine, zenoh::Query& query) {
          Request request;
          Reply reply;
          const auto payload = query.get_payload();
          if (!request.ParseFromString(payload ? payload->get().as_string() : std::string{})) {
            zenoh::Query::ReplyErrOptions plain;
            plain.encoding = zenoh::Encoding{"text/plain"};
            query.reply_err("the payload is not a " + request.GetTypeName(), std::move(plain));
            return;
          }
          if (request.header().client_id().size() != 16 ||
              request.header().request_id().size() != 16) {
            refuse(reply, msg::RESULT_CODE_INVALID_ARGUMENT,
                   "the header needs a client_id and a request_id");
          } else {
            (this->*handle)(engine, request, reply);
          }
          zenoh::Query::ReplyOptions sent;
          sent.encoding = encoding(reply);
          query.reply(zenoh::KeyExpr{key}, reply.SerializeAsString(), std::move(sent));
        });
  }

  // NOLINTNEXTLINE(readability-make-member-function-const): the shape of every operation
  void identify(Engine& /*engine*/, const msg::GetIdentityRequest& /*request*/,
                msg::GetIdentityReply& reply) {
    reply = whoami;
  }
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
    for (const auto* tree : saved) {
      if (tree->second.interface) {
        describe(*reply.add_nodes(), tree->first, msg::NODE_KIND_SUBTREE, *tree->second.interface);
      }
    }
  }
  void list_trees(Engine& /*engine*/, const msg::ListSavedTreesRequest& /*request*/,
                  msg::ListSavedTreesReply& reply) {
    for (const auto* tree : saved) {
      msg::SavedTree& listed = *reply.add_trees();
      listed.set_library_id(static_cast<std::uint32_t>(reply.trees_size()));
      listed.set_name(tree->first);
      listed.set_kind(tree->second.interface ? msg::TREE_KIND_SUBTREE : msg::TREE_KIND_MISSION);
      listed.set_revision(kRevision);
    }
  }

  // The start policy is to refuse while another mission runs. The fallback tree is no mission.
  void start(Engine& engine, const msg::StartMissionRequest& request,
             msg::StartMissionReply& reply) {
    const std::uint32_t wanted = request.library_id();
    const TreeDef* mission = wanted - 1 < saved.size() ? &saved[wanted - 1]->second : nullptr;
    const bool busy = summary.state() == msg::MISSION_STATE_RUNNING;
    reply.set_revision(kRevision);
    if (mission == nullptr) {
      refuse(reply, msg::RESULT_CODE_NOT_FOUND, "no saved tree has that library ID");
    } else if (mission->interface) {
      refuse(reply, msg::RESULT_CODE_WRONG_KIND, "'" + mission->name + "' is a subtree");
    } else if (busy && summary.library_id() == wanted) {
      reply.set_outcome(msg::OUTCOME_NO_EFFECT);
    } else if (busy) {
      reply.set_active_library_id(summary.library_id());
      refuse(reply, msg::RESULT_CODE_BUSY, "another mission is running");
    } else {
      launch(engine, *mission, wanted, reply);
    }
    if (reply.outcome() == msg::OUTCOME_APPLIED) {
      commander = request.header().client_id();
    }
  }
  void launch(Engine& engine, const TreeDef& mission, std::uint32_t wanted,
              msg::StartMissionReply& reply) {
    auto tree = expand(mission, *library, *registry).and_then([this](const TreeDef& whole) {
      return compile(whole, *registry);
    });
    if (!tree) {
      std::string errors;
      for (const std::string& error : tree.error()) {
        errors += error + '\n';
      }
      refuse(reply, msg::RESULT_CODE_VALIDATION_FAILED, errors);
      return;
    }
    leaves[0] = leaves_of(*tree);
    engine.start(std::move(*tree));
    summary.set_state(msg::MISSION_STATE_RUNNING);
    summary.set_library_id(wanted);
    summary.set_revision(kRevision);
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
  }

  // Records a change of the mission's state as a change event.
  void mission(msg::MissionState state, msg::MissionCause cause) {
    summary.set_state(state);
    msg::MissionChanged& changed = *batch.add_events()->mutable_mission();
    changed.set_state(state);
    changed.set_library_id(summary.library_id());
    changed.set_revision(summary.revision());
    changed.set_cause(cause);
    if (cause == msg::MISSION_CAUSE_COMMAND) {
      changed.set_client_id(commander);
    }
  }

  // Turns what the engine did in one tick into change events, in order.
  void record(const std::vector<Event>& happened) {
    static constexpr std::array kStatuses{msg::NODE_STATUS_SUCCESS, msg::NODE_STATUS_FAILURE,
                                          msg::NODE_STATUS_RUNNING};  // in the order of Status
    for (const Event& event : happened) {
      if (const auto* changed = std::get_if<StatusChanged>(&event)) {
        msg::NodeStatusChanged& status = *batch.add_events()->mutable_node_status();
        status.set_node(wire_id(changed->node));
        status.set_status(changed->status ? kStatuses.at(std::to_underlying(*changed->status))
                                          : msg::NODE_STATUS_IDLE);
        if (changed->status == Status::Running &&
            leaves.at(summary.fallback_active() ? 1 : 0).at(changed->node)) {
          summary.set_active_node(status.node());
        } else if (changed->status != Status::Running && summary.active_node() == status.node()) {
          summary.set_active_node(0);
        }
      } else if (const auto* fault = std::get_if<Fault>(&event)) {
        msg::FaultRaised& raised = *batch.add_events()->mutable_fault();
        raised.set_node(fault->node ? wire_id(*fault->node) : 0);
        raised.set_description(fault->what);
        summary.set_fault_count(summary.fault_count() + 1);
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
  const Library* library;
  std::vector<const Library::value_type*> saved;  // by library ID - 1
  std::array<std::vector<bool>, 2> leaves;        // of the mission, of the fallback tree
  msg::GetIdentityReply whoami;
  msg::Summary summary;         // also the Api's own record of the mission
  msg::Summary published;       // the last one sent
  msg::ChangeEventBatch batch;  // the events since the last one sent
  std::string commander;        // the client whose command last changed the mission
  // A start or a stop was applied since the last tick. The requests behind it wait for the tick,
  // so the engine's events never mix two commands.
  bool commanded = false;
  double summarized = -std::numeric_limits<double>::infinity();
  std::string prefix;
  zenoh::Session session;
  zenoh::Publisher summaries;
  zenoh::Publisher events;
  zenoh::LivelinessToken alive;
  std::vector<std::pair<Queryable, std::function<void(Engine&, zenoh::Query&)>>> operations;
};

Api::Api(const Registry& registry, const Library& library, const Identity& identity,
         const Tree& fallback)
    : state_{std::make_unique<State>(registry, library, identity, fallback)} {}

Api::~Api() = default;

void Api::serve(Engine& engine) {
  for (auto& [waiting, answer] : state_->operations) {
    while (!state_->commanded) {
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

  state.send(now);
}

}  // namespace poseidon
