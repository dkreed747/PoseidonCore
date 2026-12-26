import { create } from "@bufbuild/protobuf";
import { expect, test } from "vitest";
import { add, brokenPorts, type Draft, type DraftNode, move, newDraft, ownKeys, remove, setPort, toFile } from "./draft";
import { NodeKind, NodeManifestSchema, PortDirection, TypeKind } from "./generated/poseidon/triton/v1/triton_pb";

const { COMPOSITE, DECORATOR, ACTION } = NodeKind;
const point = { kind: TypeKind.STRUCT, name: "example.Point" };
const manifests = new Map(
  [
    { type: "Sequence", kind: COMPOSITE },
    { type: "Repeat", kind: DECORATOR },
    { type: "Fly", kind: ACTION, ports: [{ name: "to", direction: PortDirection.INPUT, type: point }] },
    {
      type: "Find",
      kind: ACTION,
      ports: [
        { name: "found", direction: PortDirection.OUTPUT, type: { kind: TypeKind.LIST, element: point } },
        { name: "speed", direction: PortDirection.OUTPUT, type: { kind: TypeKind.FLOAT } },
      ],
    },
  ].map((node) => [node.type, create(NodeManifestSchema, node)]),
);

const words = ({ id, type, children }: DraftNode): string =>
  `${type}${id}${children.length ? `(${children.map(words).join(" ")})` : ""}`;
const shape = ({ root }: Draft) => (root ? words(root) : "");
const put = (draft: Draft, type: string, at = 0, where: "before" | "inside" | "after" = "inside") =>
  add(draft, type, { at, where }, manifests);

const emptyDraft = newDraft();
const one = put(emptyDraft, "Fly");
const three = put(put(put(emptyDraft, "Sequence"), "Fly", 1), "Find", 1);

test("a node goes inside, before or after the one it is dropped on", () => {
  expect(shape(three)).toBe("Sequence1(Fly2 Find3)");
  expect(shape(put(three, "Fly", 3, "before"))).toBe("Sequence1(Fly2 Fly4 Find3)");
  expect(shape(put(three, "Fly", 2, "after"))).toBe("Sequence1(Fly2 Fly4 Find3)");
  expect(shape(put(three, "Repeat", 1))).toBe("Sequence1(Fly2 Find3 Repeat4)");
});

test("a node dropped inside one that takes no children comes after it", () => {
  expect(shape(put(three, "Fly", 2))).toBe("Sequence1(Fly2 Fly4 Find3)");
});

test("a node put at one that is gone goes to the root, and the tree stays", () => {
  expect(shape(put(remove(three, 3), "Fly", 3))).toBe("Sequence1(Fly2 Fly4)");
  expect(shape(put(one, "Find", 9))).toBe("Sequence3(Fly1 Find2)");
});

test("the second behavior of a tree makes it a sequence", () => {
  expect(shape(put(one, "Find", 1))).toBe("Sequence3(Fly1 Find2)");
  expect(shape(put(one, "Find", 1, "before"))).toBe("Sequence3(Find2 Fly1)");
});

test("beside a root that takes children is the first or the last place in it", () => {
  expect(shape(put(three, "Fly", 1, "before"))).toBe("Sequence1(Fly4 Fly2 Find3)");
  expect(shape(put(three, "Fly", 1, "after"))).toBe("Sequence1(Fly2 Find3 Fly4)");
});

test("a node that takes children goes around the root when it is dropped before it", () => {
  expect(shape(put(three, "Repeat", 1, "before"))).toBe("Repeat4(Sequence1(Fly2 Find3))");
});

test("a node moves with what is below it, and never into itself", () => {
  const deep = put(put(three, "Repeat", 1), "Fly", 4);
  expect(shape(deep)).toBe("Sequence1(Fly2 Find3 Repeat4(Fly5))");
  expect(shape(move(deep, 4, { at: 2, where: "before" }, manifests))).toBe("Sequence1(Repeat4(Fly5) Fly2 Find3)");
  expect(move(deep, 4, { at: 5, where: "after" }, manifests)).toBe(deep);
  expect(move(deep, 1, { at: 5, where: "after" }, manifests)).toBe(deep);
});

test("a node is taken away with what is below it, and its number is not given again", () => {
  expect(shape(put(remove(three, 3), "Fly", 1))).toBe("Sequence1(Fly2 Fly4)");
  expect(remove(three, 1).root).toBeUndefined();
});

test("the file has each node with its id and its ports as they were typed", () => {
  const typed = setPort(setPort({ ...three, name: "a: b" }, 2, "to", " { x: 5 } "), 3, "speed", " ");
  expect(toFile(typed, new Map())).toBe(`poseidon: 1
tree: "a: b"
root:
  id: 1
  type: Sequence
  children:
    - id: 2
      type: Fly
      ports:
        to: { x: 5 }
    - id: 3
      type: Find
`);
});

test("a key that only the mission has is declared with the type of the output that writes it", () => {
  const typed = [
    ["found", "$spots"],
    ["speed", "$drive.speed"],
  ].reduce((draft, [port, key]) => setPort(draft, 3, port!, key!), setPort(three, 2, "to", "$nav.position"));
  expect(toFile(typed, ownKeys(typed, manifests, new Set(["drive.speed", "nav.position"])))).toContain(
    'blackboard:\n  "spots": list<example.Point>\nroot:',
  );
});

test("a port whose text would run on into the rest of the file is named", () => {
  const broken = (text: string) => brokenPorts(setPort(three, 2, "to", text)).length > 0;
  for (const text of ["{ x: 5", "[1, 2}", "5 }", '"open', "{ name: 'open }"]) expect(broken(text), text).toBe(true);
  for (const text of ["", "{ x: [1, 2] }", "it's", '"a } b"', "'[' ", '"a \\" b"', "$key"]) {
    expect(broken(text), text).toBe(false);
  }
});
