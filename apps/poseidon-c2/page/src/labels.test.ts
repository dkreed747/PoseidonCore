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

test("a label stands below its robot, on the side that neither its lines nor its track cross", () => {
  const degrees = (angle: number) => (angle * Math.PI) / 180;
  expect([45, 135, 225, 315].map((angle) => sideFor(degrees(angle), "beside"))).toEqual(["right", "left", "right", "left"]);
  expect(sideFor(undefined, "left")).toBe("beside");
  expect(lineUp([spot(100, 0, "right"), spot(300, 0, "left")])).toEqual([
    { right: 0, down: 24 },
    { right: -88, down: 24 },
  ]);
});

test("a robot that sways around north does not throw its label from side to side", () => {
  expect(sideFor(0.05, "left")).toBe("left");
  expect(sideFor(-0.05, "right")).toBe("right");
});
