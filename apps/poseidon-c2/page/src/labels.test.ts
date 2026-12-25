import { expect, test } from "vitest";
import { lineUp } from "./labels";

const spot = (x: number, y: number) => ({ x, y, labelWidth: 60 });

test("a label with room stays beside its robot", () => {
  expect(lineUp([spot(0, 0), spot(200, 0), spot(0, 50)])).toEqual([0, 0, 0]);
});

test("the names of robots in one place are listed below each other", () => {
  expect(lineUp([spot(0, 0), spot(0, 0), spot(0, 0)])).toEqual([0, 24, 48]);
});

test("a label covers neither another robot nor a label that was moved down", () => {
  expect(lineUp([spot(0, 0), spot(40, 5)])).toEqual([29, 0]);
  expect(lineUp([spot(0, 0), spot(0, 0), spot(0, 20)])).toEqual([0, 24, 28]);
});
