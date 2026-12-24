import { create, type DescMessage, fromBinary, type MessageInitShape, toBinary } from "@bufbuild/protobuf";
import { renderToStaticMarkup } from "react-dom/server";
import { afterEach, beforeEach, expect, test, vi } from "vitest";
import {
  ChangeEventBatchSchema,
  GetIdentityReplySchema,
  GetMissionStateReplySchema,
  GetTreeReplySchema,
  KeyRole,
  ListKeysReplySchema,
  ListTypesReplySchema,
  MissionState,
  ReadKeysReplySchema,
  StopMissionReplySchema,
  StopMissionRequestSchema,
  SummarySchema,
  TypeKind,
} from "./generated/poseidon/triton/v1/triton_pb";
import { Drawn, headline, Panel } from "./panel";
import { Robot } from "./robot";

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
const hearSummary = (fields: MessageInitShape<typeof SummarySchema> = {}) =>
  robot.hear({ summary: create(SummarySchema, { boot: 7, libraryId: 1, state: MissionState.RUNNING, ...fields }) });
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
    "execution/state": reply(GetMissionStateReplySchema, { role: "scout" }),
    "tree/get": reply(GetTreeReplySchema, { tree: { name: "patrol" } }),
    "blackboard/read": valueOf(7, 2),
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
afterEach(() => vi.useRealTimers());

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
  answers["tree/get"] = reply(GetTreeReplySchema, { tree: { name: "return" } });
  await robot.look();
  expect(headline(robot)).toBe("return running");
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
  answers["execution/state"] = reply(GetMissionStateReplySchema, { restartNote: "patrol goes on" });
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
  expect(shown()).toContain("The values are not up to date: the robot does not answer");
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
  const legs = () => robot.track.legs.map((leg) => leg.map(([longitude]) => longitude));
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
