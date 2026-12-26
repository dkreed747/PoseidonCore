import { expect, test } from "vitest";
import { courseLine, courseMs, headingLine, historyLine, historyMs, linesOff } from "./map-settings";

test("a line is as long as its choice says", () => {
  const lengths = <Choice extends string>(setting: { choices: readonly Choice[]; set: (choice: Choice) => void }, ms: () => number) =>
    setting.choices.map((choice) => {
      setting.set(choice);
      return [choice, ms()];
    });
  expect(lengths(historyLine, historyMs)).toEqual([["off", 0], ["5 min", 300_000], ["30 min", 1_800_000], ["all", Infinity]]);
  expect(lengths(courseLine, courseMs)).toEqual([["off", 0], ["30 s", 30_000], ["1 min", 60_000], ["5 min", 300_000]]);
});

test("the map says which lines are off", () => {
  historyLine.set("5 min");
  headingLine.set("on");
  courseLine.set("1 min");
  expect(linesOff()).toBe("");
  courseLine.set("off");
  expect(linesOff()).toBe("The course lines are off. ");
  historyLine.set("off");
  headingLine.set("off");
  expect(linesOff()).toBe("The history, heading and course lines are off. ");
});
