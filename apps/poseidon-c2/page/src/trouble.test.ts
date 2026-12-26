import { expect, test } from "vitest";
import { whileSame } from "./trouble";

test("a refusal shows only while what it was about is the same", () => {
  let holder = "station-1";
  const trouble = whileSame("station-1 holds control", () => ["the draft", holder]);
  expect(trouble()).toBe("station-1 holds control");
  holder = "";
  expect(trouble()).toBe("");
});
