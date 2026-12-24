import { create, type DescMessage, fromBinary, type MessageInitShape, toBinary } from "@bufbuild/protobuf";
import { renderToStaticMarkup } from "react-dom/server";
import { afterEach, beforeEach, expect, test, vi } from "vitest";
import {
  ChangeEventBatchSchema,
  GetIdentityReplySchema,
  GetMissionStateReplySchema,
  GetTreeReplySchema,
  ListKeysReplySchema,
  ListTypesReplySchema,
  MissionState,
  ReadKeysReplySchema,
  StopMissionReplySchema,
  StopMissionRequestSchema,
  SummarySchema,
} from "./generated/poseidon/triton/v1/triton_pb";
import { headline, Panel } from "./panel";
import { Robot } from "./robot";

let answers: Record<string, () => Response>;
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
const hearFault = (description: string) =>
  robot.hear({
    events: create(ChangeEventBatchSchema, {
      boot: 7,
      events: [{ event: { case: "fault", value: { node: "3", description } } }],
    }),
  });
const timesAsked = (operation: string) => asked.filter((one) => one.operation === operation).length;
const shown = () =>
  renderToStaticMarkup(<Panel robot={robot} />)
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
  expect(shown()).not.toContain("not confirmed");
  const ids = asked
    .filter(({ operation }) => operation === "execution/stop")
    .map(({ body }) => fromBinary(StopMissionRequestSchema, body).header?.requestId.join());
  expect(ids.length).toBeGreaterThan(2);
  expect(new Set(ids).size).toBe(1);
});

test("once a summary shows that nothing flies, the stop is confirmed and not sent again", async () => {
  answers["execution/stop"] = noAnswer;
  void robot.stop();
  await vi.advanceTimersByTimeAsync(500);
  hearSummary({ state: MissionState.FAILED, fallbackActive: true });
  expect(shown()).toContain("not confirmed");
  hearSummary({ state: MissionState.STOPPED });
  expect(shown()).not.toContain("not confirmed");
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
  expect(shown()).toContain("The robot may still be moving");
});
