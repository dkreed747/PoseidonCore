import { create, type MessageInitShape } from "@bufbuild/protobuf";
import { expect, test } from "vitest";
import {
  NodeDefinitionSchema,
  NodeManifestSchema,
  NodeStatus,
  TypeKind,
  type TypeDescriptor,
  TypeDescriptorSchema,
} from "./generated/poseidon/triton/v1/triton_pb";
import { place } from "./layout";
import { portsText, runningLeaves } from "./tree";

type Definition = MessageInitShape<typeof NodeDefinitionSchema>;
const node = (path: string, ...children: Definition[]) => create(NodeDefinitionSchema, { path, children });
const root = node("1", node("2", node("3"), node("4")), node("5"));

test("every leaf has a row of its own, and a parent is in the middle of its children", () => {
  expect(place(root).map(({ node: { path }, parent, depth, row }) => [path, parent, depth, row])).toEqual([
    ["1", undefined, 0, 1.25],
    ["2", "1", 1, 0.5],
    ["3", "2", 2, 0],
    ["4", "2", 2, 1],
    ["5", "1", 1, 2],
  ]);
});

test("what runs now are the behaviors, not the nodes above them", () => {
  const { RUNNING, SUCCESS } = NodeStatus;
  const statuses = new Map([["1", RUNNING], ["2", RUNNING], ["3", SUCCESS], ["4", RUNNING]]);
  expect(runningLeaves(root, statuses).map(({ path }) => path)).toEqual(["4"]);
});

test("ports are written with the names of their type, for a subtree with a hash too", () => {
  const point = { kind: TypeKind.STRUCT, name: "example.Point" };
  const types = new Map<string, TypeDescriptor>([
    [point.name, create(TypeDescriptorSchema, { name: point.name, fields: [{ name: "x" }, { name: "y" }] })],
  ]);
  const manifests = new Map([["Go", create(NodeManifestSchema, { type: "Go", ports: [{ name: "to", type: point }] })]]);
  const items = [1, 2].map((value) => ({ kind: { case: "floatValue" as const, value } }));
  const go = create(NodeDefinitionSchema, {
    type: "Go@3fa9c2",
    ports: [
      { port: "to", to: { case: "literal", value: { kind: { case: "structValue", value: { items } } } } },
      { port: "speed", to: { case: "key", value: "example.speed" } },
    ],
  });
  expect(portsText(go, manifests, types)).toBe("to: {x: 1.0, y: 2.0}\nspeed: $example.speed");
});
