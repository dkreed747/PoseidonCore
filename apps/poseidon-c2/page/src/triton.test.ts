import { afterEach, beforeEach, expect, test, vi } from "vitest";
import { listen } from "./triton";

class Source {
  static readonly CLOSED = 2;
  static made: Source[] = [];
  readyState = 0;
  onopen = () => {};
  onerror = () => {};
  onmessage = (_: { data: string }) => {};
  constructor() {
    Source.made.push(this);
  }
  close() {
    this.readyState = Source.CLOSED;
  }
}
const connected = vi.fn();
const hear = vi.fn();

beforeEach(() => {
  vi.useFakeTimers();
  vi.stubGlobal("EventSource", Source);
  Source.made = [];
  vi.clearAllMocks();
});
afterEach(() => vi.useRealTimers());

test("a summary is handed on with the robot that sent it", () => {
  listen(hear, connected);
  Source.made[0]!.onmessage({ data: "poseidon/5b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50/v1/status/summary 0807" });
  expect(hear).toHaveBeenCalledWith("5b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50", { summary: expect.objectContaining({ boot: 7 }) });
});

test.each(["..\\poseidon\\5b0c7a2e-91d3-4f6a-8e24-3c1d9f7b6a50", "some-id", ""])(
  "a robot whose ID is no UUID is not listed: %s",
  (id) => {
    listen(hear, connected);
    Source.made[0]!.onmessage({ data: `poseidon/${id}/v1/status/summary 0807` });
    expect(hear).not.toHaveBeenCalled();
  },
);

test("a stream that the station refuses is asked for again, until the page closes it", () => {
  const close = listen(hear, connected);
  Source.made[0]!.close();
  Source.made[0]!.onerror();
  expect(connected).toHaveBeenLastCalledWith(false);
  vi.advanceTimersByTime(1000);
  expect(Source.made).toHaveLength(2);
  Source.made[1]!.onopen();
  expect(connected).toHaveBeenLastCalledWith(true);
  Source.made[1]!.close();
  Source.made[1]!.onerror();
  close();
  vi.advanceTimersByTime(5000);
  expect(Source.made).toHaveLength(2);
});
