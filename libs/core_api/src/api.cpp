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
#include <map>
#include <optional>
#include <regex>
#include <stdexcept>
#include <utility>
#include <variant>
#include <zenoh.hxx>

#include "poseidon/triton/v1/triton.pb.h"
#include "poseidon/triton/values.hpp"
#include "poseidon/version.hpp"

namespace poseidon {
namespace {
namespace msg = triton::v1;
using Queryable = zenoh::Queryable<zenoh::channels::FifoHandler<zenoh::Query>>;

constexpr std::uint32_t kSchemaRevision = 6;  // 6: library/save, library/get, SHA-256
constexpr double kSummaryPeriod = 1.0;        // seconds
constexpr std::size_t kWaitingRequests = 16;  // per operation. Zenoh holds the rest back
constexpr int kMaxOps = 256;  // in one edit, each of which walks the tree on the tick thread
constexpr std::size_t kRemembered = 64;  // replies to commands, for the client that asks again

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

// A mission as the Core starts and edits it: its subtrees expanded and every node numbered.
struct Draft {
  TreeDef def;
  std::uint32_t revision = 1;  // counts its edits
  std::uint32_t next_id = 1;
};
// Gives an ID to every node at or below `node` that has none, depth first.
void number(NodeDef& node, Draft& draft, google::protobuf::RepeatedField<std::uint32_t>* given) {
  if (node.id == 0) {
    node.id = draft.next_id++;
    if (given != nullptr) {
      given->Add(node.id);
    }
  }
  for (NodeDef& child : node.children) {
    number(child, draft, given);
  }
}
// Whether the tree at `node` is within kMaxDepth and has at most `room` nodes, which it uses up.
bool fits(const NodeDef& node, std::size_t& room, std::size_t depth = 1) {
  if (room == 0 || depth > kMaxDepth) {
    return false;
  }
  --room;
  return std::ranges::all_of(
      node.children, [&room, depth](const NodeDef& child) { return fits(child, room, depth + 1); });
}
// The node with that ID at or below `node`, or null.
NodeDef* find(NodeDef& node, std::uint32_t wanted) {
  NodeDef* found = node.id == wanted ? &node : nullptr;
  for (std::size_t child = 0; found == nullptr && child < node.children.size(); ++child) {
    found = find(node.children[child], wanted);
  }
  return found;
}
// Whether a saved tree is named at or below `node`.
bool uses(const NodeDef& node, const Library& library) {
  return library.contains(node.type) ||
         std::ranges::any_of(node.children,
                             [&library](const NodeDef& child) { return uses(child, library); });
}
// Takes the node with that ID, and all below it, out from under `node`.
bool remove(NodeDef& node, std::uint32_t wanted) {
  if (std::erase_if(node.children, [wanted](const NodeDef& child) { return child.id == wanted; }) >
      0) {
    return true;
  }
  return std::ranges::any_of(node.children,
                             [wanted](NodeDef& child) { return remove(child, wanted); });
}

// What reads a literal on the wire, which carries no field names: the types of the ports of the
// node types and the saved subtrees.
struct Ports {
  const Registry* registry;
  const MissionLibrary* missions;
  // The type of a port of a node type or a saved subtree, or null if there is no such port.
  // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
  [[nodiscard]] const Type* type(const std::string& node, const std::string& port) const {
    const std::vector<Port>* ports = nullptr;
    if (const NodeManifest* made = registry->find_node(node)) {
      ports = &made->ports;
    } else if (const TreeDef* saved = missions->find(node)) {
      const std::optional<std::vector<Port>>& interface = saved->interface;
      ports = interface ? &*interface : nullptr;
    }
    if (ports != nullptr) {
      if (const auto found = std::ranges::find(*ports, port, &Port::name); found != ports->end()) {
        return &found->type;
      }
    }
    return nullptr;
  }

  // A binding from the wire, or why its literal is not of the shape the port takes. A literal
  // for a port that no node has cannot be read. It is held as nothing, and the compiler says
  // what is wrong: no such port, or no such node type.
  [[nodiscard]] std::expected<Binding, std::string> read(const std::string& node,
                                                         const msg::PortBinding& sent) const {
    if (!sent.has_literal()) {
      return sent.has_key() ? Binding{Ref{.key = sent.key()}} : Binding{};
    }
    const Type* wanted = type(node, sent.port());
    if (wanted == nullptr) {
      return Value{};
    }
    auto value = triton::from_wire(sent.literal(), *wanted);
    if (!value) {
      return std::unexpected{std::format("port '{}' {}", sent.port(), value.error())};
    }
    return *std::move(value);
  }
  // A node and all below it. A request's node has no ID yet, whatever it says.
  [[nodiscard]] std::expected<NodeDef, std::string> read(const msg::NodeDefinition& sent) const {
    NodeDef node{.type = sent.type(), .ports = {}, .children = {}};
    for (const msg::PortBinding& port : sent.ports()) {
      auto binding = read(sent.type(), port);
      if (!binding) {
        return std::unexpected{std::move(binding).error()};
      }
      node.ports.insert_or_assign(port.port(), *std::move(binding));
    }
    for (const msg::NodeDefinition& below : sent.children()) {
      auto child = read(below);
      if (!child) {
        return child;
      }
      node.children.push_back(*std::move(child));
    }
    return node;
  }
  // A literal is sent as its port's type holds it: every field, in order. One that does not fit,
  // which the compiler has refused or will, is sent as the text a file would hold, and one for a
  // port no node has as nothing.
  void show(msg::NodeDefinition& sent, const NodeDef& node) const {
    sent.set_id(node.id);
    sent.set_type(node.type);
    for (const auto& [name, binding] : node.ports) {
      msg::PortBinding& port = *sent.add_ports();
      port.set_port(name);
      if (const auto* ref = std::get_if<Ref>(&binding)) {
        port.set_key(ref->key);
      } else if (const auto* value = std::get_if<Value>(&binding)) {
        msg::Value& literal = *port.mutable_literal();
        const Type* wanted = type(node.type, name);
        if (wanted == nullptr) {
          continue;  // sent as nothing
        }
        if (const auto fitted = coerce(*value, *wanted)) {
          triton::to_wire(*fitted, *wanted, literal);
        } else {
          literal.set_string_value(to_text(*value));
        }
      }
    }
    for (const NodeDef& child : node.children) {
      show(*sent.add_children(), child);
    }
  }
};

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
  // Whose request an operation takes: anyone's, even without a header, there being always a way
  // to stop the robot. A client's, named in the header. Or only the holder of control's.
  enum class From : std::uint8_t { Anyone, Client, Holder };
  State(const Registry& nodes, MissionLibrary& trees, const Identity& identity,
        const Tree& fallback)
      : registry{&nodes},
        missions{&trees},
        library{&trees.trees()},
        ports{.registry = &nodes, .missions = &trees},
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
    for (const Revision& tree : missions->list()) {
      library_id(tree);
    }
    // serve answers in this order, and a command that applies holds the rest for a tick. So a
    // stop is first: no queue of edits makes it wait. Then control, to take it from their sender.
    add("execution/stop", &State::stop, From::Anyone);
    add("authority/control", &State::control);
    add("catalog/identity", &State::identify);
    add("catalog/nodes", &State::list_nodes);
    add("catalog/types", &State::list_types);
    add("library/list", &State::list_trees);
    add("library/get", &State::get_file);
    add("tree/get", &State::get);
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

  // Declares one operation. A payload that is not its request gets an error reply, and a request
  // without the two IDs gets INVALID_ARGUMENT, unless the operation is for anyone. An operation
  // for the holder is refused to every other client while one holds control. Everything else
  // gets what `handle` fills in. The
  // A start or an edit sent again under its request ID gets its first reply again. The
  // reply is on the operation's own key, so that a query with a wildcard, which several Cores and
  // several operations answer, gets every answer under its own name.
  template <class Request, class Reply>
  void add(const std::string& suffix, void (State::*handle)(Engine&, const Request&, Reply&),
           From from = From::Client) {
    operations.emplace_back(
        session.declare_queryable(zenoh::KeyExpr{prefix + suffix},
                                  zenoh::channels::FifoChannel{kWaitingRequests}, complete()),
        [this, handle, from, key = prefix + suffix](Engine& engine, zenoh::Query& query) {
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
            refuse(reply, msg::RESULT_CODE_INVALID_ARGUMENT,
                   "the header needs a client_id and a request_id");
          } else if (from != From::Holder) {
            (this->*handle)(engine, request, reply);
          } else if (!again(request.header(), key, reply)) {
            if (!holder.empty() && holder != request.header().client_id()) {
              refuse(reply, msg::RESULT_CODE_PERMISSION_DENIED,
                     "another client holds control of this Core");
            } else {
              (this->*handle)(engine, request, reply);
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
    for (const auto& [name, tree] : ports.missions->newest()) {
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
  void list_trees(Engine& /*engine*/, const msg::ListSavedTreesRequest& /*request*/,
                  msg::ListSavedTreesReply& reply) {
    for (const Revision& tree : missions->list()) {
      show(*reply.add_trees(), tree);
    }
  }
  // The ID of a revision until the Core restarts, given at its first use.
  std::uint32_t library_id(const Revision& tree) {
    const auto [known, added] =
        ids.try_emplace(tree.key(), static_cast<std::uint32_t>(saved.size() + 1));
    if (added) {
      saved.push_back(tree);
    }
    return known->second;
  }
  void show(msg::SavedTree& listed, const Revision& tree) {
    listed.set_library_id(library_id(tree));
    listed.set_name(tree.name);
    listed.set_hash(tree.hash);
    const bool subtree = library->at(tree.key()).interface.has_value();
    listed.set_kind(subtree ? msg::TREE_KIND_SUBTREE : msg::TREE_KIND_MISSION);
    const auto draft = drafts.find(listed.library_id());
    listed.set_revision(draft == drafts.end() ? 1 : draft->second.revision);
  }
  // NOLINTNEXTLINE(readability-make-member-function-const): the shape of every operation
  void get_file(Engine& /*engine*/, const msg::GetSavedTreeRequest& request,
                msg::GetSavedTreeReply& reply) {
    const auto found = std::ranges::find(saved, request.hash(), &Revision::hash);
    if (request.hash().empty() || found == saved.end()) {
      refuse(reply, msg::RESULT_CODE_NOT_FOUND, "no saved tree has that hash");
    } else {
      reply.set_file(missions->file(*found));
    }
  }
  void save(Engine& /*engine*/, const msg::SaveTreeRequest& request, msg::SaveTreeReply& reply) {
    if (!missions->keeps()) {
      refuse(reply, msg::RESULT_CODE_NOT_WRITABLE,
             "this Core has no folder to save in: its platform file has no core setting 'state'");
      return;
    }
    worked = true;
    try {
      if (const auto tree = missions->save(request.file())) {
        // It starts as it was saved, without the edits made here. A flying one keeps them, and its
        // revision in the reply says so.
        if (const std::uint32_t known = library_id(*tree);
            summary.state() != msg::MISSION_STATE_RUNNING || summary.library_id() != known) {
          drafts.erase(known);
        }
        show(*reply.mutable_tree(), *tree);
      } else {
        invalid(reply, tree.error());
      }
    } catch (const std::exception& error) {  // the disk is full, or gone: nothing changed
      refuse(reply, msg::RESULT_CODE_INTERNAL, error.what());
    }
  }

  // The draft of the mission with that library ID, made at its first use. Null, and the reply
  // says why, if no mission has that ID or its subtrees do not expand.
  template <class Reply>
  Draft* draft(std::uint32_t wanted, Reply& reply) {
    const TreeDef* mission =
        wanted - 1 < saved.size() ? &library->at(saved[wanted - 1].key()) : nullptr;
    if (mission == nullptr) {
      refuse(reply, msg::RESULT_CODE_NOT_FOUND, "no saved tree has that library ID");
    } else if (mission->interface) {
      refuse(reply, msg::RESULT_CODE_WRONG_KIND, "'" + mission->name + "' is a subtree");
    } else if (const auto found = drafts.find(wanted); found != drafts.end()) {
      return &found->second;
    } else if (auto whole = expand(*mission, *library, *registry); !whole) {
      invalid(reply, whole.error());
    } else {
      Draft& made = drafts[wanted];
      made.def = *std::move(whole);
      number(made.def.root, made, nullptr);
      return &made;
    }
    return nullptr;
  }
  template <class Reply>
  static void invalid(Reply& reply, const std::vector<std::string>& why) {
    std::string errors;
    for (const std::string& error : why) {
      errors += error + '\n';
    }
    refuse(reply, msg::RESULT_CODE_VALIDATION_FAILED, errors);
  }

  void get(Engine& /*engine*/, const msg::GetTreeRequest& request, msg::GetTreeReply& reply) {
    if (const Draft* mission = draft(request.library_id(), reply)) {
      reply.mutable_tree()->set_name(mission->def.name);
      reply.mutable_tree()->set_library_id(request.library_id());
      reply.mutable_tree()->set_revision(mission->revision);
      ports.show(*reply.mutable_tree()->mutable_root(), mission->def.root);
    }
  }
  // Every op on a copy, then the compiler. Only a result that compiles becomes the draft, and
  // the running mission if this is it.
  void edit(Engine& engine, const msg::EditTreeRequest& request, msg::EditTreeReply& reply) {
    Draft* mission = draft(request.library_id(), reply);
    if (mission == nullptr) {
      return;
    }
    reply.set_revision(mission->revision);  // unless the edit applies: also the one to read
    if (request.base_revision() != mission->revision) {
      refuse(reply, msg::RESULT_CODE_STALE_REVISION, "the mission is at another revision");
      return;
    }
    if (request.ops_size() == 0) {  // nothing to do is no new revision
      return;
    }
    Draft next = *mission;
    if (request.ops_size() > kMaxOps) {
      refuse(reply, msg::RESULT_CODE_INVALID_ARGUMENT, "an edit has at most 256 ops");
      return;
    }
    for (const msg::EditOp& change : request.ops()) {
      if (const std::string wrong = apply(next, change, reply); !wrong.empty()) {
        refuse(reply, msg::RESULT_CODE_INVALID_ARGUMENT, wrong);
        reply.clear_assigned();
        return;
      }
    }
    auto tree = compile(next.def, *registry);
    if (!tree) {
      invalid(reply, tree.error());
      reply.clear_assigned();
      return;
    }
    ++next.revision;
    if (summary.state() == msg::MISSION_STATE_RUNNING &&
        summary.library_id() == request.library_id()) {
      std::vector<Shown> shape = shape_of(*tree);
      try {
        if (!engine.edit(std::move(*tree))) {  // no op changes a key, so this is a bug in the Core
          refuse(reply, msg::RESULT_CODE_INTERNAL, "the running mission did not take the edit");
          reply.clear_assigned();
          return;
        }
      } catch (const std::exception& error) {  // a node that cannot be made: nothing changed
        invalid(reply, {error.what()});
        reply.clear_assigned();
        return;
      }
      edited = std::move(shape);
      summary.set_revision(next.revision);
      commander = request.header().client_id();
      commanded = true;
      reply.set_live(true);
    }
    *mission = std::move(next);
    reply.set_revision(mission->revision);
  }
  // Puts the nodes of each saved subtree the node names in the place of its name, as the mission
  // had it done at its first read. Returns what is wrong with a use, or nothing.
  [[nodiscard]] std::string inlined(NodeDef& node) const {
    if (const auto errors = ports.missions->pin(node); !errors.empty()) {
      return errors.front();
    }
    if (!uses(node, *library)) {
      return {};
    }
    auto whole = expand({.name = "", .keys = {}, .root = node}, *library, *registry);
    if (!whole) {
      return whole.error().front();
    }
    if (!whole->keys.empty()) {  // engine.edit takes no new keys
      return "a subtree with keys of its own cannot be inserted yet";
    }
    node = std::move(whole->root);
    return {};
  }
  // One op on the draft. Returns what is wrong with it, or nothing.
  std::string apply(Draft& next, const msg::EditOp& change, msg::EditTreeReply& reply) const {
    NodeDef& root = next.def.root;
    if (change.has_set()) {
      NodeDef* node = find(root, change.set().node());
      if (node == nullptr) {
        return "set: no such node";
      }
      const auto binding = ports.read(node->type, change.set().binding());
      if (!binding) {
        return "set: " + binding.error();
      }
      node->ports.erase(change.set().binding().port());
      if (!std::holds_alternative<Unbound>(*binding)) {
        node->ports.emplace(change.set().binding().port(), *binding);
      }
    } else if (change.has_insert()) {
      NodeDef* parent = find(root, change.insert().parent());
      if (parent == nullptr) {
        return "insert: no such parent";
      }
      auto node = ports.read(change.insert().node());
      if (!node) {
        return "insert: " + node.error();
      }
      if (const std::string wrong = inlined(*node); !wrong.empty()) {
        return "insert: " + wrong;
      }
      number(*node, next, reply.mutable_assigned());
      const std::size_t position =
          std::min<std::size_t>(change.insert().position(), parent->children.size());
      parent->children.insert(parent->children.begin() + static_cast<std::ptrdiff_t>(position),
                              *std::move(node));
      // Checked here and not left to the compiler, so that no later op walks an oversize tree.
      if (std::size_t room = kMaxNodes; !fits(root, room)) {
        return "insert: the tree would be too large or too deep";
      }
    } else if (!change.has_remove() || !remove(root, change.remove().node())) {
      return change.has_remove() ? "remove: no such node below the root" : "an op is empty";
    }
    return {};
  }

  // Control goes to the client the request names. Any client takes it for itself, which is also
  // how a station takes over from one that is out of reach. Only the holder passes it on.
  void control(Engine& /*engine*/, const msg::SetControlRequest& request,
               msg::SetControlReply& reply) {
    const std::string& sender = request.header().client_id();
    if (!request.holder().empty() && request.holder().size() != sender.size()) {
      refuse(reply, msg::RESULT_CODE_INVALID_ARGUMENT, "holder is a client ID or empty");
    } else if (request.holder() != sender && holder != sender) {
      refuse(reply, msg::RESULT_CODE_PERMISSION_DENIED,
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
    const Draft* mission = draft(wanted, reply);
    const bool busy = summary.state() == msg::MISSION_STATE_RUNNING;
    if (mission == nullptr) {
      return;
    }
    reply.set_revision(mission->revision);
    if (busy && summary.library_id() == wanted) {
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
  void launch(Engine& engine, const Draft& mission, std::uint32_t wanted,
              msg::StartMissionReply& reply) {
    auto tree = compile(mission.def, *registry);
    if (!tree) {
      invalid(reply, tree.error());
      return;
    }
    std::vector<Shown> shape = shape_of(*tree);
    try {
      engine.start(std::move(*tree));
    } catch (const std::exception& error) {  // a node that cannot be made: nothing changed
      invalid(reply, {error.what()});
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
  MissionLibrary* missions;
  const Library* library;  // the trees of `missions`
  Ports ports;
  std::vector<Revision> saved;               // by library ID - 1
  std::map<std::string, std::uint32_t> ids;  // the library ID of a revision, by its key
  std::map<std::uint32_t, Draft> drafts;     // by library ID: the missions used since boot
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
  return started == 0 ? "" : state_->saved.at(started - 1).name;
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
