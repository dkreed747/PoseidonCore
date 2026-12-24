import { create, type MessageInitShape } from "@bufbuild/protobuf";
import { expect, test } from "vitest";
import {
  NodeDefinitionSchema,
  NodeStatus,
} from "./generated/poseidon/triton/v1/triton_pb";
import { card, corner, nextView, place, type Placed } from "./layout";
import { ReactFlowProvider, type Viewport } from "@xyflow/react";
import { type ComponentProps } from "react";
import { renderToStaticMarkup } from "react-dom/server";
import { CardView, ReachedContext, runningLeaves, StatusContext } from "./tree";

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

const draw = (id: string, reached?: Set<string>) => {
  const props = { id, data: { name: "Fly", kind: "action", ports: "" } } as ComponentProps<typeof CardView>;
  const statuses = new Map([["1", NodeStatus.RUNNING], ["2", NodeStatus.FAILURE]]);
  return renderToStaticMarkup(
    <ReactFlowProvider>
      <StatusContext value={statuses}>
        <ReachedContext value={reached}>
          <CardView {...props} />
        </ReachedContext>
      </StatusContext>
    </ReactFlowProvider>,
  );
};

test("each node shows its own status, in its word and its color", () => {
  expect(draw("1")).toMatch(/class="card running".*<em>running</);
  expect(draw("2")).toMatch(/class="card failure".*<em>failure</);
  expect(draw("3")).toMatch(/class="card ".*<em></);
});

test("a node that the tick did not reach is pale, once it is known which it reached", () => {
  expect(draw("1", new Set(["1"]))).toContain('class="card running"');
  expect(draw("2", new Set(["1"]))).toContain('class="card failure pale"');
});

const row = (length: number) => place(node("0", ...Array.from({ length }, (_, i) => node(`${i + 1}`))));
const laptop = { width: 1300, height: 340 };
const seen = (path: string, all: Placed[], { x, y, zoom }: Viewport) => {
  const at = corner(all.find((one) => one.node.path === path)!);
  return { x: x + at.x * zoom, y: y + at.y * zoom };
};

test("a tree that can be read is seen whole", () => {
  const all = row(9);
  const view = nextView(all, "9", laptop);
  expect(view.zoom).toBeGreaterThan(0.6);
  for (const { node } of all) {
    const { x, y } = seen(node.path, all, view);
    expect(Math.min(x, y)).toBeGreaterThanOrEqual(0);
    expect(x + card.width * view.zoom).toBeLessThanOrEqual(laptop.width);
    expect(y + card.height * view.zoom).toBeLessThanOrEqual(laptop.height);
  }
});

test("a tree that is too large, or a window too narrow, opens in the middle of what runs", () => {
  expect(seen("80", row(90), nextView(row(90), "80", laptop))).toEqual({ x: 555, y: 148 });
  expect(nextView(place(root), "3", { width: 200, height: 340 }).zoom).toBe(1);
});

test("the view of a large tree stays while what runs is in it, and then goes there", () => {
  const view = nextView(row(90), "40", laptop);
  expect(nextView(row(90), "41", laptop, view)).toBe(view);
  expect(seen("60", row(90), nextView(row(90), "60", laptop, view))).toEqual({ x: 555, y: 148 });
});

test("a node that an edit took away leaves the view on the tree", () => {
  expect(seen("0", row(90), nextView(row(90), "gone", laptop))).toEqual({ x: 555, y: 148 });
});
