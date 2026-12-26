import { create, type DescMessage, fromBinary, type MessageInitShape, toBinary } from "@bufbuild/protobuf";
import { afterEach, beforeEach, expect, test, vi } from "vitest";
import { type Flight, FlightEdit } from "./flight-edit";
import {
  CheckTreeReplySchema,
  CheckTreeRequestSchema,
  EditTreeReplySchema,
  EditTreeRequestSchema,
  GetSavedTreeReplySchema,
  ListSavedTreesReplySchema,
  NodeKind,
  NodeManifestSchema,
  ResultCode,
  TreeDefinitionSchema,
} from "./generated/poseidon/triton/v1/triton_pb";
import { me } from "./triton";

const reply =
  <Desc extends DescMessage>(schema: Desc, fields: MessageInitShape<Desc>) =>
  () =>
    new Response(toBinary(schema, create(schema, fields)) as Uint8Array<ArrayBuffer>);
const noAnswer = () => new Response("", { status: 504 });
const taken = (revision: number, live = true) => reply(EditTreeReplySchema, { revision, live });
const refused = (code: ResultCode, message = "") => reply(EditTreeReplySchema, { header: { code, message } });

const flies = (revision: number, speeds: [string, number][], name = "patrol", libraryId = 3) =>
  create(TreeDefinitionSchema, {
    name,
    libraryId,
    revision,
    root: {
      type: "Sequence",
      path: "1",
      children: speeds.map(([path, value]) => ({
        type: "Fly",
        path,
        ports: [{ port: "speed", to: { case: "literal" as const, value: { kind: { case: "floatValue" as const, value } } } }],
        children: [{ type: "Inside", path: `${path}/1` }],
      })),
    },
  });

let answers: Record<string, () => Response | Promise<Response>>;
let asked: { operation: string; body: Uint8Array }[];
let around: Flight;
let edit: FlightEdit;
const settle = (ms = 400) => vi.advanceTimersByTimeAsync(ms);
const sent = () =>
  asked.filter(({ operation }) => operation === "tree/edit").map(({ body }) => fromBinary(EditTreeRequestSchema, body));
const speeds = () => edit.draft.root!.children.map(({ id, ports }) => `${id}: ${ports.speed}`);
const nowFlies = (tree?: Flight["tree"]) => {
  around = { ...around, tree, isFlying: !!tree };
  edit.follow();
};

beforeEach(async () => {
  vi.useFakeTimers();
  asked = [];
  answers = {
    "library/list": reply(ListSavedTreesReplySchema, { trees: [{ libraryId: 3, name: "patrol", hash: new Uint8Array(32) }] }),
    "library/get": reply(GetSavedTreeReplySchema, {
      file: "poseidon: 1\ntree: patrol\nrole: scout\nblackboard:\n  laps: int\nroot:\n  type: Sequence\n  id: 1\n",
    }),
    "library/check": reply(CheckTreeReplySchema, {}),
    "tree/edit": taken(2),
  };
  vi.stubGlobal("fetch", async (url: string, { body }: { body: Uint8Array }) => {
    const operation = url.split("/v1/")[1]!;
    asked.push({ operation, body });
    return answers[operation]!();
  });
  vi.stubGlobal("navigator", { locks: { request: (_: string, work: () => unknown) => work() } });
  me.name = "station-1";
  around = {
    keys: new Set(),
    control: "station-1",
    mission: "running",
    stops: 0,
    isStopping: false,
    isFlying: true,
    tree: flies(1, [["2", 1.5], ["3", 1.5]]),
    types: new Map(),
    running: 2,
    boot: 7,
    heardAt: undefined,
  };
  edit = new FlightEdit("some-id", () => ({ ...around, heardAt: around.heardAt ?? new Date() }), () => {});
  edit.learn(
    new Map([
      ["Sequence", create(NodeManifestSchema, { type: "Sequence", kind: NodeKind.COMPOSITE })],
      ["Fly", create(NodeManifestSchema, { type: "Fly", kind: NodeKind.ACTION })],
    ]),
  );
  await edit.open();
  await settle();
});
afterEach(() => {
  me.name = "";
  vi.useRealTimers();
});

test("what opens is the tree that flies, at the node that runs, and it is checked with the rest of its file", async () => {
  expect(speeds()).toEqual(["2: 1.5", "3: 1.5"]);
  expect(edit.chosen).toBe(2);
  expect(edit.canSend).toBe(false);
  edit.setPort(2, "found", "$mine");
  await settle();
  const { file } = fromBinary(CheckTreeRequestSchema, asked.filter(({ operation }) => operation === "library/check").at(-1)!.body);
  expect(file).toContain('role: scout\nblackboard:\n  "laps": int\nroot:');
});

test("the changes go out as one edit of the revision that they were made to, and only when they are sent", async () => {
  edit.setPort(2, "speed", "2");
  edit.place({ type: "Fly" }, 3, "before");
  expect(edit.canSend).toBe(false);
  await settle();
  expect(sent()).toEqual([]);
  await edit.send();
  expect(sent()).toMatchObject([{ libraryId: 3, baseRevision: 1, header: { principal: "station-1" } }]);
  expect(sent()[0]!.ops.map(({ op }) => op.case)).toEqual(["set", "insert"]);
  expect(edit.standing).toBe("reading");
  expect(edit.canSend).toBe(false);
  nowFlies(flies(2, [["2", 2], ["7", 1], ["3", 1.5]]));
  expect(edit.standing).toBe("flies");
  expect(edit.changes).toEqual([]);
  expect(speeds()).toEqual(["2: 2.0", "7: 1.0", "3: 1.5"]);
  edit.undo();
  expect(edit.changes.map(({ what, node }) => `${what} ${node.id}`)).toEqual(["gone 7"]);
});

test("a moved node is a new one, and one that is dropped where it was is not", () => {
  edit.place({ id: 3 }, 2, "after");
  expect(edit.changes).toEqual([]);
  expect(edit.canUndo).toBe(false);
  edit.place({ id: 3 }, 2, "before");
  expect(speeds()).toEqual(["4: 1.5", "2: 1.5"]);
  expect(edit.chosen).toBe(4);
  edit.place({ id: 4 }, 2, "after");
  expect(speeds()).toEqual(["2: 1.5", "4: 1.5"]);
});

test("the first node stays, whatever is done to it", () => {
  edit.remove(1);
  expect(edit.draft.root?.id).toBe(1);
  expect(edit.trouble).toContain("keeps its first node");
});

test("an edit without an answer is sent again as the same one, and what is typed meanwhile stays a change", async () => {
  answers["tree/edit"] = noAnswer;
  edit.setPort(2, "speed", "2");
  await settle();
  const sending = edit.send();
  await settle(300);
  edit.setPort(2, "speed", "3");
  nowFlies(flies(2, [["2", 2], ["3", 1.5]]));
  expect(edit.standing).toBe("flies");
  answers["tree/edit"] = taken(2);
  await settle(1000);
  await sending;
  expect(new Set(sent().map(({ header }) => header!.requestId.join())).size).toBe(1);
  expect(sent().length).toBeGreaterThan(1);
  expect(edit.changes).toMatchObject([{ what: "set", ports: [{ was: "2.0", now: "3" }] }]);
});

test("an edit that is never confirmed says so, and the next press sends the same one", async () => {
  answers["tree/edit"] = noAnswer;
  edit.setPort(2, "speed", "2");
  await settle();
  const sending = edit.send();
  await settle(31_000);
  expect(await sending).toBe(false);
  expect(edit.isUnconfirmed).toBe(true);
  answers["tree/edit"] = refused(ResultCode.STALE_REVISION);
  await edit.send();
  expect(edit.isUnconfirmed).toBe(true);
  answers["tree/edit"] = taken(2);
  await edit.send();
  expect(edit.isUnconfirmed).toBe(false);
  expect(new Set(sent().map(({ header }) => header!.requestId.join())).size).toBe(1);
});

test("a refused edit says why, and keeps the changes", async () => {
  answers["tree/edit"] = refused(ResultCode.VALIDATION_FAILED, "node 2 (Fly): port 'speed' is over 1.6");
  edit.setPort(2, "speed", "2");
  await settle();
  await edit.send();
  expect(edit.trouble).toContain("is over 1.6");
  expect(edit.isUnconfirmed).toBe(false);
  expect(edit.changes).toHaveLength(1);
  edit.setPort(2, "speed", "1.6");
  expect(edit.trouble).toBe("");
});

test("somebody else's edit shows at once where nothing was changed, and else holds up the send", async () => {
  nowFlies(flies(2, [["2", 1.5], ["3", 0.5]]));
  await settle();
  expect(speeds()).toEqual(["2: 1.5", "3: 0.5"]);
  edit.setPort(2, "speed", "2");
  await settle();
  nowFlies(flies(3, [["2", 1.5], ["3", 0.7]]));
  expect(edit.standing).toBe("changed");
  expect(edit.canSend).toBe(false);
  expect(edit.changesOfOthers).toMatchObject([{ what: "set", node: { id: 3 }, ports: [{ was: "0.5", now: "0.7" }] }]);
  expect(speeds()).toEqual(["2: 2", "3: 0.5"]);
  edit.drop();
  await settle();
  expect(speeds()).toEqual(["2: 1.5", "3: 0.7"]);
  expect(edit.standing).toBe("flies");
});

test("the changes outlive a restart after which the same mission flies on, and are for no other", async () => {
  edit.setPort(2, "speed", "2");
  await settle();
  nowFlies(undefined);
  expect(edit.standing).toBe("ended");
  nowFlies(flies(2, [["2", 1.5], ["3", 1.5]], "patrol", 9));
  expect(edit.canSend).toBe(true);
  await edit.send();
  expect(sent()).toMatchObject([{ libraryId: 9, baseRevision: 2 }]);
  edit.setPort(2, "speed", "3");
  nowFlies(flies(1, [["2", 1.5], ["3", 1.5]], "home", 4));
  expect(edit.standing).toBe("other");
  expect(edit.canSend).toBe(false);
});

test("an edit that came after the end of the mission is not said to fly, and is known at the next start", async () => {
  answers["tree/edit"] = taken(2, false);
  edit.setPort(2, "speed", "2");
  await settle();
  await edit.send();
  expect(edit.sent).toMatchObject({ revision: 2, live: false });
  nowFlies(undefined);
  expect(edit.standing).toBe("ended");
  nowFlies(flies(2, [["2", 2], ["3", 1.5]]));
  expect(edit.standing).toBe("flies");
  expect(edit.changes).toEqual([]);
});

test("an edit that ends the mission is taken, and only what is typed after it is still a change", async () => {
  edit.remove(3);
  await settle();
  await edit.send();
  nowFlies(undefined);
  expect(edit.standing).toBe("ended");
  expect(edit.changes).toEqual([]);
  edit.setPort(2, "speed", "2");
  expect(edit.changes).toMatchObject([{ what: "set", node: { id: 2 } }]);
  nowFlies(flies(2, [["2", 1.5]]));
  expect(edit.changes).toMatchObject([{ what: "set", node: { id: 2 } }]);
});

test("an undo of where a new node went, after a send, is a change to be sent", async () => {
  edit.place({ type: "Fly" }, 3, "after");
  edit.place({ id: 4 }, 2, "before");
  await settle();
  await edit.send();
  nowFlies(flies(2, [["4", 1], ["2", 1.5], ["3", 1.5]]));
  edit.undo();
  expect(edit.changes.map(({ what, node }) => `${what} ${node.id}`)).toEqual(["gone 4", "new 4"]);
});

test("what is typed while the page opens the tree again is kept", async () => {
  const file = answers["library/get"]!;
  answers["library/get"] = () => new Promise((give) => setTimeout(() => give(file()), 1500));
  nowFlies(flies(2, [["2", 1.5], ["3", 0.5]]));
  await settle();
  edit.setPort(2, "speed", "2");
  await settle(2000);
  expect(speeds()).toEqual(["2: 2", "3: 1.5"]);
  expect(edit.standing).toBe("changed");
});

test("an edit whose answer was lost is asked for once the mission has moved on, and is not somebody else's", async () => {
  answers["tree/edit"] = noAnswer;
  edit.setPort(2, "speed", "2");
  await settle();
  const sending = edit.send();
  await settle(31_000);
  await sending;
  edit.setPort(3, "speed", "{ a");
  nowFlies(flies(2, [["2", 2], ["3", 1.5]]));
  expect(edit.changesOfOthers).toEqual([]);
  answers["tree/edit"] = taken(2);
  await edit.send();
  expect(new Set(sent().map(({ header }) => header!.requestId.join())).size).toBe(1);
  expect(sent().at(-1)!.ops).toHaveLength(1);
  expect(edit.standing).toBe("flies");
  expect(edit.changes).toMatchObject([{ what: "set", node: { id: 3 } }]);
});

test("an edit is sent again only once the robot is heard, and to no Core that started since", async () => {
  answers["tree/edit"] = noAnswer;
  edit.setPort(2, "speed", "2");
  await settle();
  around = { ...around, heardAt: new Date(1) };
  const sending = edit.send();
  await settle(5000);
  expect(sent()).toHaveLength(1);
  around = { ...around, heardAt: new Date(2) };
  await settle(1000);
  expect(sent()).toHaveLength(2);
  around = { ...around, boot: 8, heardAt: new Date(3) };
  await settle(5000);
  await sending;
  expect(sent()).toHaveLength(2);
  nowFlies(flies(2, [["2", 2], ["3", 1.5]]));
  expect(edit.isUnconfirmed).toBe(true);
  expect(edit.canSend).toBe(false);
});

test("a lost edit that the robot never took leaves the page with somebody else's", async () => {
  answers["tree/edit"] = noAnswer;
  edit.setPort(2, "speed", "2");
  await settle();
  const sending = edit.send();
  await settle(31_000);
  await sending;
  nowFlies(flies(2, [["2", 1.5], ["3", 0.5]]));
  answers["tree/edit"] = refused(ResultCode.STALE_REVISION);
  await edit.send();
  expect(edit.isUnconfirmed).toBe(false);
  expect(edit.canSend).toBe(false);
  expect(edit.changesOfOthers).toMatchObject([{ what: "set", node: { id: 3 } }]);
});

test("an edit that was taken is not said to be unsent when somebody else's follows it", async () => {
  edit.setPort(2, "speed", "2");
  await settle();
  await edit.send();
  nowFlies(flies(3, [["2", 2], ["3", 0.5]]));
  await settle();
  expect(edit.changes).toEqual([]);
  expect(edit.sent?.revision).toBe(2);
  expect(speeds()).toEqual(["2: 2.0", "3: 0.5"]);
});

test("nothing is sent after Stop was pressed, also not again", async () => {
  answers["tree/edit"] = noAnswer;
  edit.setPort(2, "speed", "2");
  await settle();
  const sending = edit.send();
  await settle(0);
  around = { ...around, stops: 1 };
  await settle(5000);
  await sending;
  expect(sent()).toHaveLength(1);
  expect(edit.isUnconfirmed).toBe(true);
  around = { ...around, isStopping: true };
  expect(edit.canSend).toBe(false);
});
