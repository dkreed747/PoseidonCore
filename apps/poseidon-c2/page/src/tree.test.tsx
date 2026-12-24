import { create, type MessageInitShape } from "@bufbuild/protobuf";
import { expect, test } from "vitest";
import {
  NodeDefinitionSchema,
  NodeStatus,
} from "./generated/poseidon/triton/v1/triton_pb";
import { place } from "./layout";
import { ReactFlowProvider } from "@xyflow/react";
import { type ComponentProps } from "react";
import { renderToStaticMarkup } from "react-dom/server";
import { CardView, firstView, runningLeaves, StatusContext } from "./tree";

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

test("each node shows its own status, in its word and its color", () => {
  const card = (id: string) => {
    const props = { id, data: { name: "Fly", kind: "action", ports: "" } } as ComponentProps<typeof CardView>;
    const statuses = new Map([["1", NodeStatus.RUNNING], ["2", NodeStatus.FAILURE]]);
    return renderToStaticMarkup(
      <ReactFlowProvider>
        <StatusContext value={statuses}>
          <CardView {...props} />
        </StatusContext>
      </ReactFlowProvider>,
    );
  };
  expect(card("1")).toMatch(/class="card running".*<em>running</);
  expect(card("2")).toMatch(/class="card failure".*<em>failure</);
  expect(card("3")).toMatch(/class="card ".*<em></);
});

test("a small tree is first seen whole, and a large one where it runs", () => {
  expect(firstView(60, ["7"])).not.toHaveProperty("nodes");
  expect(firstView(61, ["7"])).toMatchObject({ nodes: [{ id: "7" }] });
});
