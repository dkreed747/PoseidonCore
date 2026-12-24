import { expect, test } from "vitest";
import { type Place, Track } from "./track";

const drive = (track: Track, ...places: Place[]) => places.forEach((place, i) => track.add(place, i));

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

test("a track over the date line does not go round the Earth", () => {
  const track = new Track();
  drive(track, [179.9, 10], [-179.9, 10], [179.8, 10]);
  expect(track.legs[0]!.map(([longitude]) => +longitude.toFixed(1))).toEqual([179.9, 180.1, 179.8]);
  expect(track.place).toEqual([179.8, 10]);
});

test("a long track keeps its start and its end, with fewer points between them", () => {
  const track = new Track();
  for (let i = 0; i <= 100_000; ++i) track.add([i / 1000, 50], i);
  const [leg] = track.legs;
  expect(track.points).toBe(leg!.length);
  expect(leg!.length).toBeLessThanOrEqual(7200);
  expect(leg![0]).toEqual([0, 50]);
  expect(leg!.at(-1)).toEqual([100, 50]);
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
