import {
  type ChangeEventBatch,
  GetIdentityReplySchema,
  GetIdentityRequestSchema,
  GetMissionStateReplySchema,
  GetMissionStateRequestSchema,
  GetTreeReplySchema,
  GetTreeRequestSchema,
  type KeySpec,
  ListKeysReplySchema,
  ListKeysRequestSchema,
  ListNodesReplySchema,
  ListNodesRequestSchema,
  ListTypesReplySchema,
  ListTypesRequestSchema,
  MissionState,
  ReadKeysReplySchema,
  ReadKeysRequestSchema,
  ResultCode,
  StopMissionReplySchema,
  StopMissionRequestSchema,
  type Summary,
  type Value,
} from "./generated/poseidon/triton/v1/triton_pb";
import { Boot } from "./boot";
import { Builder } from "./builder";
import type { Live } from "./live";
import { LookBack } from "./record";
import { type Heard, newId, read, reason, Refused, send } from "./triton";
import type { Types } from "./value";

type Reading = { spec: KeySpec; value?: Value; writtenAt?: number };

const silentAfterMs = 3000;
const stopForMs = 30_000;
const stopWaitsSeconds = 2;
const faultsKept = 50;
const onTheGround = [MissionState.IDLE, MissionState.SUCCEEDED, MissionState.FAILED, MissionState.STOPPED];

const noStatuses: Live["statuses"] = new Map();

export class Robot {
  boot = new Boot();
  heardAt?: Date;
  restartedAt?: Date;
  name = "";
  types: Types = new Map();
  readings: Reading[] = [];
  trouble = "";
  lookBack?: LookBack;
  isBuilding = false;
  stopping: "" | "sent" | "unconfirmed" | "confirmed" = "";
  confirmedAt?: Date;
  stopTrouble = "";

  readonly builder: Builder;

  private keys: KeySpec[] = [];
  private knownBoot?: number;
  private builderKnows?: Boot;
  private looking = false;
  private openStop?: Uint8Array;
  private lastHeardMs = performance.now();

  constructor(
    readonly id: string,
    private readonly changed: () => void,
  ) {
    this.builder = new Builder(id, () => new Set(this.keys.map(({ name }) => name)), changed);
  }

  get summary() {
    return this.boot.summary;
  }

  get silent() {
    return performance.now() - this.lastHeardMs > silentAfterMs;
  }

  get flies() {
    return !!this.summary && (this.summary.fallbackActive || !onTheGround.includes(this.summary.state));
  }

  get isLive() {
    return !this.lookBack && !this.isBuilding;
  }

  get stopIsOpen() {
    return this.stopping === "sent" || this.stopping === "unconfirmed";
  }

  get needsAttention() {
    return this.silent || this.stopIsOpen || !!this.summary?.fallbackActive;
  }

  get treeWasEditedSince() {
    return !this.flies && !this.boot.treeIsAsFlown;
  }

  get statuses() {
    return this.treeWasEditedSince ? noStatuses : this.boot.live.statuses;
  }

  get faultsNotListed() {
    return Math.max(0, (this.summary?.faultCount ?? 0) - this.boot.faults.length);
  }

  hear(heard: Heard) {
    this.heardAt = new Date();
    this.lastHeardMs = performance.now();
    if ("events" in heard) this.takeEvents(heard.events);
    else this.takeSummary(heard.summary);
    this.changed();
  }

  async look() {
    const { boot } = this;
    if (this.looking || this.silent || !boot.summary) return;
    this.looking = true;
    try {
      const { libraryId, state, latestSequence } = boot.summary;
      if (boot.number !== this.knownBoot) await this.meet(boot);
      await this.readValues();
      if (this.isBuilding) await this.keepBuilding(boot);
      const isKnown = libraryId === boot.mission?.libraryId && state === boot.mission.state;
      if (!isKnown || boot.live.isBehind(latestSequence)) await this.askMission(boot, libraryId, state);
      await this.readTrees(boot);
      this.trouble = "";
    } catch (error) {
      this.trouble = reason(error);
    } finally {
      this.looking = false;
      this.changed();
    }
  }

  async stop() {
    if (this.openStop) return;
    const requestId = newId();
    this.openStop = requestId;
    this.stopping = "sent";
    this.stopTrouble = "";
    this.changed();
    const end = performance.now() + stopForMs;
    while (this.openStop === requestId) {
      const trouble = await send(
        this.id,
        StopMissionRequestSchema,
        StopMissionReplySchema,
        {},
        requestId,
        stopWaitsSeconds,
      ).then(() => "", reason);
      if (this.openStop !== requestId) return;
      this.stopTrouble = trouble;
      if (!trouble) this.endStop("confirmed");
      else if (performance.now() > end) this.endStop("unconfirmed");
      this.changed();
      if (this.openStop) await new Promise((resume) => setTimeout(resume, 200));
    }
  }

  readonly lookBackAtFailure = () => {
    this.backToNow();
    this.lookBack = new LookBack(this.id, this.changed);
    this.changed();
    return this.lookBack.ask();
  };

  readonly backToNow = () => {
    this.lookBack?.leave();
    this.lookBack = undefined;
    this.isBuilding = false;
    this.changed();
  };

  readonly build = () => {
    this.backToNow();
    this.isBuilding = true;
    this.builderKnows = undefined;
    return this.look();
  };

  private endStop(stopping: "" | "unconfirmed" | "confirmed") {
    this.stopping = stopping;
    this.openStop = undefined;
    if (stopping === "confirmed") this.confirmedAt = new Date();
  }

  private enter(number: number) {
    if (number === this.boot.number) return;
    if (this.boot.number !== undefined) this.restartedAt = new Date();
    this.boot = new Boot(number);
  }

  private takeSummary(summary: Summary) {
    this.enter(summary.boot);
    const flew = this.flies;
    this.boot.summary = summary;
    if (!this.flies && this.stopIsOpen) this.endStop("confirmed");
    if (this.flies && !flew && this.stopping === "confirmed") this.endStop("");
  }

  private takeEvents(batch: ChangeEventBatch) {
    const { boot, events } = batch;
    this.enter(boot);
    this.boot.live.hear(batch);
    const faults = events.flatMap(({ event }) =>
      event.case === "fault" ? [{ at: new Date(), ...event.value }] : [],
    );
    this.boot.faults = [...faults.reverse(), ...this.boot.faults].slice(0, faultsKept);
  }

  private async meet(boot: Boot) {
    this.name = (await read(this.id, GetIdentityRequestSchema, GetIdentityReplySchema)).participantName;
    const { types } = await read(this.id, ListTypesRequestSchema, ListTypesReplySchema);
    this.types = new Map(types.map((type) => [type.name, type]));
    this.keys = (await read(this.id, ListKeysRequestSchema, ListKeysReplySchema)).keys;
    this.knownBoot = boot.number;
  }

  private async keepBuilding(boot: Boot) {
    if (boot !== this.builderKnows) this.builder.learn(await this.readNodes());
    this.builderKnows = boot;
    await this.builder.askAgain();
  }

  private async readNodes() {
    const { nodes } = await read(this.id, ListNodesRequestSchema, ListNodesReplySchema);
    return new Map(nodes.map((node) => [node.type, node]));
  }

  private async askMission(boot: Boot, libraryId: number, state: MissionState) {
    const reply = await read(this.id, GetMissionStateRequestSchema, GetMissionStateReplySchema);
    boot.mission = { libraryId, state, role: reply.role, restartNote: reply.restartNote };
    boot.live.catchUp(reply);
  }

  private async readTrees(boot: Boot) {
    const { libraryId, isFallback } = boot.live;
    const wanted = boot.treeWanted;
    const missionFlies = !isFallback && boot.summary?.state === MissionState.RUNNING;
    if (!wanted || (wanted === boot.treeRead && (boot.hasMissionTree || !missionFlies))) return;
    boot.manifests = await this.readNodes();
    if (isFallback && !boot.fallbackTree) boot.fallbackTree = await this.readTree({ fallback: true });
    if (libraryId && !boot.hasMissionTree) boot.missionTree = await this.readTree({ libraryId });
    boot.treeRead = wanted;
  }

  private async readTree(which: { libraryId: number } | { fallback: true }) {
    try {
      return (await read(this.id, GetTreeRequestSchema, GetTreeReplySchema, which)).tree;
    } catch (error) {
      if (error instanceof Refused && error.code === ResultCode.NOT_FOUND) return undefined;
      throw error;
    }
  }

  private async readValues() {
    const { values, boot } = await read(this.id, ReadKeysRequestSchema, ReadKeysReplySchema);
    if (boot !== this.knownBoot) return;
    const now = performance.now();
    const sent = new Map(values.map((one) => [one.key, one]));
    this.readings = this.keys.map((spec) => {
      const { value, ageMs } = sent.get(spec.name) ?? {};
      return { spec, value, writtenAt: ageMs === undefined ? undefined : now - Number(ageMs) };
    });
  }
}
