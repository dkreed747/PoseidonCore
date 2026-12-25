import { expect, test } from "vitest";
import { type Place, Track } from "./track";

const drive = (track: Track, ...places: Place[]) => places.forEach((place, i) => track.add(place, i, i));

test("a track has every place once, in one line", () => {
  const track = new Track();
  drive(track, [1, 50], [1, 50], [2, 50]);
  expect(track.legs).toEqual([[[1, 50], [2, 50]]]);
  expect(track.changes).toBe(2);
});

test("no line is drawn across a time in which nobody knew where the robot was", () => {
  const track = new Track();
  drive(track, [1, 50], [2, 50]);
  track.cut();
  expect(track.place).toEqual([2, 50]);
  drive(track, [5, 50]);
  expect(track.legs).toEqual([[[1, 50], [2, 50]], [[5, 50]]]);
});

test("a place that was last written long ago shows, and ends the line", () => {
  const track = new Track();
  track.add([1, 50], 0, 0);
  track.add([1, 50], 0, 12_000);
  expect(track.place).toEqual([1, 50]);
  expect(track.placedAt).toBe(0);
  track.add([2, 50], 12_500, 12_500);
  expect(track.legs).toEqual([[[1, 50]], [[2, 50]]]);
});

test("a track over the date line does not go round the Earth", () => {
  const track = new Track();
  drive(track, [179.9, 10], [-179.9, 10], [179.8, 10]);
  expect(track.legs[0]!.map(([longitude]) => +longitude.toFixed(1))).toEqual([179.9, 180.1, 179.8]);
  expect(track.place).toEqual([179.8, 10]);
});

test("a long track keeps its start and its end, and is as fine at the start as at the end", () => {
  const track = new Track();
  for (let i = 0; i <= 172_800; ++i) track.add([i / 1000, 50], i, i);
  const [leg] = track.legs;
  expect(track.points).toBe(leg!.length);
  expect(leg!.length).toBeLessThanOrEqual(7200);
  expect(leg![0]).toEqual([0, 50]);
  expect(leg!.at(-1)).toEqual([172.8, 50]);
  const gaps = leg!.slice(1).map(([longitude], i) => longitude - leg![i]![0]);
  expect(Math.max(...gaps)).toBeCloseTo(0.032);
});

test("a place is old once it was written more than 3 s ago", () => {
  const track = new Track();
  track.add([1, 50], 1000, 5000);
  expect(track.isOld(4000)).toBe(false);
  expect(track.isOld(4001)).toBe(true);
});

test("no line is drawn where the map ends, near the poles", () => {
  const track = new Track();
  drive(track, [1, 85], [1, 86], [1, 87], [1, 85]);
  expect(track.legs).toEqual([[[1, 85]], [[1, 85]]]);
});

test("a track of very many short lines loses the oldest of them", () => {
  const track = new Track();
  for (let i = 0; i < 20_000; ++i) {
    track.cut();
    drive(track, [i / 1000, 50], [i / 1000, 51]);
  }
  expect(track.points).toBe(track.legs.flat().length);
  expect(track.points).toBeLessThanOrEqual(7200);
  expect(track.legs.length).toBeGreaterThan(2000);
  expect(track.legs.at(-1)).toEqual([[19.999, 50], [19.999, 51]]);
});
