import { create } from "@bufbuild/protobuf";
import { expect, test } from "vitest";
import { add, find, ownKeys, setPort, toFile } from "./draft";
import { NodeKind, NodeManifestSchema, PortDirection, TypeKind } from "./generated/poseidon/triton/v1/triton_pb";
import { fromFile } from "./mission-file";

const hash = "32c808744cbd17f993f6ad6a6fdf311cf0e825d9f502fc0dcf2bea70892b284d";
const saved = `poseidon: 1
tree: true
role: 123
fallback: none
interface:
  inputs:
    far: {type: example.Point, description: "a \\"far\\" place: # no comment, \\n two", default: {x: 5.0, y: 1e-09}}
    pace: {type: optional<float>}
  outputs:
    {}
blackboard:
  "null": float
  spots: list<example.Point>
root:
  type: Sequence
  id: 40
  children:
    - type: Find
      id: 7
      ports: {by: ~, found: $spots, label: "5, }", to: $far}
    - type: CircleFor@${hash}
      id: 41
      ports: {center: {x: 60.0, y: -40.0}, seconds: 90.0}
`;
const manifests = new Map(
  [
    { type: "Sequence", kind: NodeKind.COMPOSITE },
    {
      type: "Find",
      kind: NodeKind.ACTION,
      ports: [{ name: "found", direction: PortDirection.OUTPUT, type: { kind: TypeKind.FLOAT } }],
    },
    {
      type: "CircleFor",
      kind: NodeKind.SUBTREE,
      ports: [{ name: "laps", direction: PortDirection.OUTPUT, type: { kind: TypeKind.INTEGER } }],
    },
  ].map((node) => [node.type, create(NodeManifestSchema, node)]),
);

test("a mission goes back as it came, with what the page only keeps", () => {
  const draft = fromFile(saved);
  expect(toFile(draft, ownKeys(draft, manifests, new Set()))).toBe(`poseidon: 1
tree: "true"
role: 123
fallback: none
interface:
  inputs:
    far: {type: example.Point, description: "a \\"far\\" place: # no comment, \\n two", default: {x: 5.0, y: 1e-09}}
    pace: {type: optional<float>}
  outputs:
    {}
blackboard:
  "null": float
  "spots": list<example.Point>
root:
  id: 40
  type: Sequence
  children:
    - id: 7
      type: Find
      ports:
        by: ~
        found: $spots
        label: "5, }"
        to: $far
    - id: 41
      type: CircleFor@${hash}
      ports:
        center: {x: 60.0, y: -40.0}
        seconds: 90.0
`);
});

test("a new node gets a number that the file does not have", () => {
  const draft = add(fromFile(saved), "Find", { at: 40, where: "inside" }, manifests);
  expect(find(draft.root, 42)?.type).toBe("Find");
});

test("a declared key keeps its type, an own port is no key, and a pinned subtree still declares one", () => {
  const draft = setPort(fromFile(saved), 41, "laps", "$count");
  expect(Object.fromEntries(ownKeys(draft, manifests, new Set()))).toEqual({
    null: "float",
    spots: "list<example.Point>",
    count: "int",
  });
  expect(ownKeys(setPort(draft, 41, "laps", "$pace"), manifests, new Set()).has("pace")).toBe(false);
});

test.each([
  ["a field of the file", saved.replace("role:", "team:"), "the file has 'team'"],
  ["a field of a node", saved.replace("type: Find", "type: Find\n      retries: 3"), "a node of the file has 'retries'"],
  ["a side of the interface", saved.replace("outputs:", "both:"), "the interface has 'both'"],
  ["another format", saved.replace("poseidon: 1", "poseidon: 2"), "the file is not of format 1"],
  ["a node without an id", saved.replace("      id: 7\n", ""), "a node of the file has no id"],
  ["children that are no list", saved.replace(/children:[^]*/, "children: 5\n"), "children of node 40 is no list"],
  ["what is no YAML", saved.replace("90.0}", "90.0"), ""],
])("%s that the page cannot keep is refused", (_, file, words) => {
  expect(() => fromFile(file)).toThrow(words);
});

test("a key that the file writes and does not declare is the vehicle's, also once the vehicle has it no more", () => {
  const draft = fromFile(saved.replace("found: $spots", "found: $winch.speed"));
  expect(ownKeys(draft, manifests, new Set()).has("winch.speed")).toBe(false);
  expect(ownKeys(setPort(draft, 7, "found", "$mine"), manifests, new Set()).get("mine")).toBe("float");
});

test("a port without a value stays bound to nothing", () => {
  const draft = fromFile("poseidon: 1\ntree: a\nroot:\n  type: Find\n  id: 1\n  ports:\n    by:\n");
  expect(draft.root?.ports).toEqual({ by: "~" });
});
