import { expect, test } from "vitest";
import { type Place, Track } from "./track";

const line = (track: Track) => track.history(Infinity);
const drive = (track: Track, ...places: Place[]) => places.forEach((place, i) => track.add(place, i, i));

test("a track has every place once, in one line", () => {
  const track = new Track();
  drive(track, [1, 50], [1, 50], [2, 50]);
  expect(line(track)).toEqual([[[1, 50], [2, 50]]]);
  expect(track.changes).toBe(2);
});

test("no line is drawn across a time in which nobody knew where the robot was", () => {
  const track = new Track();
  drive(track, [1, 50], [2, 50]);
  track.cut();
  expect(track.place).toEqual([2, 50]);
  drive(track, [5, 50]);
  expect(line(track)).toEqual([[[1, 50], [2, 50]], [[5, 50]]]);
});

test("a place that was last written long ago shows, and ends the line", () => {
  const track = new Track();
  track.add([1, 50], 0, 0);
  track.add([1, 50], 0, 12_000);
  expect(track.place).toEqual([1, 50]);
  expect(track.placedAt).toBe(0);
  track.add([2, 50], 12_500, 12_500);
  expect(line(track)).toEqual([[[1, 50]], [[2, 50]]]);
});

test("a track over the date line does not go round the Earth", () => {
  const track = new Track();
  drive(track, [179.9, 10], [-179.9, 10], [179.8, 10]);
  expect(line(track)[0]!.map(([longitude]) => +longitude.toFixed(1))).toEqual([179.9, 180.1, 179.8]);
  expect(track.place).toEqual([179.8, 10]);
});

test("a long track keeps its start and its end, and is as fine at the start as at the end", () => {
  const track = new Track();
  for (let i = 0; i <= 172_800; ++i) track.add([i / 1000, 50], i, i);
  const [leg] = line(track);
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
  expect(line(track)).toEqual([[[1, 85]], [[1, 85]]]);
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
  expect(line(track).at(-1)).toEqual([[19.999, 50], [19.999, 51]]);
});

const metre = 1 / 111_195;

test("the course is the way over the last seconds, and leads to where the robot will be", () => {
  const track = new Track();
  for (let s = 0; s <= 20; ++s) track.add([10, 60 + 2 * s * metre], s * 1000, s * 1000);
  for (let s = 21; s <= 30; ++s) track.add([10 + (s - 20) * 4 * metre, 60 + 40 * metre], s * 1000, s * 1000);
  expect(track.motion!.course).toBeCloseTo(Math.PI / 2);
  expect(track.motion!.speed).toBeCloseTo(2);
  const [from, to] = track.ahead(60_000);
  expect(from).toEqual(track.place);
  expect((to![0] - from![0]) / metre).toBeCloseTo(240);
  expect(to![1]).toBeCloseTo(from![1]);
});

test("a robot that stays, was only just found or is lost has no course", () => {
  const track = new Track();
  track.add([1, 50], 0, 0);
  track.add([1, 50 + 2 * metre], 900, 900);
  expect(track.motion).toBeUndefined();
  track.add([1, 50 + 4 * metre], 2000, 2000);
  expect(track.motion!.speed).toBeCloseTo(2);
  track.cut();
  expect(track.motion).toBeUndefined();
  expect(track.ahead(60_000)).toEqual([]);
  for (let s = 10; s <= 20; ++s) track.add([1, 50 + 0.1 * (s % 2) * metre], s * 1000, s * 1000);
  expect(track.motion).toBeUndefined();
});

test("a turn is in the course after 5 s, and a drift of 0.15 m/s is no course", () => {
  const track = new Track();
  const go = (from: number, to: number, east: number) => {
    for (let s = from; s <= to; ++s) track.add([Math.max(0, s - 10) * east * metre, Math.min(s, 10) * metre], s * 1000, s * 1000);
  };
  go(0, 14, 1);
  expect(track.motion!.course).toBeLessThan(1.5);
  go(15, 15, 1);
  expect(track.motion!.course).toBeCloseTo(Math.PI / 2);
  const slow = new Track();
  for (let s = 0; s <= 10; ++s) slow.add([0, 0.15 * s * metre], s * 1000, s * 1000);
  expect(slow.motion).toBeUndefined();
});

test("a course over the date line goes the short way", () => {
  const track = new Track();
  for (let s = 0; s <= 4; ++s) track.add([s < 2 ? 179.9999 + s * 0.00005 : -180 + (s - 2) * 0.00005, 0], s * 1000, s * 1000);
  expect(track.motion!.course).toBeCloseTo(Math.PI / 2);
  expect(track.motion!.speed).toBeLessThan(10);
});

test("a course that leads off the map near a pole is not drawn", () => {
  const track = new Track();
  for (let s = 0; s <= 2; ++s) track.add([10, 85 + s * metre], s * 1000, s * 1000);
  expect(track.motion).toBeDefined();
  expect(track.ahead(60_000).length).toBe(2);
  expect(track.ahead(3 * 3_600_000)).toEqual([]);
});

test("a history counts back from the last place, so a lost robot keeps its way", () => {
  const track = new Track();
  drive(track, [1, 50], [2, 50]);
  track.cut();
  for (const at of [10, 11, 12]) track.add([at, 50], at, at + 3);
  expect(track.history(1)).toEqual([[[11, 50], [12, 50]]]);
  expect(track.history(2)).toEqual([[[10, 50], [11, 50], [12, 50]]]);
  track.add([12, 50], 12, 20_000);
  expect(track.history(1)).toEqual([[[11, 50], [12, 50]]]);
});
