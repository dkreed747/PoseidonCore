import { afterEach, expect, test, vi } from "vitest";
import { recall, remember, Setting } from "./setting";

afterEach(() => vi.unstubAllGlobals());

const keep = (kept: Record<string, string>) =>
  vi.stubGlobal("localStorage", {
    getItem: (name: string) => kept[name] ?? null,
    setItem: (name: string, value: string) => void (kept[name] = value),
  });
const side = () => new Setting("side", ["left", "right"], "left");

test("a choice outlives a reload, and whoever follows it hears of it", () => {
  keep({});
  const first = side();
  const heard = vi.fn();
  first.follow(heard);
  first.set("right");
  expect(heard).toHaveBeenCalledOnce();
  expect(side().get()).toBe("right");
});

test("a kept word that is no choice is left alone", () => {
  keep({ side: "up" });
  expect(side().get()).toBe("left");
});

test("a browser that keeps nothing for a page breaks nothing", () => {
  const refuse = () => {
    throw new DOMException("denied", "SecurityError");
  };
  vi.stubGlobal("localStorage", { getItem: refuse, setItem: refuse });
  expect(() => remember("name", "station-1")).not.toThrow();
  expect(recall("name")).toBe("");
  const here = side();
  here.set("right");
  expect(here.get()).toBe("right");
});
