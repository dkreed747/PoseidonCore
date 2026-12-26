import { create, type MessageInitShape } from "@bufbuild/protobuf";
import { expect, test } from "vitest";
import {
  NodeDefinitionSchema,
  NodeStatus,
} from "./generated/poseidon/triton/v1/triton_pb";
import { card, type Direction, nextView, place, type Placed } from "./layout";
import { ReactFlowProvider, type Viewport } from "@xyflow/react";
import { type ComponentProps } from "react";
import { renderToStaticMarkup } from "react-dom/server";
import { CardView, ReachedContext, runningLeaves, StatusContext } from "./tree";

type Definition = MessageInitShape<typeof NodeDefinitionSchema>;
const node = (path: string, ...children: Definition[]) => create(NodeDefinitionSchema, { path, children });
const root = node("1", node("2", node("3"), node("4")), node("5"));

const spots = (direction: Direction) =>
  place(root, direction).map(({ node: { path }, parent, x, y }) => ({ path, parent, x, y }));

test("every leaf has a row of its own, and a parent is in the middle of its children", () => {
  const [one, two, three, four, five] = spots("horizontal");
  expect([one, two, three, four, five].map((spot) => spot?.parent)).toEqual([undefined, "1", "2", "2", "1"]);
  expect(one!.x).toBeLessThan(two!.x);
  expect(two!.x).toBeLessThan(three!.x);
  expect(five!.x).toBe(two!.x);
  expect(four!.y - three!.y).toBeGreaterThan(card.height);
  expect(five!.y - four!.y).toBe(four!.y - three!.y);
  expect(two!.y).toBe((three!.y + four!.y) / 2);
  expect(one!.y).toBe((two!.y + five!.y) / 2);
});

test("a vertical tree goes down, with children from left to right", () => {
  const [one, two, three, four, five] = spots("vertical");
  expect(two!.y - one!.y).toBeGreaterThan(card.height);
  expect(three!.y - two!.y).toBe(two!.y - one!.y);
  expect(five!.y).toBe(two!.y);
  expect(four!.x - three!.x).toBeGreaterThan(card.width);
  expect(two!.x).toBe((three!.x + four!.x) / 2);
});

test("what runs now are the behaviors, not the nodes above them", () => {
  const { RUNNING, SUCCESS } = NodeStatus;
  const statuses = new Map([["1", RUNNING], ["2", RUNNING], ["3", SUCCESS], ["4", RUNNING]]);
  expect(runningLeaves(root, statuses).map(({ path }) => path)).toEqual(["4"]);
});

const draw = (id: string, reached?: Set<string>, name = "Fly", kind = "action") => {
  const props = { id, data: { name, kind, ports: "" } } as ComponentProps<typeof CardView>;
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
  expect(draw("1")).toMatch(/class="card action running".*<em>running</);
  expect(draw("2")).toMatch(/class="card action failure".*<em>failure</);
  expect(draw("3")).toMatch(/class="card action ".*<em></);
});

test("a node that the tick did not reach is pale, once it is known which it reached", () => {
  expect(draw("1", new Set(["1"]))).toContain('class="card action running"');
  expect(draw("2", new Set(["1"]))).toContain('class="card action failure pale"');
});

const outlineOf = (name: string, kind: string) => draw("3", undefined, name, kind).match(/class="outline" d="([^"]*)"/)?.[1];

test("each composite has a shape of its own, and one that the page does not know still shows", () => {
  const known = ["Sequence", "Fallback", "Parallel"].map((name) => outlineOf(name, "composite"));
  expect(new Set([...known, outlineOf("Fly", "action")]).size).toBe(4);
  expect(outlineOf("Newer", "composite")).toBe(outlineOf("Fly", "action"));
});

const row = (length: number) => place(node("0", ...Array.from({ length }, (_, i) => node(`${i + 1}`))), "horizontal");
const laptop = { width: 1300, height: 340 };
const middle = { x: (laptop.width - card.width) / 2, y: (laptop.height - card.height) / 2 };
const seen = (path: string, all: Placed[], { x, y, zoom }: Viewport) => {
  const at = all.find((one) => one.node.path === path)!;
  return { x: x + at.x * zoom, y: y + at.y * zoom };
};

test("a tree that can be read is seen whole", () => {
  const all = row(7);
  const view = nextView(all, "7", laptop);
  expect(view.zoom).toBeGreaterThan(0.55);
  for (const { node } of all) {
    const { x, y } = seen(node.path, all, view);
    expect(Math.min(x, y)).toBeGreaterThanOrEqual(0);
    expect(x + card.width * view.zoom).toBeLessThanOrEqual(laptop.width);
    expect(y + card.height * view.zoom).toBeLessThanOrEqual(laptop.height);
  }
});

test("a tree that is too large, or a window too narrow, opens in the middle of what runs", () => {
  expect(seen("80", row(90), nextView(row(90), "80", laptop))).toEqual(middle);
  expect(nextView(place(root, "horizontal"), "3", { width: 200, height: 340 }).zoom).toBe(1);
});

test("the view of a large tree stays while what runs is in it, and then goes there", () => {
  const view = nextView(row(90), "40", laptop);
  expect(nextView(row(90), "41", laptop, view)).toBe(view);
  expect(seen("60", row(90), nextView(row(90), "60", laptop, view))).toEqual(middle);
});

test("a node that an edit took away leaves the view on the tree", () => {
  expect(seen("0", row(90), nextView(row(90), "gone", laptop))).toEqual(middle);
});
