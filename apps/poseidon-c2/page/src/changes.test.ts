import { create } from "@bufbuild/protobuf";
import { expect, test } from "vitest";
import { carryOver, changesBetween, effectOf, toOps } from "./changes";
import { type Draft, type DraftNode, newDraft, remove, setPort } from "./draft";
import { NodeKind, NodeManifestSchema, NodeStatus } from "./generated/poseidon/triton/v1/triton_pb";

const node = (id: number, type: string, children: DraftNode[] = [], ports = {}): DraftNode => ({ id, type, ports, children });
const flies = node(1, "Sequence", [node(2, "Fly", [], { speed: "1.5" }), node(3, "Fly"), node(4, "Retry", [node(5, "Fly")])]);
const manifests = new Map(
  Object.entries({ Fly: NodeKind.ACTION, Retry: NodeKind.DECORATOR, Circle: NodeKind.SUBTREE }).map(([type, kind]) => [
    type,
    create(NodeManifestSchema, { type, kind }),
  ]),
);
const { SUCCESS, RUNNING } = NodeStatus;
const statuses = (all: Record<string, NodeStatus>) => new Map(Object.entries(all));
const opsTo = (after: DraftNode) =>
  toOps(changesBetween(flies, after), { manifests, types: new Map() }).map(({ op }) => {
    if (op.case === "insert") return `insert ${op.value.node!.type}${op.value.node!.ports.length || ""} under ${op.value.parent} at ${op.value.position}`;
    if (op.case === "set") return `set ${op.value.node} ${op.value.binding!.port} ${op.value.binding!.to.case}`;
    return `remove ${op.value?.node}`;
  });

test("a removed node takes what is below it along, and new ones go where they stand once it is gone", () => {
  const after = node(1, "Sequence", [
    node(6, "Fly", [], { speed: " " }),
    node(2, "Fly", [], { speed: " ", level: "$deep" }),
    node(7, "Retry", [node(8, "Fly")]),
    node(3, "Fly"),
  ]);
  expect(opsTo(after)).toEqual([
    "remove 4",
    "insert Fly under 1 at 0",
    "set 2 speed undefined",
    "set 2 level key",
    "insert Retry under 1 at 2",
  ]);
  expect(opsTo(flies)).toEqual([]);
});

test("a node with the same number at another place, or of another type, goes and is new", () => {
  const whatChanges = (after: DraftNode) => changesBetween(flies, after).map(({ what, node: { id } }) => `${what} ${id}`);
  const [two, three, four] = flies.children as [DraftNode, DraftNode, DraftNode];
  expect(whatChanges({ ...flies, children: [four, two, three] })).toEqual(["gone 4", "new 4"]);
  expect(whatChanges({ ...flies, children: [three, four, two] })).toEqual(["gone 2", "new 2"]);
  expect(whatChanges({ ...flies, children: [two, three, { ...four, children: [] }, node(5, "Fly")] })).toEqual(["gone 5", "new 5"]);
  expect(whatChanges({ ...flies, children: [two, node(3, "Circle"), four] })).toEqual(["gone 3", "new 3"]);
});

test("each change says what it does to what runs now", () => {
  const says = (after: DraftNode, now: Record<string, NodeStatus>) =>
    changesBetween(flies, after).map((change) => effectOf(change, statuses(now), manifests));
  const faster = setPort({ ...newDraft(), root: flies }, 2, "speed", "2").root!;
  expect(says(faster, { 1: RUNNING, 2: RUNNING })).toEqual([
    { words: "It runs now. It is stopped and starts again with this.", stops: true },
  ]);
  expect(says(faster, { 1: RUNNING, 2: SUCCESS })).toEqual([
    { words: "It has ended, so this counts from its next run.", stops: false },
  ]);
  const inserted = { ...flies, children: flies.children.toSpliced(1, 0, node(6, "Fly")) };
  expect(says(inserted, { 1: RUNNING, 2: RUNNING })[0]!.words).toBe("");
  expect(says(inserted, { 1: RUNNING, 2: SUCCESS, 3: RUNNING })).toEqual([
    { words: "It runs before Fly 3, which runs now and is stopped for it.", stops: true },
  ]);
  const without = { ...flies, children: flies.children.slice(0, 2) };
  expect(says(without, { 1: RUNNING, 4: RUNNING, 5: RUNNING })).toEqual([
    { words: "It runs now, and is stopped. The mission goes on without it, and ends if nothing is left to run.", stops: true },
  ]);
  const inside = { type: "Parallel", children: [node(2, "Circle")] };
  const more = { ...inside, children: [node(2, "Circle", [], { laps: "2" }), node(3, "Fly")] };
  const both = changesBetween({ ...flies, ...inside }, { ...flies, ...more });
  expect(both.map((change) => effectOf(change, statuses({ 1: RUNNING, 2: RUNNING }), manifests).words)).toEqual([
    "It runs now. What reads this inside it is stopped and starts again.",
    "It starts at once, beside the others.",
  ]);
  const retries = setPort({ ...newDraft(), root: flies }, 4, "times", "2").root!;
  expect(says(retries, { 4: RUNNING })[0]!.stops).toBe(false);
});

test("after an edit the draft, and each one before it, has the numbers and the texts of the robot", () => {
  const draftOf = (root: DraftNode, lastId: number): Draft => ({ ...newDraft(), root, lastId });
  const sent = draftOf(node(1, "Sequence", [node(8, "Circle"), node(2, "Fly", [], { speed: "2" })]), 8);
  const now = node(1, "Sequence", [node(6, "Circle@3fa9c2"), node(2, "Fly", [], { speed: "2.0" })]);
  const over = carryOver(sent.root!, now, 5)!;
  expect(over.carry(sent).root).toEqual(now);
  expect(over.carry(draftOf(flies, 5)).root).toEqual(flies);
  const typedOn = setPort(draftOf({ ...sent.root!, children: [...sent.root!.children, node(9, "Fly")] }, 9), 8, "laps", "3");
  const ops = changesBetween(now, over.carry(typedOn).root!).map(({ what, node: { id } }) => `${what} ${id}`);
  expect(ops).toEqual(["set 6", "new 10"]);
  expect(over.carry(typedOn).lastId).toBe(10);
  expect(over.last).toBe(6);
  expect(carryOver(remove(sent, 8).root!, now, 5)).toBeUndefined();
});
