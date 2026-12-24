import { create, type MessageInitShape } from "@bufbuild/protobuf";
import { expect, test } from "vitest";
import {
  NodeDefinitionSchema,
  NodeStatus,
} from "./generated/poseidon/triton/v1/triton_pb";
import { place } from "./layout";
import { runningLeaves } from "./tree";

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
