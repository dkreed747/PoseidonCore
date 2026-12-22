"""A first client of a Poseidon Core: lists missions, flies one, or stops it."""

import queue
import sys
import uuid
from pathlib import Path

import zenoh
from poseidon.triton.v1 import triton_pb2 as triton

RUNNING = triton.MISSION_STATE_RUNNING


def connect():
    """Opens a Zenoh session to the Core on this machine."""
    config = zenoh.Config()
    config.insert_json5("mode", '"client"')
    config.insert_json5("scouting/multicast/enabled", "false")
    config.insert_json5("connect/endpoints", '["tcp/127.0.0.1:7447"]')
    try:
        return zenoh.open(config)
    except zenoh.ZError as error:
        sys.exit(f"no Core on this machine: {error}")


def client_id():
    """This client's UUID, made on the first run and kept in a file."""
    file = Path("client-id")
    if not file.exists():
        file.write_text(str(uuid.uuid4()))
    return uuid.UUID(file.read_text()).bytes


def ask(session, core, request, reply):
    """Sends a request to a Core and returns its reply, read into `reply`."""
    operation = request.DESCRIPTOR.GetOptions().Extensions[triton.operation]
    request.header.client_id = client_id()
    request.header.request_id = uuid.uuid4().bytes
    for timeout in (2, 4, 8):  # seconds. Every try sends the same request ID
        for answer in session.get(
            f"poseidon/{core}/v1/{operation.key}",
            payload=request.SerializeToString(),
            timeout=timeout,
        ):
            if answer.ok:
                reply.ParseFromString(answer.ok.payload.to_bytes())
                if reply.header.code != triton.RESULT_CODE_OK:
                    code = triton.ResultCode.Name(reply.header.code)
                    sys.exit(f"{operation.key}: {code}: {reply.header.message}")
                return reply
    sys.exit(f"{operation.key}: no answer")


def find_core(session):
    """The ID of the Core that answers, as text."""
    reply = ask(session, "*", triton.GetIdentityRequest(), triton.GetIdentityReply())
    print(f"Core {reply.participant_name}, version {reply.core_version}")
    return str(uuid.UUID(bytes=reply.participant_id))


def missions(session, core):
    """The saved missions, the newest revision of a name first."""
    request = triton.ListSavedTreesRequest()
    reply = ask(session, core, request, triton.ListSavedTreesReply())
    return [tree for tree in reply.trees if tree.kind == triton.TREE_KIND_MISSION]


def start(session, core, name):
    """Starts a mission and follows it to its end. Returns the state it ended in."""
    found = [one for one in missions(session, core) if one.name == name]
    if not found:
        sys.exit(f"no saved mission is '{name}'")
    feed = queue.Queue()  # what the Core publishes, from before the start
    session.declare_subscriber(f"poseidon/{core}/v1/status/*", feed.put)
    request = triton.StartMissionRequest(library_id=found[0].library_id)
    reply = ask(session, core, request, triton.StartMissionReply())
    print(triton.Outcome.Name(reply.outcome))
    return follow(session, core, feed, request.library_id)


def follow(session, core, feed, library_id):
    """Prints the events of a mission until it ends. Returns the state it ended in."""
    now = catch_up(session, core)
    read = 0  # the number of the last event that the feed brought
    while now.library_id == library_id:
        if now.state != RUNNING and read >= now.latest_sequence:
            return now.state
        try:
            sample = feed.get(timeout=5)  # a Core sends a summary every second
        except queue.Empty:
            sys.exit("the Core went silent")
        if str(sample.key_expr).endswith("/summary"):
            message = triton.Summary.FromString(sample.payload.to_bytes())
            first, events = message.latest_sequence + 1, []
        else:
            message = triton.ChangeEventBatch.FromString(sample.payload.to_bytes())
            first, events = message.first_sequence, message.events
        if message.boot != now.boot:
            sys.exit("the Core restarted")
        if first > max(read, now.latest_sequence) + 1:
            print("events were lost")
            now = catch_up(session, core)
        for number, event in enumerate(events, first):
            new = number > now.latest_sequence
            if new or not event.HasField("node_status"):
                print(number, show(event))
            if new and event.HasField("mission"):
                now.state = event.mission.state
        read = first + len(events) - 1
    sys.exit("another mission was started")


def catch_up(session, core):
    """Prints the last status of every node, and returns the summary."""
    request = triton.GetMissionStateRequest()
    reply = ask(session, core, request, triton.GetMissionStateReply())
    for node in reply.nodes:
        print(show(node))
    return reply.summary


def show(message):
    """A message on one line."""
    return " ".join(str(message).split())


def stop(session, core):
    """Stops whatever flies."""
    reply = ask(session, core, triton.StopMissionRequest(), triton.StopMissionReply())
    print(triton.Outcome.Name(reply.outcome))


def main(command="", name=""):
    with connect() as session:
        if command == "missions":
            for mission in missions(session, find_core(session)):
                print(mission.name, mission.hash.hex()[:6])
        elif command == "start" and name:
            state = start(session, find_core(session), name)
            print(triton.MissionState.Name(state))
            return state != triton.MISSION_STATE_SUCCEEDED
        elif command == "stop":
            stop(session, find_core(session))
        else:
            return "usage: client.py missions | start <name> | stop"


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
