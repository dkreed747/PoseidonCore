import { expect, test } from "vitest";
import { lineUp, type Side, sideFor } from "./labels";

const spot = (x: number, y: number, side: Side = "beside") => ({ x, y, labelWidth: 60, side });
const downs = (...spots: ReturnType<typeof spot>[]) => lineUp(spots).map(({ down }) => down);

test("a label with room stays beside its robot", () => {
  expect(downs(spot(0, 0), spot(200, 0), spot(0, 50))).toEqual([0, 0, 0]);
});

test("the names of robots in one place are listed below each other", () => {
  expect(downs(spot(0, 0), spot(0, 0), spot(0, 0))).toEqual([0, 24, 48]);
});

test("a label covers neither another robot nor a label that was moved down", () => {
  expect(downs(spot(0, 0), spot(40, 5))).toEqual([29, 0]);
  expect(downs(spot(0, 0), spot(0, 0), spot(0, 20))).toEqual([0, 24, 28]);
});

const degrees = (...angles: number[]) => angles.map((angle) => (angle * Math.PI) / 180);

test("a label stands below its robot, on the side that neither its lines nor its track cross", () => {
  expect(sideFor([], "left")).toBe("beside");
  expect([45, 135, 225, 315].map((way) => sideFor(degrees(way, way, way + 180), "beside"))).toEqual(["right", "left", "right", "left"]);
  expect(sideFor(degrees(60, 120, 300), "beside")).toBe("left");
  expect(sideFor(degrees(300, 240, 60), "beside")).toBe("right");
  expect(lineUp([spot(100, 0, "right"), spot(300, 0, "left")])).toEqual([
    { right: 0, down: 24 },
    { right: -88, down: 24 },
  ]);
});

test("a robot that sways does not throw its label from side to side", () => {
  for (const way of [0, 90, 180, 270])
    for (const sway of [-14, 14])
      for (const side of ["left", "right"] as const) expect(sideFor(degrees(way + sway, way + sway + 180), side)).toBe(side);
});
