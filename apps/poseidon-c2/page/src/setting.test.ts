import { afterEach, expect, test, vi } from "vitest";
import { recall, remember } from "./setting";

afterEach(() => vi.unstubAllGlobals());

test("a browser that keeps nothing for a page breaks nothing", () => {
  const refuse = () => {
    throw new DOMException("denied", "SecurityError");
  };
  vi.stubGlobal("localStorage", { getItem: refuse, setItem: refuse });
  expect(() => remember("name", "station-1")).not.toThrow();
  expect(recall("name")).toBe("");
});
