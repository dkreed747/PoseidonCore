import { create, type DescMessage, fromBinary, type MessageInitShape, toBinary } from "@bufbuild/protobuf";
import { afterEach, beforeEach, expect, test, vi } from "vitest";
import { Builder } from "./builder";
import type { Around } from "./editor";
import {
  CheckTreeReplySchema,
  CheckTreeRequestSchema,
  GetSavedTreeReplySchema,
  GetSavedTreeRequestSchema,
  GetTreeReplySchema,
  ListSavedTreesReplySchema,
  NodeKind,
  NodeManifestSchema,
  ResultCode,
  SavedTreeSchema,
  SaveTreeReplySchema,
  SaveTreeRequestSchema,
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

const savedTree = (name: string, digit: number, fields: MessageInitShape<typeof SavedTreeSchema> = {}) =>
  create(SavedTreeSchema, {
    libraryId: digit,
    name,
    hash: new Uint8Array(32).fill(digit),
    revision: 1,
    newest: true,
    ...fields,
  });
const fileOf = (name: string) =>
  `poseidon: 1\ntree: ${name}\nfallback: none\nroot:\n  type: Fly\n  id: 6\n  ports: {to: {x: 5.0}}\n`;

let library: ReturnType<typeof savedTree>[];
let answers: Record<string, () => Response | Promise<Response>>;
let asked: { operation: string; body: Uint8Array }[];
let builder: Builder;
let around: Around;
const of = (operation: string) => asked.filter((one) => one.operation === operation).map(({ body }) => body);
const settle = () => vi.advanceTimersByTimeAsync(400);

beforeEach(() => {
  vi.useFakeTimers();
  asked = [];
  library = [];
  answers = {
    "library/list": () => reply(ListSavedTreesReplySchema, { trees: library })(),
    "library/get": reply(GetSavedTreeReplySchema, { file: fileOf("patrol") }),
    "library/check": reply(CheckTreeReplySchema, {}),
    "library/save": () => {
      library = [savedTree("mission", 4, { revision: 0 })];
      return reply(SaveTreeReplySchema, { tree: library[0] })();
    },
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
  await vi.advanceTimersByTimeAsync(0);
  builder.rename("patrol");
  answer(reply(SaveTreeReplySchema, { tree: { libraryId: 4, name: "mission" } })());
  expect(await saving).toBe(true);
  expect(of("library/save")).toHaveLength(1);
  expect(builder.base?.draft).toBe(draft);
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

const openPatrol = async (tree = savedTree("patrol", 7)) => {
  library = [tree];
  await builder.browse();
  expect(await builder.open(tree)).toBe(true);
};
const savedFiles = () => of("library/save").map((body) => fromBinary(SaveTreeRequestSchema, body).file);

test("a saved mission opens by its hash, can start as it is, and is saved again with a change", async () => {
  await openPatrol();
  expect(of("library/get").map((body) => fromBinary(GetSavedTreeRequestSchema, body).hash)).toEqual([library[0]!.hash]);
  expect(builder.library).toBeUndefined();
  expect(builder.isSaved).toBe(true);
  builder.setPort(6, "to", "{ x: 6 }");
  expect(builder.isSaved).toBe(false);
  expect(await builder.save()).toBe(true);
  expect(savedFiles()).toEqual([expect.stringMatching(/^poseidon: 1\ntree: "patrol"\nfallback: none\nroot:[^]*to: { x: 6 }/)]);
});

test("the draft that an opened mission replaces is one undo away, with what it was saved as", async () => {
  await builder.save();
  const { draft } = builder;
  await openPatrol();
  expect(builder.hasReplaced).toBe(true);
  expect(builder.comesFrom?.name).toBe("patrol");
  builder.setPort(6, "to", "5");
  expect(builder.hasReplaced).toBe(false);
  builder.undo();
  builder.undo();
  expect(builder.draft).toBe(draft);
  expect(builder.comesFrom).toBeUndefined();
  expect(builder.isSaved).toBe(false);
});

test("a file with what the page does not know is not opened, and the draft stays", async () => {
  const { draft } = builder;
  answers["library/get"] = reply(GetSavedTreeReplySchema, { file: `${fileOf("patrol")}  retries: 3\n` });
  library = [savedTree("patrol", 7)];
  expect(await builder.open(library[0]!)).toBe(false);
  expect(builder.trouble).toBe(
    "patrol cannot be shown here, and stays as it is: a node of the file has 'retries', which this page does not know",
  );
  expect(builder.draft).toBe(draft);
});

test.each([
  ["saved by somebody else", () => [savedTree("patrol", 8), savedTree("patrol", 7, { newest: false })], "The robot has another patrol@080808"],
  ["edited", () => [savedTree("patrol", 7, { revision: 2 })], "The robot has edits of patrol that are not in this draft"],
  ["deleted", () => [], "patrol was deleted on the robot"],
])("a mission that was %s since it was opened is saved over only when asked twice", async (_, now, words) => {
  await openPatrol();
  builder.setPort(6, "to", "5");
  library = now();
  expect(await builder.save()).toBe(false);
  expect(savedFiles()).toEqual([]);
  expect(builder.trouble).toContain(`Not saved yet. ${words}`);
  expect(builder.canSaveAllTheSame).toBe(true);
  expect(await builder.saveAllTheSame()).toBe(true);
  expect(savedFiles()).toHaveLength(1);
  expect(builder.canSaveAllTheSame).toBe(false);
});

test("what comes between the two presses is asked about too", async () => {
  await openPatrol();
  builder.setPort(6, "to", "5");
  library = [savedTree("patrol", 8)];
  await builder.save();
  library = [savedTree("patrol", 9)];
  expect(await builder.saveAllTheSame()).toBe(false);
  expect(builder.trouble).toContain("another patrol@090909");
  expect(savedFiles()).toEqual([]);
});

test("a new mission, or a renamed one, is not saved over one of that name without a word", async () => {
  library = [savedTree("mission", 3)];
  expect(await builder.save()).toBe(false);
  expect(builder.trouble).toContain("another mission@030303");
  await openPatrol();
  library.push(savedTree("mission", 3));
  builder.rename("mission");
  expect(builder.canSaveAllTheSame).toBe(false);
  expect(await builder.save()).toBe(false);
  expect(builder.trouble).toContain("another mission@030303");
});

test("an undo past an opened mission does not hide what others saved before it", async () => {
  await openPatrol();
  builder.setPort(6, "to", "5");
  await openPatrol(savedTree("patrol", 8));
  builder.undo();
  expect(await builder.save()).toBe(false);
  expect(builder.trouble).toContain("another patrol@080808");
});

test("a look at what was saved here does not make it another's", async () => {
  await builder.save();
  builder.setPort(1, "to", "5");
  answers["library/get"] = reply(GetSavedTreeReplySchema, { file: fileOf("mission") });
  await builder.open(library[0]!);
  builder.undo();
  expect(await builder.save()).toBe(true);
});

test("a save that was not confirmed may be the one that the robot has", async () => {
  answers["library/save"] = noAnswer;
  await builder.save();
  library = [savedTree("mission", 5)];
  await builder.save();
  expect(builder.trouble).toContain("It may be your last save, which the robot did not confirm.");
});

test.each([
  ["an older one", { newest: false }],
  ["one with edits", { revision: 3 }],
])("%s opens as a draft to save, as its number would start something else", async (_, fields) => {
  await openPatrol(savedTree("patrol", 7, fields));
  expect(builder.isSaved).toBe(false);
  expect(await builder.save()).toBe(true);
});

test("a name typed while a save is under way changes nothing about what is saved", async () => {
  await openPatrol();
  builder.setPort(6, "to", "5");
  const saving = builder.save();
  builder.rename("loiter");
  expect(await saving).toBe(true);
  expect(savedFiles()).toEqual([expect.stringContaining('tree: "patrol"')]);
});

test("a mission that flies with edits is saved, and does not start until they are gone", async () => {
  await openPatrol(savedTree("patrol", 7, { revision: 2 }));
  answers["library/save"] = reply(SaveTreeReplySchema, { tree: savedTree("patrol", 7, { revision: 2 }) });
  expect(await builder.save()).toBe(false);
  expect(builder.trouble).toContain("patrol is saved, but the robot keeps the edits of it that fly now");
  expect(builder.isSaved).toBe(false);
  expect(builder.canSaveAllTheSame).toBe(false);
  expect(await builder.start()).toBe(false);
  answers["library/save"] = reply(SaveTreeReplySchema, { tree: savedTree("patrol", 7) });
  expect(await builder.save()).toBe(true);
  expect(builder.isSaved).toBe(true);
});

test("what another client saved while the list was open is asked about", async () => {
  const seen = savedTree("patrol", 7);
  library = [seen];
  await builder.browse();
  library = [savedTree("patrol", 8), savedTree("patrol", 7, { newest: false })];
  await builder.open(seen);
  expect(builder.isSaved).toBe(false);
  expect(await builder.save()).toBe(false);
  expect(builder.trouble).toContain("another patrol@080808");
});

test("edits that are gone since are nothing to ask about", async () => {
  await openPatrol(savedTree("patrol", 7, { revision: 3 }));
  library = [savedTree("patrol", 7)];
  expect(await builder.save()).toBe(true);
});

test("a new mission has nothing of the one before, which is one undo away", async () => {
  await openPatrol();
  const { draft } = builder;
  builder.startOver();
  expect(builder.hasReplaced).toBe(true);
  builder.place({ type: "Fly" });
  await builder.save();
  expect(savedFiles()[0]).not.toContain("fallback");
  builder.undo();
  builder.undo();
  expect(builder.draft).toBe(draft);
});

test("what another client saved is not asked about once it was opened, also after a save from here", async () => {
  await builder.save();
  library = [savedTree("mission", 8)];
  answers["library/get"] = reply(GetSavedTreeReplySchema, { file: fileOf("mission") });
  await builder.open(library[0]!);
  builder.setPort(6, "to", "5");
  expect(await builder.save()).toBe(true);
});

test("a mission that was deleted while the list was open is not opened", async () => {
  const { draft } = builder;
  expect(await builder.open(savedTree("patrol", 7))).toBe(false);
  expect(builder.trouble).toBe("patrol was deleted on the robot");
  expect(builder.draft).toBe(draft);
});

test("a save that a slow disk may still finish counts as one that was not confirmed", async () => {
  answers["library/save"] = reply(SaveTreeReplySchema, { header: { code: ResultCode.NOT_WRITABLE, message: "slow" } });
  await builder.save();
  library = [savedTree("mission", 5)];
  await builder.save();
  expect(builder.trouble).toContain("It may be your last save");
});

test("a draft comes from what it was last saved as, also under another name", async () => {
  await openPatrol(savedTree("patrol", 7, { newest: false }));
  expect(builder.isChanged).toBe(false);
  await builder.save();
  expect(builder.comesFrom?.hash[0]).toBe(4);
  builder.rename("loiter");
  expect(builder.isChanged).toBe(true);
  expect(builder.comesFrom?.hash[0]).toBe(4);
});

test("a new mission is not saved over the one before it without a word, and that one still is after an undo", async () => {
  await builder.save();
  builder.setPort(1, "to", "5");
  builder.startOver();
  builder.place({ type: "Fly" });
  expect(builder.comesFrom).toBeUndefined();
  expect(await builder.save()).toBe(false);
  expect(builder.trouble).toContain("another mission@040404");
  builder.undo();
  builder.undo();
  expect(await builder.save()).toBe(true);
});

test("a list that is closed while a mission opens still counts as what was seen", async () => {
  const seen = savedTree("patrol", 7);
  library = [seen];
  await builder.browse();
  library = [savedTree("patrol", 8), savedTree("patrol", 7, { newest: false })];
  const opening = builder.open(seen);
  builder.closeLibrary();
  await opening;
  expect(await builder.save()).toBe(false);
  expect(builder.trouble).toContain("another patrol@080808");
});

test("a save that keeps the edits of what flies was confirmed", async () => {
  answers["library/save"] = reply(SaveTreeReplySchema, { tree: savedTree("mission", 4, { revision: 2 }) });
  await builder.save();
  library = [savedTree("mission", 5)];
  await builder.save();
  expect(builder.trouble).toContain("another mission@050505");
  expect(builder.trouble).not.toContain("last save");
});
