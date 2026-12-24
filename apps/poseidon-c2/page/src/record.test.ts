import { create, fromBinary, type MessageInitShape, toBinary } from "@bufbuild/protobuf";
import { afterEach, expect, test, vi } from "vitest";
import {
  GetFailureReplySchema,
  GetFailureRequestSchema,
  ListNodesReplySchema,
  NodeDefinitionSchema,
  NodeKind,
  NodeManifestSchema,
  NodeStatus,
  PortDirection,
  type RecordedChangeSchema,
  type RecordedTickSchema,
  ResultCode,
} from "./generated/poseidon/triton/v1/triton_pb";
import { LookBack, momentAt, nodeThatFailed, ticksWithAChange } from "./record";

type Definition = MessageInitShape<typeof NodeDefinitionSchema>;
type Change = MessageInitShape<typeof RecordedChangeSchema>;
type Tick = MessageInitShape<typeof RecordedTickSchema>;

const { RUNNING, SUCCESS, FAILURE } = NodeStatus;
const wrote = (key: string, value?: number, ageMs?: bigint): Change => ({
  change: {
    case: "value",
    value: { key, value: value === undefined ? undefined : { kind: { case: "floatValue", value } }, ageMs },
  },
});
const became = (node: string, status: NodeStatus): Change => ({
  change: { case: "node", value: { node, status } },
});
const binds = (port: string, value: string) => ({ port, to: { case: "key" as const, value } });
const isAbove: Definition = { type: "IsAbove", path: "2", ports: [binds("level", "example.level")] };
const tree = (...children: Definition[]): Definition => ({ type: "Sequence", path: "1", children });
const manifests = new Map(
  [
    { type: "Sequence", kind: NodeKind.COMPOSITE },
    { type: "IsAbove", kind: NodeKind.CONDITION, ports: [{ name: "level", direction: PortDirection.INPUT }] },
    {
      type: "Count",
      kind: NodeKind.ACTION,
      ports: [
        { name: "from", direction: PortDirection.INPUT },
        { name: "to", direction: PortDirection.OUTPUT },
      ],
    },
  ].map((fields) => [fields.type, create(NodeManifestSchema, fields)]),
);
const momentOf = (ticks: Tick[], index = ticks.length - 1) => {
  const keys = ["example.level", "example.count"].map((name) => ({ name }));
  return momentAt(create(GetFailureReplySchema, { keys, ticks }), index, manifests, new Map());
};

test("a node is shown with what it read, though the key was written again in the same tick", () => {
  const { happened, readings } = momentOf([
    {
      root: tree(isAbove),
      visited: new Uint8Array([0b11]),
      changes: [wrote("example.level", 3, 0n), became("2", FAILURE), wrote("example.level", 0, 0n), became("1", FAILURE)],
    },
  ]);
  expect(happened).toEqual([
    { path: "2", name: "IsAbove", what: "failure", ports: "level: 3.0 ($example.level)" },
    { path: "1", name: "Sequence", what: "failure", ports: "" },
  ]);
  expect(readings[0]!.value?.kind.value).toBe(0);
});

test("a key and a status hold until the next, and the key grows old", () => {
  const ticks: Tick[] = [
    {
      beforeFailureMs: 2000n,
      root: tree(isAbove),
      visited: new Uint8Array([0b11]),
      changes: [wrote("example.level", 3, 500n), became("1", RUNNING), became("2", SUCCESS)],
    },
    { beforeFailureMs: 1000n, visited: new Uint8Array([0b01]) },
    { visited: new Uint8Array([0b11]), changes: [became("2", FAILURE)] },
  ];
  const between = momentOf(ticks, 1);
  expect(between.readings).toMatchObject([{ ageMs: 1500 }]);
  expect(Object.fromEntries(between.statuses)).toEqual({ 1: RUNNING, 2: SUCCESS });
  expect([...between.reached]).toEqual(["1"]);
  expect(between.happened).toEqual([]);
  expect(momentOf(ticks).happened[0]!.ports).toBe("level: 3.0 ($example.level, 2.5 s old)");
});

test("a key that lost its value has none, and what a node writes too is not known", () => {
  const count: Definition = {
    type: "Count",
    path: "3",
    ports: [binds("from", "example.count"), binds("to", "example.count")],
  };
  const { happened } = momentOf([
    { root: tree(isAbove, count), visited: new Uint8Array([0b111]), changes: [wrote("example.level", 3), wrote("example.count", 1, 0n)] },
    { changes: [wrote("example.level"), became("2", FAILURE), became("3", FAILURE)] },
  ]);
  expect(happened.map(({ ports }) => ports)).toEqual([
    "level: no value ($example.level)",
    "from: not known, the node writes it too ($example.count)\nto: 1.0 ($example.count)",
  ]);
});

test("of the first tick only what it reached is told, past the eighth node too", () => {
  const leaves = Array.from({ length: 9 }, (_, i): Definition => ({ type: "IsAbove", path: `${i + 2}` }));
  const { happened, reached } = momentOf([
    {
      root: tree(...leaves),
      visited: new Uint8Array([0b1, 0b10]),
      changes: [became("2", SUCCESS), became("10", FAILURE)],
    },
  ]);
  expect([...reached]).toEqual(["1", "10"]);
  expect(happened.map(({ path }) => path)).toEqual(["10"]);
});

test("each tick has the tree that flew in it, and an edit and a fault are told", () => {
  const fault: Change = { change: { case: "fault", value: { node: "2", description: "too deep" } } };
  const ticks: Tick[] = [
    { root: tree(isAbove), visited: new Uint8Array([1]) },
    { root: tree(), visited: new Uint8Array([1]), changes: [fault] },
  ];
  expect(momentOf(ticks, 0).root.children).toHaveLength(1);
  expect(momentOf(ticks).root.children).toHaveLength(0);
  expect(momentOf(ticks)).toMatchObject({ wasEdited: true, happened: [{ what: "fault: too deep" }] });
  expect(momentOf(ticks, 0).wasEdited).toBe(false);
});

test("a node that an edit took out keeps its name, and one that was stopped shows no ports", () => {
  const ticks: Tick[] = [
    { root: tree(isAbove), visited: new Uint8Array([0b11]) },
    { root: tree(), visited: new Uint8Array([1]), changes: [became("2", NodeStatus.IDLE)] },
  ];
  expect(momentOf(ticks).happened).toEqual([{ path: "2", name: "IsAbove", what: "idle", ports: "" }]);
  const stopped = [ticks[0]!, { changes: [became("2", NodeStatus.IDLE)] }];
  expect(momentOf(stopped).happened[0]!.ports).toBe("");
});

test("the node that failed the mission is the last child that failed, from the root down, as the Core has it", () => {
  const root = create(NodeDefinitionSchema, {
    path: "1",
    children: [
      { path: "2", children: [{ path: "3" }] },
      { path: "4", children: [{ path: "5" }, { path: "6" }] },
    ],
  });
  const lowest = (...failed: string[]) => nodeThatFailed(root, (path) => failed.includes(path))?.path;
  expect(lowest("1", "3", "4")).toBe("4");
  expect(lowest("1", "2", "3", "4", "5", "6")).toBe("6");
  expect(lowest("3")).toBeUndefined();
});

test("a failure of an earlier tick is not why the mission failed", () => {
  const ticks: Tick[] = [
    { root: tree(isAbove, { ...isAbove, path: "3" }), visited: new Uint8Array([0b111]), changes: [became("3", FAILURE)] },
    { visited: new Uint8Array([0b011]), changes: [became("2", FAILURE), became("1", FAILURE)] },
  ];
  expect(momentOf(ticks).failed?.path).toBe("2");
});

test("a tick has a change when a node or the tree changed in it, not when a key did", () => {
  const ticks: Tick[] = [
    {},
    { changes: [wrote("example.level", 1)] },
    { changes: [became("1", RUNNING)] },
    { root: tree() },
  ];
  expect(ticksWithAChange(create(GetFailureReplySchema, { ticks }))).toEqual([0, 2, 3]);
});

let asked: number[];
let lookBack: LookBack;
function answer(ticksOf: (lastTicks: number) => MessageInitShape<typeof GetFailureReplySchema>, msPerTick = 0) {
  asked = [];
  lookBack = new LookBack("some-id", () => {});
  vi.useFakeTimers();
  vi.stubGlobal("navigator", { locks: { request: (_: string, ask: () => unknown) => ask() } });
  vi.stubGlobal("fetch", async (url: string, { body }: { body: Uint8Array }) => {
    if (url.endsWith("catalog/nodes")) return new Response(toBinary(ListNodesReplySchema, create(ListNodesReplySchema)) as Uint8Array<ArrayBuffer>);
    const { lastTicks } = fromBinary(GetFailureRequestSchema, body);
    asked.push(lastTicks);
    vi.advanceTimersByTime(msPerTick * lastTicks);
    return new Response(toBinary(GetFailureReplySchema, create(GetFailureReplySchema, ticksOf(lastTicks))) as Uint8Array<ArrayBuffer>);
  });
}
const kept = (count: number) => ({ ticks: Array.from({ length: count }, () => ({})) });
afterEach(() => {
  vi.useRealTimers();
  vi.unstubAllGlobals();
});

test("the end of the record comes first, and then all of it", async () => {
  answer((lastTicks) => kept(Math.min(lastTicks, 600)));
  await lookBack.ask();
  expect(asked).toEqual([10, 40, 160, 640]);
  expect(lookBack).toMatchObject({ isAsking: false, trouble: "" });
});

test("over a slow link no more is asked for than comes in time, and what came stays", async () => {
  answer(kept, 50);
  await lookBack.ask();
  expect(asked).toEqual([10, 40]);
  expect(lookBack.record?.ticks).toHaveLength(40);
  expect(lookBack.trouble).toContain("too slow");
});

test("a record too large for one reply is shown as far as it fits", async () => {
  const tooLarge = { header: { code: ResultCode.UNSUPPORTED, message: "ask for fewer" } };
  answer((lastTicks) => (lastTicks > 100 ? tooLarge : kept(lastTicks)));
  await lookBack.ask();
  expect(lookBack.record?.ticks).toHaveLength(40);
  expect(lookBack.trouble).toBe("ask for fewer");
});

test("once it is left, no more of the record is asked for", async () => {
  answer((lastTicks) => {
    lookBack.leave();
    return kept(lastTicks);
  });
  await lookBack.ask();
  expect(asked).toEqual([10]);
});

test("the record that is looked at is not replaced by that of a newer failure", async () => {
  answer((lastTicks) => ({ ...kept(lastTicks), failedAtNs: BigInt(lastTicks) }));
  await lookBack.ask();
  expect(lookBack.record?.failedAtNs).toBe(10n);
  expect(lookBack.trouble).toContain("another mission has failed since");
});
