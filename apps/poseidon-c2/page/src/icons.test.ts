import { expect, test } from "vitest";
import { iconOf } from "./icons";

test("a composite has its own icon, and any other node that of its kind, whatever a plugin calls it", () => {
  expect(iconOf("Sequence", "composite")).toBe("Sequence");
  expect(iconOf("Sequence", "action")).toBe("action");
  expect(iconOf("moon", "condition")).toBe("condition");
  expect(iconOf("constructor", "kind 9")).toBe("action");
});
