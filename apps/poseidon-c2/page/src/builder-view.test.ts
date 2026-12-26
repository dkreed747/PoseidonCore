import { expect, test } from "vitest";
import { whereOn } from "./builder-view";
import type { Direction } from "./layout";
import { treeDirection } from "./tree";

const currentTarget = { getBoundingClientRect: () => ({ left: 100, top: 50, width: 200, height: 40 }) } as Element;
const dropAt = (direction: Direction, clientX: number, clientY: number) => {
  treeDirection.set(direction);
  return whereOn({ currentTarget, clientX, clientY });
};

test("a drop goes before or after by the edges that the layout puts beside each other", () => {
  expect([55, 70, 85].map((y) => dropAt("horizontal", 110, y))).toEqual(["before", "inside", "after"]);
  expect([110, 200, 290].map((x) => dropAt("vertical", x, 55))).toEqual(["before", "inside", "after"]);
});
