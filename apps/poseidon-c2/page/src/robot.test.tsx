import { create, type DescMessage, fromBinary, type MessageInitShape, toBinary } from "@bufbuild/protobuf";
import { renderToStaticMarkup } from "react-dom/server";
import { afterEach, beforeEach, expect, test, vi } from "vitest";
import {
  ChangeEventBatchSchema,
  CheckTreeReplySchema,
  EditTreeReplySchema,
  GetFailureReplySchema,
  GetIdentityReplySchema,
  GetMissionStateReplySchema,
  GetSavedTreeReplySchema,
  GetTreeReplySchema,
  KeyRole,
  ListKeysReplySchema,
  ListSavedTreesReplySchema,
  ListNodesReplySchema,
  ListTypesReplySchema,
  GetTreeRequestSchema,
  MissionCause,
  MissionChangedSchema,
  MissionState,
  NodeKind,
  NodeStatus,
  ReadKeysReplySchema,
  type RecordedChangeSchema,
  ResultCode,
  SaveTreeReplySchema,
  SetControlReplySchema,
  SetControlRequestSchema,
  StopMissionReplySchema,
  StopMissionRequestSchema,
  type Summary,
  SummarySchema,
  TreeKind,
  TypeKind,
} from "./generated/poseidon/triton/v1/triton_pb";
import { Drawn } from "./drawn";
import { headline, Panel } from "./panel";
import { Robot } from "./robot";
import { me } from "./triton";

let answers: Record<string, () => Response | Promise<Response>>;
let asked: { operation: string; body: Uint8Array }[];
let robot: Robot;

const reply =
  <Desc extends DescMessage>(schema: Desc, fields: MessageInitShape<Desc>) =>
  () =>
    new Response(toBinary(schema, create(schema, fields)) as Uint8Array<ArrayBuffer>);
const noAnswer = () => new Response("", { status: 504 });
const valueOf = (boot: number, value: number) =>
  reply(ReadKeysReplySchema, {
    boot,
    values: [{ key: "example.level", value: { kind: { case: "floatValue", value } }, ageMs: 200n }],
  });
const summaryOf = (fields: Partial<Summary> = {}) => ({
  ...create(SummarySchema, { boot: 7, libraryId: 1, revision: 1, state: MissionState.RUNNING }),
  ...fields,
});
const hearSummary = (fields?: Partial<Summary>) => robot.hear({ summary: summaryOf(fields) });
const hearMission = (firstSequence: bigint, fields: MessageInitShape<typeof MissionChangedSchema>, boot = 7) =>
  robot.hear({
    events: create(ChangeEventBatchSchema, {
      boot,
      firstSequence,
      events: [{ event: { case: "mission", value: create(MissionChangedSchema, fields) } }],
    }),
  });
const treeOf = (name: string, libraryId = 1, revision = 1) =>
  reply(GetTreeReplySchema, { tree: { name, libraryId, revision, root: { type: "example.Fly", path: "1" } } });
const hearFault = (description: string, boot = 7) =>
  robot.hear({
    events: create(ChangeEventBatchSchema, {
      boot,
      events: [{ event: { case: "fault", value: { node: "3", description } } }],
    }),
  });
const stopIds = () =>
  asked
    .filter(({ operation }) => operation === "execution/stop")
    .map(({ body }) => fromBinary(StopMissionRequestSchema, body).header?.requestId.join());
const timesAsked = (operation: string) => asked.filter((one) => one.operation === operation).length;
const shown = () =>
  renderToStaticMarkup(<Panel robot={robot} connected />)
    .replace(/<[^>]*>/g, " ")
    .replace(/\s+/g, " ");

beforeEach(async () => {
  vi.useFakeTimers();
  asked = [];
  answers = {
    "catalog/identity": reply(GetIdentityReplySchema, { participantName: "auv1" }),
    "catalog/types": reply(ListTypesReplySchema, {}),
    "catalog/keys": reply(ListKeysReplySchema, { keys: [{ name: "example.level" }] }),
    "execution/state": reply(GetMissionStateReplySchema, { summary: summaryOf(), role: "scout" }),
    "catalog/nodes": reply(ListNodesReplySchema, {}),
    "tree/get": treeOf("patrol"),
    "blackboard/read": valueOf(7, 2),
    "library/list": reply(ListSavedTreesReplySchema, {}),
  };
  vi.stubGlobal("fetch", async (url: string, { body }: { body: Uint8Array }) => {
    const operation = url.split("/v1/")[1]!;
    asked.push({ operation, body });
    return answers[operation]!();
  });
  const held = new Map<string, Promise<unknown>>();
  const request = (name: string, read: () => Promise<unknown>) => {
    const done = (held.get(name) ?? Promise.resolve()).then(read, read);
    held.set(name, done);
    return done;
  };
  vi.stubGlobal("navigator", { locks: { request } });
  robot = new Robot("some-id", () => {});
  hearSummary();
  await robot.look();
});
afterEach(() => {
  hearSummary({ state: MissionState.STOPPED });
  me.name = "";
  vi.useRealTimers();
});

test("a robot shows its name, mission, role and values", () => {
  expect(shown()).toContain("auv1 patrol running nobody holds control, its role is scout");
  expect(shown()).toContain("example.level 2.0 &lt; 1 s");
});

test("only the values are asked again while the same mission goes on", async () => {
  hearSummary();
  await robot.look();
  expect(timesAsked("blackboard/read")).toBe(2);
  expect(timesAsked("catalog/keys")).toBe(1);
  expect(timesAsked("execution/state")).toBe(1);
});

test("another mission is never shown under the name of the last", async () => {
  hearSummary({ libraryId: 2 });
  expect(headline(robot)).toBe("running");
  answers["execution/state"] = reply(GetMissionStateReplySchema, { summary: summaryOf({ libraryId: 2 }) });
  answers["tree/get"] = treeOf("return", 2);
  await robot.look();
  expect(headline(robot)).toBe("return running");
});

test("the tree of a mission shows, and is read again only once an edit has changed it", async () => {
  expect(shown()).toContain("The mission tree, patrol");
  await robot.look();
  expect(timesAsked("tree/get")).toBe(1);
  hearMission(1n, { state: MissionState.RUNNING, libraryId: 1, revision: 2, cause: MissionCause.EDITED });
  answers["tree/get"] = treeOf("patrol", 1, 2);
  await robot.look();
  expect(robot.boot.tree?.revision).toBe(2);
  expect(timesAsked("tree/get")).toBe(2);
  expect(timesAsked("execution/state")).toBe(1);
});

test("the fallback tree takes the place of the mission's, whose name stays", async () => {
  hearMission(1n, { state: MissionState.FAILED, libraryId: 1, revision: 1, cause: MissionCause.FALLBACK });
  hearSummary({ state: MissionState.FAILED, fallbackActive: true, latestSequence: 1n });
  expect(robot.boot.tree).toBeUndefined();
  answers["execution/state"] = reply(GetMissionStateReplySchema, {
    summary: summaryOf({ state: MissionState.FAILED, latestSequence: 1n }),
    nodesOfFallback: true,
  });
  answers["tree/get"] = treeOf("surface", 0, 0);
  await robot.look();
  expect(shown()).toContain("patrol failed, the fallback tree is flying");
  expect(shown()).toContain("The fallback tree, surface");
  expect(treesAsked().filter(({ fallback }) => fallback)).toHaveLength(1);
});

const treesAsked = () =>
  asked.filter(({ operation }) => operation === "tree/get").map(({ body }) => fromBinary(GetTreeRequestSchema, body));
const notFound = reply(GetTreeReplySchema, { header: { code: ResultCode.NOT_FOUND, message: "no saved tree" } });

test("the fallback tree shows though its mission was deleted, and what is gone is asked for once", async () => {
  const summary = summaryOf({ state: MissionState.FAILED, fallbackActive: true });
  answers["execution/state"] = reply(GetMissionStateReplySchema, { summary, nodesOfFallback: true });
  answers["tree/get"] = () => (treesAsked().at(-1)!.fallback ? treeOf("surface", 0, 0)() : notFound());
  robot = new Robot("some-id", () => {});
  asked = [];
  hearSummary(summary);
  await robot.look();
  await robot.look();
  expect(treesAsked().map(({ fallback }) => fallback).sort()).toEqual([false, true]);
  expect(shown()).toContain("The fallback tree, surface");
  expect(shown()).not.toContain("up to date");
});

test("a mission that ended and was deleted is said to be gone, without an alarm", async () => {
  expect(shown()).not.toContain("not saved any more");
  const ended = summaryOf({ libraryId: 2, state: MissionState.STOPPED });
  answers["execution/state"] = reply(GetMissionStateReplySchema, { summary: ended });
  answers["tree/get"] = notFound;
  hearSummary(ended);
  expect(shown()).not.toContain("not saved any more");
  await robot.look();
  await robot.look();
  expect(treesAsked()).toHaveLength(2);
  expect(shown()).toContain("The tree that flew is not saved any more");
  expect(shown()).not.toContain("up to date");
});

test.each([
  ["edited", treeOf("patrol", 1, 2)],
  ["deleted", notFound],
])("a mission that was %s on the ground, saved again and started shows the tree that flies", async (_, onTheGround) => {
  const ended = summaryOf({ state: MissionState.STOPPED });
  answers["execution/state"] = reply(GetMissionStateReplySchema, { summary: ended });
  answers["tree/get"] = onTheGround;
  robot = new Robot("some-id", () => {});
  hearSummary(ended);
  await robot.look();
  expect(robot.boot.hasMissionTree).toBe(false);
  answers["execution/state"] = reply(GetMissionStateReplySchema, { summary: summaryOf() });
  answers["tree/get"] = treeOf("patrol");
  hearSummary();
  await robot.look();
  expect(robot.boot.hasMissionTree).toBe(true);
  asked = [];
  await robot.look();
  expect(treesAsked()).toHaveLength(0);
});

test("a state that cannot be read holds up no value", async () => {
  hearSummary({ latestSequence: 5n });
  answers["execution/state"] = noAnswer;
  answers["blackboard/read"] = valueOf(7, 3);
  await robot.look();
  expect(shown()).toContain("example.level 3.0");
  expect(shown()).toContain("Not all of what is below is up to date");
});

test("a fallback flight is an alarm", () => {
  expect(robot.needsAttention).toBe(false);
  hearSummary({ state: MissionState.FAILED, fallbackActive: true });
  expect(robot.needsAttention).toBe(true);
  expect(renderToStaticMarkup(<Panel robot={robot} connected />)).toContain('class="mission alarm"');
  hearSummary({ state: MissionState.FAILED });
  expect(robot.needsAttention).toBe(false);
});

type Change = MessageInitShape<typeof RecordedChangeSchema>;
const nodeIs = (status: NodeStatus): Change => ({ change: { case: "node", value: { node: "1", status } } });
const lookBackAt = async (...changesOfTicks: Change[][]) => {
  const value = { kind: { case: "floatValue" as const, value: 9 } };
  const written: Change = { change: { case: "value", value: { key: "example.level", value } } };
  const first = { beforeFailureMs: 500n, root: { type: "example.Fly", path: "1" }, visited: new Uint8Array([1]) };
  answers["execution/failure"] = reply(GetFailureReplySchema, {
    mission: "patrol",
    revision: 3,
    keys: [{ name: "example.level" }],
    ticks: [{ ...first, changes: [written] }, ...changesOfTicks.map((changes) => ({ changes }))],
  });
  await robot.lookBackAtFailure();
};

test("looking back shows the failure in place of what is live, with the mission of now and Stop above it", async () => {
  await lookBackAt([nodeIs(NodeStatus.FAILURE)]);
  expect(shown()).toContain("patrol running");
  expect(shown()).toContain("Stop auv1");
  expect(shown()).toContain("Looking back at patrol, revision 3");
  expect(shown()).toContain("It failed at: example.Fly 1");
  expect(shown()).toContain("example.level 9.0");
  expect(shown()).not.toContain("example.level 2.0");
  expect(shown()).not.toContain("The mission tree");
  robot.backToNow();
  expect(shown()).toContain("example.level 2.0");
});

test("a failure that is looked at stays when the Core that kept it restarts", async () => {
  await lookBackAt();
  hearSummary({ boot: 8 });
  expect(shown()).toContain("example.level 9.0");
});

test("the tick that was gone to is shown", async () => {
  await lookBackAt([nodeIs(NodeStatus.FAILURE)]);
  expect(shown()).toContain("The tick in which it failed , of the last 0.5 s");
  robot.lookBack!.goTo(1);
  expect(shown()).toContain("0.5 s before the failure , of the last 0.5 s");
  expect(shown()).not.toContain("It failed at");
});

test("a node that failed in the tick before too is named again", async () => {
  await lookBackAt([nodeIs(NodeStatus.FAILURE)], []);
  expect(shown()).toContain("node 1 example.Fly failure , as in the tick before");
});

test("a mission that no node failed says why above its tree", async () => {
  await lookBackAt([{ change: { case: "fault", value: { description: "past its time limit" } } }]);
  expect(shown()).toContain("No node failed the mission: past its time limit");
});

test("a newer failure can be looked at from the one before, and leaving ends what is asked", async () => {
  await lookBackAt();
  const first = robot.lookBack!;
  const left = vi.spyOn(first, "leave");
  expect(shown()).toContain("Look back at the last failure");
  void robot.lookBackAtFailure();
  expect(left).toHaveBeenCalledOnce();
  const second = vi.spyOn(robot.lookBack!, "leave");
  robot.backToNow();
  expect(second).toHaveBeenCalledOnce();
});

test("a robot that has no failure says so", async () => {
  const message = "no mission has failed since this Core started";
  answers["execution/failure"] = reply(GetFailureReplySchema, { header: { code: ResultCode.NOT_FOUND, message } });
  await robot.lookBackAtFailure();
  expect(shown()).toContain(message);
});

test("the tree of a silent robot is grey and stands still", () => {
  const classes = () => renderToStaticMarkup(<Panel robot={robot} connected />).match(/class="(tree[^"]*)"/)?.[1];
  expect(classes()).toBe("tree");
  vi.advanceTimersByTime(4000);
  expect(classes()).toBe("tree old silent");
  expect(shown()).toContain("ran when last heard");
});

test("events that were lost are made up for with the state of the mission", async () => {
  hearSummary({ latestSequence: 5n });
  answers["execution/state"] = reply(GetMissionStateReplySchema, {
    summary: summaryOf({ latestSequence: 5n }),
    nodes: [{ node: "1", status: NodeStatus.RUNNING }],
  });
  await robot.look();
  expect(robot.boot.live.statuses.get("1")).toBe(NodeStatus.RUNNING);
  await robot.look();
  expect(timesAsked("execution/state")).toBe(2);
});

test("a mission that was edited after it ended is not shown with the results of what flew", async () => {
  const ended = summaryOf({ state: MissionState.STOPPED, latestSequence: 4n });
  const nodes = [{ node: "1", status: NodeStatus.FAILURE }];
  answers["execution/state"] = reply(GetMissionStateReplySchema, { summary: ended, nodes });
  hearSummary(ended);
  await robot.look();
  expect(shown()).toContain("patrol, as it was when it ended");
  expect(robot.statuses.get("1")).toBe(NodeStatus.FAILURE);
  answers["tree/get"] = treeOf("patrol", 1, 2);
  robot = new Robot("some-id", () => {});
  hearSummary(ended);
  await robot.look();
  expect(shown()).toContain("patrol, edited after it ended");
  expect(robot.statuses.size).toBe(0);
});

test("a reply that comes after a restart of the Core changes nothing of the new one", async () => {
  let answerLate = (_: Response) => {};
  const late = () => new Promise<Response>((answer) => (answerLate = answer));
  for (const [operation, answer] of [
    [
      "execution/state",
      reply(GetMissionStateReplySchema, {
        summary: summaryOf({ latestSequence: 9n }),
        nodes: [{ node: "1", status: NodeStatus.RUNNING }],
        restartNote: "from before",
      }),
    ],
    ["tree/get", treeOf("before")],
  ] as const) {
    robot = new Robot("some-id", () => {});
    const usual = answers[operation]!;
    answers[operation] = late;
    hearSummary();
    const looked = robot.look();
    await vi.advanceTimersByTimeAsync(10);
    hearSummary({ boot: 8 });
    answers[operation] = usual;
    answerLate(answer());
    await looked;
    expect(robot.boot).toMatchObject({ number: 8, mission: undefined, missionTree: undefined, treeRead: "" });
    expect(robot.boot.live.statuses.size).toBe(0);
  }
});

test("a restart of the Core takes away the trees and results of the one before", async () => {
  expect(robot.boot.tree).toBeDefined();
  hearMission(1n, { state: MissionState.RUNNING, libraryId: 1, revision: 1, cause: MissionCause.RESTART }, 8);
  expect(robot.boot.tree).toBeUndefined();
  expect(shown()).not.toContain("mission tree");
});

test("each tree is drawn apart, so one that cannot be drawn does not hide the next", async () => {
  const drawn = [robot.boot.treeId];
  hearMission(1n, { state: MissionState.RUNNING, libraryId: 2, cause: MissionCause.COMMAND });
  drawn.push(robot.boot.treeId);
  hearMission(2n, { state: MissionState.FAILED, libraryId: 2, cause: MissionCause.FALLBACK });
  drawn.push(robot.boot.treeId);
  hearMission(1n, { state: MissionState.RUNNING, libraryId: 2, cause: MissionCause.COMMAND }, 8);
  drawn.push(robot.boot.treeId);
  expect(new Set(drawn).size).toBe(4);
});

test("a tree that cannot be read holds up no value", async () => {
  hearSummary({ libraryId: 2 });
  answers["execution/state"] = reply(GetMissionStateReplySchema, { summary: summaryOf({ libraryId: 2 }) });
  answers["tree/get"] = noAnswer;
  answers["blackboard/read"] = valueOf(7, 3);
  await robot.look();
  expect(shown()).toContain("example.level 3.0");
  expect(shown()).toContain("Not all of what is below is up to date");
  expect(shown()).not.toContain("mission tree");
});

test("a fault that is heard is listed, and one that is missed is counted", () => {
  hearFault("too deep");
  hearSummary({ faultCount: 1 });
  expect(shown()).toContain("node 3: too deep");
  expect(shown()).not.toContain("not listed");
  hearSummary({ faultCount: 3 });
  expect(shown()).toContain("Faults since the Core started: 3");
  expect(shown()).toContain("2 not listed");
});

test("a silent robot is asked nothing, says so, and its values grow old", async () => {
  vi.advanceTimersByTime(4000);
  await robot.look();
  expect(timesAsked("blackboard/read")).toBe(1);
  expect(headline(robot)).toContain("not heard since");
  expect(shown()).toContain("patrol running, when last heard");
  expect(shown()).toContain("Not heard since");
  expect(shown()).toContain("example.level 2.0 4.2 s");
  hearSummary();
  expect(shown()).not.toContain("Not heard since");
});

test("after a restart of the Core everything is asked again, and the restart shows", async () => {
  hearFault("before the restart");
  answers["blackboard/read"] = valueOf(8, 5);
  answers["execution/state"] = reply(GetMissionStateReplySchema, {
    summary: summaryOf({ boot: 8 }),
    restartNote: "patrol goes on",
  });
  hearSummary({ boot: 8 });
  await robot.look();
  expect(timesAsked("catalog/keys")).toBe(2);
  expect(shown()).toContain("The Core restarted at");
  expect(shown()).toContain("patrol goes on");
  expect(shown()).toContain("example.level 5.0");
  expect(shown()).not.toContain("before the restart");
});

test("a read that fails shows, and is tried again", async () => {
  answers["blackboard/read"] = noAnswer;
  await robot.look();
  expect(shown()).toContain("Not all of what is below is up to date: the robot does not answer");
  answers["blackboard/read"] = valueOf(7, 3);
  await robot.look();
  expect(shown()).toContain("example.level 3.0");
  expect(shown()).not.toContain("not up to date");
});

test("a stop without an answer is not confirmed, and is sent again under the same request ID", async () => {
  answers["execution/stop"] = noAnswer;
  const stopped = robot.stop();
  await vi.advanceTimersByTimeAsync(500);
  expect(shown()).toContain("The stop is not confirmed yet");
  answers["execution/stop"] = reply(StopMissionReplySchema, {});
  await vi.advanceTimersByTimeAsync(200);
  await stopped;
  expect(shown()).toContain("Stop confirmed at");
  expect(stopIds().length).toBeGreaterThan(2);
  expect(new Set(stopIds()).size).toBe(1);
});

test("once a summary shows that nothing flies, the stop is confirmed and not sent again", async () => {
  answers["execution/stop"] = noAnswer;
  void robot.stop();
  await vi.advanceTimersByTimeAsync(500);
  hearSummary({ state: MissionState.FAILED, fallbackActive: true });
  expect(shown()).toContain("not confirmed");
  hearSummary({ state: MissionState.STOPPED });
  expect(shown()).toContain("Stop confirmed at");
  await vi.advanceTimersByTimeAsync(300);
  const sent = timesAsked("execution/stop");
  await vi.advanceTimersByTimeAsync(5000);
  expect(timesAsked("execution/stop")).toBe(sent);
});

test("a stop that nobody confirms ends, and says that the robot may still be moving", async () => {
  answers["execution/stop"] = noAnswer;
  const stopped = robot.stop();
  await vi.advanceTimersByTimeAsync(31_000);
  await stopped;
  expect(shown()).toContain("the robot does not answer. The robot may still be moving");
});

test.each([
  ["a refusal", () => new Response("not this one", { status: 400 }), "not this one"],
  ["an error of the Core", reply(StopMissionReplySchema, { header: { code: 10, message: "a bug" } }), "a bug"],
  ["a reply that is cut short", () => new Response(new Uint8Array([10, 50, 1])), "the reply cannot be read"],
])("after %s a stop says why and is sent again", async (_, answer, why) => {
  answers["execution/stop"] = answer;
  void robot.stop();
  await vi.advanceTimersByTimeAsync(500);
  expect(shown()).toContain(why);
  expect(stopIds().length).toBeGreaterThan(1);
});

test("a stop that is not confirmed shows in the list of robots too", () => {
  answers["execution/stop"] = noAnswer;
  void robot.stop();
  expect(headline(robot)).toBe("stop not confirmed, patrol running");
});

test("a late reply to a confirmed stop does not confirm the next one", async () => {
  let answerFirst = (_: Response) => {};
  answers["execution/stop"] = () => new Promise((answer) => (answerFirst = answer));
  void robot.stop();
  await vi.advanceTimersByTimeAsync(100);
  hearSummary({ state: MissionState.STOPPED });
  hearSummary({ libraryId: 2 });
  answers["execution/stop"] = noAnswer;
  void robot.stop();
  answerFirst(reply(StopMissionReplySchema, {})());
  await vi.advanceTimersByTimeAsync(1000);
  expect(shown()).toContain("not confirmed yet");
});

test("a state that this page does not know shows, and does not confirm a stop", () => {
  answers["execution/stop"] = noAnswer;
  void robot.stop();
  hearSummary({ state: 9 as MissionState });
  expect(shown()).toContain("patrol is in state 9");
  expect(shown()).toContain("not confirmed yet");
});

test("faults heard before the first summary of a restarted Core are listed", () => {
  hearFault("interrupted", 8);
  hearSummary({ boot: 8, faultCount: 1 });
  expect(shown()).toContain("interrupted");
  expect(shown()).toContain("The Core restarted at");
  expect(shown()).not.toContain("not listed");
});

test("values from another boot are not shown under the keys of this one", async () => {
  answers["blackboard/read"] = valueOf(8, 5);
  await robot.look();
  expect(shown()).toContain("example.level 2.0");
});

test("a clock that is set back does not make a silent robot look live", () => {
  vi.setSystemTime(Date.now() - 600_000);
  vi.advanceTimersByTime(4000);
  expect(robot.silent).toBe(true);
});

test("no more than two reads are open at once, whatever the number of robots", async () => {
  let open = 0;
  let most = 0;
  answers["catalog/identity"] = async () => {
    most = Math.max(most, ++open);
    await new Promise((resume) => setTimeout(resume, 1000));
    --open;
    return noAnswer();
  };
  const robots = [1, 2, 3, 4].map((id) => new Robot(`robot-${id}`, () => {}));
  for (const one of robots) {
    one.hear({ summary: create(SummarySchema, { boot: 7 }) });
    void one.look();
  }
  await vi.advanceTimersByTimeAsync(5000);
  expect(most).toBe(2);
});

test("a confirmed stop is not sent again beside the next one", async () => {
  const answerLate = () => new Promise<Response>((answer) => setTimeout(() => answer(noAnswer()), 2000));
  answers["execution/stop"] = answerLate;
  void robot.stop();
  hearSummary({ state: MissionState.STOPPED });
  hearSummary();
  void robot.stop();
  await vi.advanceTimersByTimeAsync(29_500);
  const [first, ...later] = stopIds();
  expect(later).not.toContain(first);
  expect(new Set(later).size).toBe(1);
  expect(shown()).toContain("not confirmed yet");
});

test("a stop of a robot on which nothing flies is confirmed too, until something flies", async () => {
  hearSummary({ state: MissionState.IDLE });
  answers["execution/stop"] = reply(StopMissionReplySchema, {});
  await robot.stop();
  expect(shown()).toContain("Stop confirmed at");
  hearSummary();
  expect(shown()).not.toContain("Stop confirmed at");
});

test("a robot that was never heard can be stopped, and says that it was not heard", async () => {
  robot = new Robot("some-id", () => {});
  vi.advanceTimersByTime(4000);
  expect(headline(robot)).toBe("not heard since this page was opened");
  answers["execution/stop"] = reply(StopMissionReplySchema, {});
  await robot.stop();
  expect(shown()).toContain("Stop confirmed at");
});

test("an age of minutes and hours is written in them", () => {
  vi.advanceTimersByTime(61_000);
  expect(shown()).toContain("example.level 2.0 1 min");
  vi.advanceTimersByTime(7_200_000);
  expect(shown()).toContain("example.level 2.0 2 h 1 min");
});

test("a value of a key that the robot never listed is left out", async () => {
  answers["blackboard/read"] = reply(ReadKeysReplySchema, { boot: 7, values: [{ key: "example.level" }, { key: "extra" }] });
  await robot.look();
  expect(shown()).toContain("example.level no value");
  expect(shown()).not.toContain("extra");
});

test("what cannot be drawn is replaced by a notice", () => {
  const boundary = new Drawn({ children: "the values" });
  expect(boundary.render()).toBe("the values");
  boundary.state = Drawn.getDerivedStateFromError(new Error("bad value"));
  expect(renderToStaticMarkup(boundary.render())).toContain("Stop still works");
});

test("a person takes control by name, and a refusal says why while the same one holds it", async () => {
  hearSummary({ holder: "lead" });
  answers["authority/control"] = reply(SetControlReplySchema, {
    header: { code: ResultCode.PERMISSION_DENIED, message: "lead holds it" },
  });
  await robot.takeControl("station-1");
  expect(shown()).toContain("Take control lead holds it");
  expect(me.name).toBe("");
  hearSummary();
  expect(shown()).not.toContain("lead holds it");
  answers["authority/control"] = reply(SetControlReplySchema, { holder: "station-1" });
  await robot.takeControl("station-1");
  hearSummary({ holder: "station-1" });
  expect(shown()).toContain("control is with station-1");
  await robot.giveUpControl();
  const asks = asked
    .filter(({ operation }) => operation === "authority/control")
    .map(({ body }) => fromBinary(SetControlRequestSchema, body));
  expect(asks.map(({ header, holder }) => [header?.principal, holder])).toEqual([
    ["station-1", "station-1"],
    ["station-1", "station-1"],
    ["station-1", ""],
  ]);
});

test("a mission is saved and started only on a robot that is heard, by who holds control", async () => {
  const enabled = () =>
    [...renderToStaticMarkup(<Panel robot={robot} connected />).matchAll(/<button([^>]*)>(Save|Start on auv1)</g)]
      .filter(([, attributes]) => !attributes!.includes("disabled"))
      .map(([, , words]) => words);
  answers["catalog/nodes"] = reply(ListNodesReplySchema, { nodes: [{ type: "Fly", kind: NodeKind.ACTION }] });
  answers["library/save"] = reply(SaveTreeReplySchema, { tree: { libraryId: 4, name: "mission" } });
  me.name = "station-1";
  await robot.build();
  hearSummary({ holder: "station-1" });
  expect(enabled()).toEqual([]);
  robot.builder.place({ type: "Fly" });
  expect(enabled()).toEqual(["Save"]);
  await robot.builder.save();
  expect(enabled()).toEqual(["Start on auv1"]);
  let answer = (_: Response) => {};
  answers["execution/stop"] = () => new Promise((resolve) => (answer = resolve));
  const stopping = robot.stop();
  expect(enabled()).toEqual([]);
  await robot.startBuilt();
  expect(asked.map(({ operation }) => operation)).not.toContain("execution/start");
  answer(reply(StopMissionReplySchema, {})());
  await stopping;
  expect(enabled()).toEqual(["Start on auv1"]);
  hearSummary({ holder: "lead" });
  expect(enabled()).toEqual([]);
  hearSummary({ holder: "station-1" });
  vi.advanceTimersByTime(4000);
  expect(enabled()).toEqual([]);
  hearSummary({ holder: "station-1", boot: 8 });
  expect(enabled()).toEqual(["Save"]);
});

test("with a robot that does not answer, two connections stay free for a stop", async () => {
  await robot.build();
  robot.builder.place({ type: "Fly" });
  asked = [];
  vi.stubGlobal("fetch", (url: string) => {
    asked.push({ operation: url.split("/v1/")[1]!, body: new Uint8Array() });
    return new Promise(() => {});
  });
  for (let press = 0; press < 5; press++) {
    void robot.takeControl("station-1");
    void robot.builder.save();
    void robot.look();
  }
  await vi.advanceTimersByTimeAsync(1000);
  expect(asked).toHaveLength(2);
  void robot.stop();
  await vi.advanceTimersByTimeAsync(0);
  expect(asked.at(-1)?.operation).toBe("execution/stop");
});

test("a second press of control does nothing while the first is on its way", async () => {
  answers["authority/control"] = reply(SetControlReplySchema, { holder: "station-1" });
  const first = robot.takeControl("station-1");
  await Promise.all([first, robot.takeControl("station-1")]);
  expect(asked.filter(({ operation }) => operation === "authority/control")).toHaveLength(1);
});

test("the builder takes the place of what is live, and Stop stays", async () => {
  answers["catalog/nodes"] = reply(ListNodesReplySchema, { nodes: [{ type: "Fly", kind: NodeKind.ACTION }] });
  await robot.build();
  expect(shown()).toContain("Stop auv1");
  expect(shown()).toContain("Drag the first node here");
  expect(shown()).not.toContain("The mission tree");
  robot.backToNow();
  expect(shown()).toContain("The mission tree");
});

test("an opened mission shows what is saved with it, its older revision, and a port that the newest does not have", async () => {
  const hash = new Uint8Array(32).fill(0xab);
  const older = { libraryId: 2, name: "patrol", hash, revision: 3 };
  answers["catalog/nodes"] = reply(ListNodesReplySchema, { nodes: [{ type: "Circle", kind: NodeKind.SUBTREE }] });
  answers["library/list"] = reply(ListSavedTreesReplySchema, {
    trees: [
      { libraryId: 5, name: "Circle", hash, revision: 1, newest: true, kind: TreeKind.SUBTREE },
      { libraryId: 4, name: "broken", revision: 1, newest: true },
      { ...older, newest: true },
      { ...older, hash: hash.with(0, 1), libraryId: 3 },
    ],
  });
  answers["library/get"] = reply(GetSavedTreeReplySchema, {
    file: `poseidon: 1\ntree: patrol\nrole: scout\nblackboard:\n  laps: int\nroot:\n  type: Circle@${"cd".repeat(32)}\n  id: 1\n  ports: {dwell: 5.0}\n`,
  });
  await robot.build();
  await robot.builder.browse();
  expect(shown()).toContain(
    "log say why patrol@ababab , edited since 1 older of patrol patrol@01abab , an older one, edited since Circle@ababab , a subtree",
  );
  expect(renderToStaticMarkup(<Panel robot={robot} connected />)).toContain(
    '<button disabled="">broken<small>, does not compile on this robot: `poseidon start broken`',
  );
  await robot.builder.open(robot.builder.library!.at(-1)!);
  expect(shown()).toContain("This is patrol@01abab, an older one, edited since. Save it to start it.");
  expect(shown()).toContain("The edits that the robot has of it are not in this draft");
  expect(shown()).toContain("Also in the file, and saved as it is role: scout $laps: int");
  expect(shown()).toContain("Circle@cdcdcd 1");
  expect(shown()).toContain("dwell not a port of the Circle that the robot has now");
});

test("the edit of a flying mission shows what runs, what would stop, and who may send it, and Stop stays", async () => {
  answers["catalog/nodes"] = reply(ListNodesReplySchema, { nodes: [{ type: "example.Fly", kind: NodeKind.ACTION }] });
  answers["library/list"] = reply(ListSavedTreesReplySchema, { trees: [{ libraryId: 1, name: "patrol" }] });
  answers["library/get"] = reply(GetSavedTreeReplySchema, {
    file: "poseidon: 1\ntree: patrol\nroot:\n  type: example.Fly\n  id: 1\n",
  });
  answers["library/check"] = reply(CheckTreeReplySchema, {});
  answers["execution/state"] = reply(GetMissionStateReplySchema, {
    summary: summaryOf({ latestSequence: 1n }),
    nodes: [{ node: "1", status: NodeStatus.RUNNING }],
  });
  const canSend = () => /<button class="send">/.test(renderToStaticMarkup(<Panel robot={robot} connected />));
  robot = new Robot("some-id", () => {});
  hearSummary({ latestSequence: 1n });
  await robot.look();
  expect(shown()).toContain("Edit the mission that flies");
  await robot.edit();
  expect(shown()).toContain("This is patrol as it flies now, revision 1.");
  robot.flightEdit.setPort(1, "speed", "2");
  await vi.advanceTimersByTimeAsync(400);
  expect(shown()).toContain("example.Fly 1: speed from left out to 2. It runs now. It is stopped and starts again with this.");
  expect(shown()).toContain("To send, take control first. The robot flies patrol at revision 1, without these changes");
  expect(shown()).toContain("Stop auv1");
  expect(canSend()).toBe(false);
  me.name = "station-1";
  hearSummary({ latestSequence: 1n, holder: "station-1" });
  expect(canSend()).toBe(true);
  hearMission(2n, { state: MissionState.RUNNING, libraryId: 1, revision: 2, cause: MissionCause.EDITED });
  answers["tree/get"] = treeOf("patrol", 1, 2);
  await robot.look();
  expect(shown()).toContain("The robot flies patrol at revision 2, without these changes");
  await vi.advanceTimersByTimeAsync(4000);
  expect(shown()).toContain("The robot flew patrol at revision 2 when it last answered, without these changes");
  hearSummary({ latestSequence: 2n, holder: "station-1" });
  robot.backToNow();
  expect(shown()).toContain("Go on with the edit that is not sent");
  await robot.edit();
  answers["tree/edit"] = reply(EditTreeReplySchema, { revision: 3, live: true });
  await vi.advanceTimersByTimeAsync(400);
  await robot.flightEdit.send();
  hearSummary({ state: MissionState.SUCCEEDED });
  expect(shown()).toMatch(/The robot took your edit at .* The mission has ended since, and the next start flies the edit/);
  robot.backToNow();
  expect(shown()).not.toMatch(/Edit the mission that flies|Go on with the edit/);
});

test("the builder asks again for what was lost, and for the nodes after a restart of the Core", async () => {
  answers["catalog/nodes"] = noAnswer;
  await robot.build();
  expect(shown()).toContain("Asking the robot for its nodes: the robot does not answer.");
  answers["catalog/nodes"] = reply(ListNodesReplySchema, { nodes: [{ type: "Fly", kind: NodeKind.ACTION }] });
  await robot.look();
  expect(shown()).toContain("Drag the first node here");
  expect([...robot.builder.manifests.keys()]).toEqual(["Fly"]);
  answers["catalog/nodes"] = reply(ListNodesReplySchema, { nodes: [{ type: "Dive", kind: NodeKind.ACTION }] });
  answers["blackboard/read"] = valueOf(8, 2);
  hearSummary({ boot: 8 });
  await robot.look();
  expect([...robot.builder.manifests.keys()]).toEqual(["Dive"]);
});

const place = (latitude: number, longitude: number) => ({
  kind: {
    case: "structValue" as const,
    value: { items: [latitude, longitude].map((value) => ({ kind: { case: "floatValue" as const, value } })) },
  },
});
const hearPlaces = async (values: Record<string, ReturnType<typeof place> | undefined>, boot = 7) => {
  answers["blackboard/read"] = reply(ReadKeysReplySchema, {
    boot,
    values: Object.entries(values).map(([key, value]) => ({ key, value, ageMs: 0n })),
  });
  hearSummary({ boot });
  await robot.look();
};
const giveItPlaces = () => {
  const type = { kind: TypeKind.STRUCT, name: "example.Place" };
  const fields = [{ name: "latitude" }, { name: "longitude" }];
  answers["catalog/types"] = reply(ListTypesReplySchema, { types: [{ name: "example.Place", fields }] });
  answers["catalog/keys"] = reply(ListKeysReplySchema, {
    keys: [
      { name: "example.goal", type, role: KeyRole.COMMAND },
      { name: "example.level", role: KeyRole.TELEMETRY },
      { name: "example.here", type, role: KeyRole.TELEMETRY },
      { name: "example.home", type, role: KeyRole.TELEMETRY },
    ],
  });
  robot = new Robot("some-id", () => {});
};

test("a robot is where its first telemetry with a latitude and a longitude says, and never at another key's", async () => {
  giveItPlaces();
  await hearPlaces({ "example.goal": place(1, 2), "example.home": place(3, 4) });
  expect(robot.track.place).toBeUndefined();
  await hearPlaces({ "example.goal": place(1, 2), "example.here": place(50, -70), "example.home": place(3, 4) });
  expect(robot.track.place).toEqual([-70, 50]);
});

test("a robot that loses its position, goes silent, restarts or does not answer begins a new line, from where it is found", async () => {
  giveItPlaces();
  const legs = () => robot.track.history(Infinity).map((leg) => leg.map(([longitude]) => longitude));
  await hearPlaces({ "example.here": place(50, 1) });
  await hearPlaces({ "example.here": undefined });
  expect(robot.track.place).toEqual([1, 50]);
  await hearPlaces({ "example.here": place(50, 2) });
  vi.advanceTimersByTime(4000);
  await hearPlaces({ "example.here": place(50, 3) });
  await hearPlaces({ "example.here": place(50, 4) });
  await hearPlaces({ "example.here": place(50, 5) }, 8);
  answers["blackboard/read"] = noAnswer;
  await robot.look();
  await hearPlaces({ "example.here": place(50, 6) }, 8);
  expect(legs()).toEqual([[1], [2], [3, 4], [5], [6]]);
});

test("a tree that cannot be read breaks no track", async () => {
  giveItPlaces();
  answers["tree/get"] = noAnswer;
  await hearPlaces({ "example.here": place(50, 1) });
  await hearPlaces({ "example.here": place(50, 2) });
  expect(robot.trouble).not.toBe("");
  expect(robot.track.legs.length).toBe(1);
});

test("a place is as old as its value, and may lie far east", async () => {
  giveItPlaces();
  await hearPlaces({ "example.here": place(50, 170) });
  expect(robot.track.place).toEqual([170, 50]);
  expect(robot.track.placedAt).toBe(performance.now());
  answers["blackboard/read"] = reply(ReadKeysReplySchema, {
    boot: 7,
    values: [{ key: "example.here", value: place(50, 170), ageMs: 7000n }],
  });
  await robot.look();
  expect(robot.track.placedAt).toBe(performance.now() - 7000);
});

test("a type with a longitude alone is no place", async () => {
  giveItPlaces();
  answers["catalog/types"] = reply(ListTypesReplySchema, {
    types: [{ name: "example.Place", fields: [{ name: "height" }, { name: "longitude" }] }],
  });
  await hearPlaces({ "example.here": place(50, 1) });
  expect(robot.track.place).toBeUndefined();
});

test.each([
  [Number.NaN, 0],
  [91, 0],
  [0, 181],
])("a latitude of %d with a longitude of %d is no position", async (latitude, longitude) => {
  giveItPlaces();
  await hearPlaces({ "example.here": place(latitude, longitude) });
  expect(robot.track.place).toBeUndefined();
});

test("many keys of one large type are met before a test runs out of time", async () => {
  giveItPlaces();
  const many = 20_000;
  const type = { kind: TypeKind.STRUCT, name: "example.Large" };
  const fields = Array.from({ length: many }, (_, i) => ({ name: `field_${i}` }));
  const keys = Array.from({ length: many }, (_, i) => ({ name: `example.key_${i}`, type, role: KeyRole.TELEMETRY }));
  answers["catalog/types"] = reply(ListTypesReplySchema, { types: [{ name: "example.Large", fields }] });
  answers["catalog/keys"] = reply(ListKeysReplySchema, { keys });
  await hearPlaces({ "example.key_1": place(1, 2) });
  expect(robot.readings.length).toBe(many);
  expect(robot.track.place).toBeUndefined();
});

test("a robot points where its yaw says, until that is over 3 s old", async () => {
  const float = { kind: TypeKind.FLOAT };
  const yaw = { kind: { case: "floatValue" as const, value: 1.5 } };
  answers["catalog/keys"] = reply(ListKeysReplySchema, { keys: [{ name: "nav.yaw", type: float, role: KeyRole.TELEMETRY }] });
  answers["blackboard/read"] = reply(ReadKeysReplySchema, { boot: 7, values: [{ key: "nav.yaw", value: yaw, ageMs: 1000n }] });
  robot = new Robot("some-id", () => {});
  expect(robot.heading).toBeUndefined();
  hearSummary();
  await robot.look();
  expect(robot.heading).toBe(1.5);
  vi.advanceTimersByTime(2001);
  expect(robot.heading).toBeUndefined();
});
