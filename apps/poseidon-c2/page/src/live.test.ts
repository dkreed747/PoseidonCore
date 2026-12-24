import { create, type MessageInitShape } from "@bufbuild/protobuf";
import { beforeEach, expect, test } from "vitest";
import {
  ChangeEventBatchSchema,
  type ChangeEventSchema,
  GetMissionStateReplySchema,
  MissionCause,
  MissionState,
  NodeStatus,
} from "./generated/poseidon/triton/v1/triton_pb";
import { Live } from "./live";

type Event = MessageInitShape<typeof ChangeEventSchema>;

const { IDLE, RUNNING, SUCCESS, FAILURE } = NodeStatus;
const node = (path: string, status: NodeStatus): Event => ({
  event: { case: "nodeStatus", value: { node: path, status } },
});
const mission = (cause: MissionCause, state = MissionState.RUNNING, revision = 1): Event => ({
  event: { case: "mission", value: { cause, state, libraryId: 4, revision } },
});
const hear = (firstSequence: bigint, ...events: Event[]) =>
  live.hear(create(ChangeEventBatchSchema, { firstSequence, events }));
const catchUp = (latestSequence: bigint, nodes: [string, NodeStatus][], nodesOfFallback = false) =>
  live.catchUp(
    create(GetMissionStateReplySchema, {
      summary: { latestSequence, libraryId: 4, revision: 1 },
      nodes: nodes.map(([path, status]) => ({ node: path, status })),
      nodesOfFallback,
    }),
  );
const statuses = () => Object.fromEntries(live.statuses);

let live: Live;
beforeEach(() => {
  live = new Live();
  catchUp(10n, [["1", RUNNING]]);
});

test("a status follows the events", () => {
  hear(11n, node("2", RUNNING), node("3", FAILURE));
  hear(13n, node("2", SUCCESS));
  expect(statuses()).toEqual({ 1: RUNNING, 2: SUCCESS, 3: FAILURE });
  expect(live.isBehind(13n)).toBe(false);
});

test("after a lost batch nothing newer is taken until the state is read, and then all of it", () => {
  hear(13n, node("2", SUCCESS));
  expect(live.isBehind(10n)).toBe(true);
  expect(statuses()).toEqual({ 1: RUNNING });
  catchUp(12n, [["1", RUNNING], ["2", RUNNING]]);
  expect(statuses()).toEqual({ 1: RUNNING, 2: SUCCESS });
  expect(live.isBehind(13n)).toBe(false);
});

test("a summary ahead of the last event shows a loss", () => {
  expect(live.isBehind(10n)).toBe(false);
  expect(live.isBehind(11n)).toBe(true);
});

test("events that the state already has are not taken twice", () => {
  hear(12n, node("2", RUNNING), node("2", SUCCESS), node("2", IDLE));
  catchUp(13n, [["2", SUCCESS]]);
  expect(statuses()).toEqual({ 2: IDLE });
  hear(13n, node("2", SUCCESS), node("2", IDLE));
  expect(statuses()).toEqual({ 2: IDLE });
});

test("a state that is older than the events does not turn them back", () => {
  hear(11n, node("1", SUCCESS));
  catchUp(10n, [["1", RUNNING]]);
  expect(statuses()).toEqual({ 1: SUCCESS });
});

test.each([MissionCause.COMMAND, MissionCause.RESTART, MissionCause.FALLBACK])(
  "a new tree starts without the statuses of the last: cause %i",
  (cause) => {
    hear(11n, mission(cause, cause === MissionCause.FALLBACK ? MissionState.FAILED : undefined), node("7", RUNNING));
    expect(statuses()).toEqual({ 7: RUNNING });
    expect(live.isFallback).toBe(cause === MissionCause.FALLBACK);
  },
);

test("an edit and an end keep the statuses, and a stop does not make the fallback tree the mission", () => {
  hear(11n, mission(MissionCause.EDITED, MissionState.RUNNING, 2));
  expect(live.revision).toBe(2);
  hear(12n, mission(MissionCause.FALLBACK, MissionState.FAILED), node("7", RUNNING));
  hear(14n, mission(MissionCause.COMMAND, MissionState.STOPPED));
  expect(statuses()).toEqual({ 7: RUNNING });
  expect(live.isFallback).toBe(true);
});

test("the newest 200 batches wait for the state, and one that was let go shows as a loss", () => {
  for (let sequence = 12n; sequence <= 212n; ++sequence) hear(sequence, node("1", RUNNING));
  catchUp(11n, []);
  expect(live.isBehind(212n)).toBe(true);
  catchUp(12n, []);
  expect(live.isBehind(212n)).toBe(false);
});
