import { create, type DescMessage, fromBinary, type MessageInitShape, toBinary } from "@bufbuild/protobuf";
import { afterEach, beforeEach, expect, test, vi } from "vitest";
import { type Around, Builder } from "./builder";
import {
  CheckTreeReplySchema,
  CheckTreeRequestSchema,
  GetTreeReplySchema,
  NodeKind,
  NodeManifestSchema,
  ResultCode,
  SaveTreeReplySchema,
  StartMissionReplySchema,
  StartMissionRequestSchema,
} from "./generated/poseidon/triton/v1/triton_pb";
import { me } from "./triton";

const reply =
  <Desc extends DescMessage>(schema: Desc, fields: MessageInitShape<Desc>) =>
  () =>
    new Response(toBinary(schema, create(schema, fields)) as Uint8Array<ArrayBuffer>);
const noAnswer = () => new Response("", { status: 504 });
const refused = (schema: typeof CheckTreeReplySchema | typeof SaveTreeReplySchema, message: string) =>
  reply(schema, { header: { code: ResultCode.VALIDATION_FAILED, message } });

let answers: Record<string, () => Response | Promise<Response>>;
let asked: { operation: string; body: Uint8Array }[];
let builder: Builder;
let around: Around;
const of = (operation: string) => asked.filter((one) => one.operation === operation).map(({ body }) => body);
const settle = () => vi.advanceTimersByTimeAsync(400);

beforeEach(() => {
  vi.useFakeTimers();
  asked = [];
  answers = {
    "library/check": reply(CheckTreeReplySchema, {}),
    "library/save": reply(SaveTreeReplySchema, { tree: { libraryId: 4, name: "mission" } }),
    "tree/get": reply(GetTreeReplySchema, { tree: { name: "mission" } }),
    "execution/start": reply(StartMissionReplySchema, {}),
  };
  vi.stubGlobal("fetch", async (url: string, { body }: { body: Uint8Array }) => {
    const operation = url.split("/v1/")[1]!;
    asked.push({ operation, body });
    return answers[operation]!();
  });
  vi.stubGlobal("navigator", { locks: { request: (_: string, work: () => unknown) => work() } });
  me.name = "station-1";
  around = { keys: new Set(), control: "station-1", mission: "running", stops: 0, isStopping: false };
  builder = new Builder("some-id", () => around, () => {});
  builder.learn(
    new Map([
      ["Sequence", create(NodeManifestSchema, { type: "Sequence", kind: NodeKind.COMPOSITE })],
      ["Fly", create(NodeManifestSchema, { type: "Fly", kind: NodeKind.ACTION })],
    ]),
  );
  builder.place({ type: "Fly" });
});
afterEach(() => {
  me.name = "";
  vi.useRealTimers();
});

test("the robot is asked once about changes that come together, and names the wrong nodes", async () => {
  answers["library/check"] = refused(CheckTreeReplySchema, "node 1 (Fly): port 'to' is required\nthe rest\n");
  builder.setPort(1, "to", "{");
  builder.setPort(1, "to", "{}");
  await settle();
  expect(of("library/check").map((body) => fromBinary(CheckTreeRequestSchema, body).file)).toEqual([
    expect.stringContaining("to: {}"),
  ]);
  expect(builder.refusals).toEqual(["node 1 (Fly): port 'to' is required", "the rest"]);
  expect([...builder.wrongNodes]).toEqual(["1"]);
});

test("an answer about an older draft is dropped, and only then the robot is asked again", async () => {
  let answer = (_: Response) => {};
  answers["library/check"] = () => new Promise((resolve) => (answer = resolve));
  await settle();
  builder.rename("patrol");
  await settle();
  expect(of("library/check")).toHaveLength(1);
  answer(refused(CheckTreeReplySchema, "node 1 (Fly): old")());
  await vi.advanceTimersByTimeAsync(0);
  expect(builder.refusals).toEqual([]);
  expect(builder.isChecked).toBe(false);
  answers["library/check"] = reply(CheckTreeReplySchema, {});
  await settle();
  expect(of("library/check")).toHaveLength(2);
  expect(builder.isChecked).toBe(true);
  expect(builder.refusals).toEqual([]);
});

test("a file that cannot be read is told by the node, not by a line that nobody sees", async () => {
  answers["library/check"] = refused(CheckTreeReplySchema, "yaml-cpp: error at line 7, column 13: illegal map value");
  builder.setPort(1, "to", "a: b");
  await settle();
  expect(builder.refusals).toEqual(["node 1: yaml-cpp: error at line 7, column 13: illegal map value"]);
});

test("a mistake that the Core names by its line marks the node of that line", async () => {
  builder.place({ type: "Fly" });
  builder.setPort(2, "to", "{ north: $nav.depth }");
  await settle();
  const { file } = fromBinary(CheckTreeRequestSchema, of("library/check").at(-1)!);
  const lineOf = (text: string) => file.split("\n").findIndex((line) => line.includes(text)) + 1;
  answers["library/check"] = refused(
    CheckTreeReplySchema,
    `line ${lineOf("$nav.depth")}: node (Fly): port 'to' has $nav.depth inside a list or a map\nline ${lineOf("id: 1")}: node (Fly): no`,
  );
  builder.setPort(2, "to", "{ north: $nav.depth, east: 0 }");
  await settle();
  expect([...builder.wrongNodes]).toEqual(["2", "1"]);
});

test("what was wrong stays marked until the robot has looked at the change", async () => {
  answers["library/check"] = refused(CheckTreeReplySchema, "node 1 (Fly): port 'to' is required");
  await settle();
  answers["library/check"] = reply(CheckTreeReplySchema, {});
  builder.setPort(1, "to", "5");
  expect(builder.isChecked).toBe(false);
  expect([...builder.wrongNodes]).toEqual(["1"]);
  await settle();
  expect(builder.isChecked).toBe(true);
  expect([...builder.wrongNodes]).toEqual([]);
});

test("the refusal of a node that is gone chooses nothing, and the next node leaves the tree whole", () => {
  builder.place({ type: "Fly" });
  builder.remove(2);
  builder.choose(2);
  expect(builder.chosen).toBe(0);
  builder.place({ type: "Fly" });
  expect(builder.draft.root?.children.map(({ id }) => id)).toEqual([1, 4]);
});

test("a port with an open bracket is named without asking the robot", async () => {
  builder.setPort(1, "to", "{ x: 5");
  await settle();
  expect([...builder.wrongNodes]).toEqual(["1"]);
  expect(of("library/check")).toHaveLength(0);
});

test("a robot that could not check says nothing about the mission", async () => {
  answers["library/check"] = reply(CheckTreeReplySchema, { header: { code: ResultCode.INTERNAL, message: "no" } });
  await settle();
  expect(builder.isChecked).toBe(false);
  expect(builder.checkTrouble).toBe("no");
});

test("why a start failed stays when the robot has checked the draft", async () => {
  await builder.save();
  answers["execution/start"] = reply(StartMissionReplySchema, { header: { code: ResultCode.BUSY, message: "busy" } });
  await builder.start();
  await settle();
  expect(builder.trouble).toBe("busy");
  expect(builder.isChecked).toBe(true);
});

test("a robot that does not answer has not said that it can fly the mission", async () => {
  answers["library/check"] = noAnswer;
  await settle();
  expect(builder.isChecked).toBe(false);
  expect(builder.checkTrouble).toBe("the robot does not answer");
  answers["library/check"] = reply(CheckTreeReplySchema, {});
  await builder.askAgain();
  expect(builder.isChecked).toBe(true);
  expect(builder.checkTrouble).toBe("");
});

test("a mission is saved only until it is changed, and is again after an undo", async () => {
  expect(await builder.save()).toBe(true);
  expect(builder.isSaved).toBe(true);
  builder.rename("patrol");
  expect(builder.isSaved).toBe(false);
  builder.undo();
  expect(builder.isSaved).toBe(true);
});

test("an undo takes back all that was typed in one field", () => {
  for (const text of ["5", "50"]) builder.setPort(1, "to", text);
  builder.rename("patrol");
  builder.undo();
  expect(builder.draft.root?.ports.to).toBe("50");
  builder.undo();
  expect(builder.draft.root?.ports.to).toBeUndefined();
});

test("a node taken away with what is below it comes back with an undo", () => {
  const { draft } = builder;
  builder.remove(1);
  expect(builder.draft.root).toBeUndefined();
  builder.undo();
  expect(builder.draft).toBe(draft);
  builder.undo();
  expect(builder.canUndo).toBe(false);
});

test("each field is a change of its own, and so is a return to one, and what is typed after an undo", () => {
  builder.place({ type: "Fly" });
  const steps = () => {
    let count = 0;
    for (; builder.canUndo; count++) builder.undo();
    return count;
  };
  const type = (id: number, port: string, text: string) => builder.setPort(id, port, text);
  type(1, "to", "5");
  type(2, "to", "6");
  type(2, "by", "7");
  builder.leaveField();
  type(2, "by", "");
  builder.undo();
  expect(builder.draft.root?.children[1]?.ports).toEqual({ to: "6", by: "7" });
  type(2, "by", "8");
  expect(steps()).toBe(6);
});

test("a save that is refused says why, and nothing can start", async () => {
  answers["library/save"] = refused(SaveTreeReplySchema, "node 1 (Fly): no\n");
  expect(await builder.save()).toBe(false);
  expect(builder.refusals).toEqual(["node 1 (Fly): no"]);
  await builder.start();
  expect(of("execution/start")).toEqual([]);
});

test("each press of start is a start of its own, in the person's name", async () => {
  await builder.save();
  answers["execution/start"] = noAnswer;
  expect(await builder.start()).toBe(false);
  expect(builder.trouble).toBe("the robot does not answer. The mission may still start. Stop takes that back");
  around.stops++;
  expect(builder.trouble).toBe("");
  answers["execution/start"] = reply(StartMissionReplySchema, {});
  expect(await builder.start()).toBe(true);
  const starts = of("execution/start").map((body) => fromBinary(StartMissionRequestSchema, body));
  expect(new Set(starts.map(({ header }) => header?.requestId.join())).size).toBe(2);
  expect(starts.map(({ libraryId, header }) => [libraryId, header?.principal])).toEqual(
    Array(2).fill([4, "station-1"]),
  );
});

test("a refusal goes away with the draft, the holder or the mission that it was about", async () => {
  answers["library/save"] = refused(SaveTreeReplySchema, "node 1 (Fly): no");
  await builder.save();
  expect(builder.trouble).toBe("The robot refuses to save it");
  builder.setPort(1, "to", "5");
  expect(builder.trouble).toBe("");
  answers["library/save"] = reply(SaveTreeReplySchema, { tree: { libraryId: 4, name: "mission" } });
  await builder.save();
  answers["execution/start"] = reply(StartMissionReplySchema, { header: { code: ResultCode.BUSY, message: "busy" } });
  await builder.start();
  expect(builder.trouble).toBe("busy");
  around.mission = "stopped";
  expect(builder.trouble).toBe("");
  await builder.start();
  around.control = "station-2";
  expect(builder.trouble).toBe("");
});

test("a save keeps the draft that was sent, and a second press waits for the first", async () => {
  let answer = (_: Response) => {};
  answers["library/save"] = () => new Promise((resolve) => (answer = resolve));
  const { draft } = builder;
  const saving = builder.save();
  expect(await builder.save()).toBe(false);
  builder.rename("patrol");
  answer(reply(SaveTreeReplySchema, { tree: { libraryId: 4, name: "mission" } })());
  expect(await saving).toBe(true);
  expect(of("library/save")).toHaveLength(1);
  expect(builder.saved?.draft).toBe(draft);
  expect(await builder.start()).toBe(false);
  expect(of("execution/start")).toEqual([]);
});

test("after a restart of the Core nothing starts by the number that the Core before it gave", async () => {
  await builder.save();
  builder.restarted();
  expect(builder.isSaved).toBe(false);
  await builder.start();
  expect(of("execution/start")).toEqual([]);
  expect(builder.draft.root?.type).toBe("Fly");
});

test.each([
  ["was edited", { tree: { name: "mission", revision: 2 } }],
  ["is another one, of a Core after a restart", { tree: { name: "loiter" } }],
  ["was deleted", { header: { code: ResultCode.NOT_FOUND, message: "no saved tree" } }],
])("a saved mission that %s does not start, and can be saved again", async (_, now) => {
  await builder.save();
  answers["tree/get"] = reply(GetTreeReplySchema, now);
  expect(await builder.start()).toBe(false);
  expect(of("execution/start")).toEqual([]);
  expect(builder.trouble).toBe("mission is not what was saved here any more. Save it again to start it");
  expect(builder.isSaved).toBe(false);
});

test("a start that has not left the page when Stop is pressed never leaves it", async () => {
  await builder.save();
  let answer = (_: Response) => {};
  answers["tree/get"] = () => new Promise((resolve) => (answer = resolve));
  const starting = builder.start();
  around.stops++;
  answer(reply(GetTreeReplySchema, { tree: { name: "mission" } })());
  expect(await starting).toBe(false);
  expect(of("execution/start")).toEqual([]);
});
