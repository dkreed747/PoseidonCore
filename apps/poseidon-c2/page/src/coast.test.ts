import { expect, test } from "vitest";
import { filled, unrolled } from "./coast";
import type { Place } from "./track";

test("an island on the date line stays in one piece", () => {
  const ring: Place[] = [[179, -17], [-179, -17], [-179, -16], [179, -16], [179, -17]];
  expect(filled(unrolled(ring))).toEqual([[179, -17], [181, -17], [181, -16], [179, -16], [179, -17]]);
});

test("land that is written as east and west of the date line at once is put on the side where it lies", () => {
  const ring: Place[] = [[-180, 65], [10, 60], [120, 30], [-180, 65]];
  expect(unrolled(ring)).toEqual([[180, 65], [10, 60], [120, 30], [180, 65]]);
});

test("land that goes round the pole is filled up to it", () => {
  const ring: Place[] = [[-180, -70], [-60, -70], [60, -70], [-180, -70]];
  expect(filled(unrolled(ring))).toEqual([[-180, -70], [-60, -70], [60, -70], [180, -70], [180, -90], [-180, -90], [-180, -70]]);
});
