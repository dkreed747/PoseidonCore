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
  StopMissionReplySchema,
  StopMissionRequestSchema,
  type Summary,
  type TreeDefinition,
  type Value,
} from "./generated/poseidon/triton/v1/triton_pb";
import { Live } from "./live";
import type { Manifests } from "./tree";
import { type Heard, newId, read, send } from "./triton";
import type { Types } from "./value";

type Reading = { spec: KeySpec; value?: Value; writtenAt?: number };
type Fault = { at: Date; node: string; description: string };
type Mission = { libraryId: number; state: MissionState; role: string; restartNote: string };

const silentAfterMs = 3000;
const stopForMs = 30_000;
const stopWaitsSeconds = 2;
const faultsKept = 50;
const onTheGround = [MissionState.IDLE, MissionState.SUCCEEDED, MissionState.FAILED, MissionState.STOPPED];

const reason = (error: unknown) => (error instanceof Error ? error.message : String(error));

export class Robot {
  summary?: Summary;
  heardAt?: Date;
  restartedAt?: Date;
  name = "";
  types: Types = new Map();
  mission?: Mission;
  missionTree?: TreeDefinition;
  live = new Live();
  manifests: Manifests = new Map();
  readings: Reading[] = [];
  faults: Fault[] = [];
  trouble = "";
  stopping: "" | "sent" | "unconfirmed" | "confirmed" = "";
  confirmedAt?: Date;
  stopTrouble = "";

  private fallbackTree?: TreeDefinition;
  private keys: KeySpec[] = [];
  private treeRead = "";
  private knownBoot?: number;
  private looking = false;
  private openStop?: Uint8Array;
  private boot?: number;
  private lastHeardMs = performance.now();

  constructor(
    readonly id: string,
    private readonly changed: () => void,
  ) {}

  get silent() {
    return performance.now() - this.lastHeardMs > silentAfterMs;
  }

  get flies() {
    return !!this.summary && (this.summary.fallbackActive || !onTheGround.includes(this.summary.state));
  }

  get stopIsOpen() {
    return this.stopping === "sent" || this.stopping === "unconfirmed";
  }

  get tree() {
    if (this.live.isFallback) return this.fallbackTree;
    return this.missionTree?.libraryId === this.live.libraryId ? this.missionTree : undefined;
  }

  get faultsNotListed() {
    return Math.max(0, (this.summary?.faultCount ?? 0) - this.faults.length);
  }

  hear(heard: Heard) {
    this.heardAt = new Date();
    this.lastHeardMs = performance.now();
    if ("events" in heard) this.takeEvents(heard.events);
    else this.takeSummary(heard.summary);
    this.changed();
  }

  async look() {
    if (this.looking || this.silent || !this.summary) return;
    this.looking = true;
    try {
      const { boot, libraryId, state, latestSequence } = this.summary;
      if (boot !== this.knownBoot) await this.meet(boot);
      const isKnown = libraryId === this.mission?.libraryId && state === this.mission.state;
      if (!isKnown || this.live.isBehind(latestSequence)) await this.askMission(boot, libraryId, state);
      await this.readValues();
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

  private endStop(stopping: "" | "unconfirmed" | "confirmed") {
    this.stopping = stopping;
    this.openStop = undefined;
    if (stopping === "confirmed") this.confirmedAt = new Date();
  }

  private enter(boot: number) {
    if (boot === this.boot) return;
    if (this.boot !== undefined) this.restartedAt = new Date();
    this.boot = boot;
    this.summary = undefined;
    this.mission = undefined;
    this.missionTree = undefined;
    this.fallbackTree = undefined;
    this.treeRead = "";
    this.live = new Live();
    this.faults = [];
  }

  private takeSummary(summary: Summary) {
    this.enter(summary.boot);
    const flew = this.flies;
    this.summary = summary;
    if (!this.flies && this.stopIsOpen) this.endStop("confirmed");
    if (this.flies && !flew && this.stopping === "confirmed") this.endStop("");
  }

  private takeEvents(batch: ChangeEventBatch) {
    const { boot, events } = batch;
    this.enter(boot);
    this.live.hear(batch);
    const faults = events.flatMap(({ event }) =>
      event.case === "fault" ? [{ at: new Date(), ...event.value }] : [],
    );
    this.faults = [...faults.reverse(), ...this.faults].slice(0, faultsKept);
  }

  private async meet(boot: number) {
    this.name = (await read(this.id, GetIdentityRequestSchema, GetIdentityReplySchema)).participantName;
    const { types } = await read(this.id, ListTypesRequestSchema, ListTypesReplySchema);
    this.types = new Map(types.map((type) => [type.name, type]));
    this.keys = (await read(this.id, ListKeysRequestSchema, ListKeysReplySchema)).keys;
    this.knownBoot = boot;
  }

  private async askMission(boot: number, libraryId: number, state: MissionState) {
    const reply = await read(this.id, GetMissionStateRequestSchema, GetMissionStateReplySchema);
    if (reply.summary?.boot !== boot || boot !== this.boot) return;
    this.mission = { libraryId, state, role: reply.role, restartNote: reply.restartNote };
    this.live.catchUp(reply);
  }

  private async readTrees(boot: number) {
    const { libraryId, revision, isFallback } = this.live;
    const wanted = `${libraryId} ${revision}`;
    const missesMission = libraryId !== 0 && wanted !== this.treeRead;
    const missesFallback = isFallback && !this.fallbackTree;
    if (!missesMission && !missesFallback) return;
    const { nodes } = await read(this.id, ListNodesRequestSchema, ListNodesReplySchema);
    const mission = missesMission ? await this.readTree({ libraryId }) : this.missionTree;
    const fallback = missesFallback ? await this.readTree({ fallback: true }) : this.fallbackTree;
    if (boot !== this.boot) return;
    this.manifests = new Map(nodes.map((node) => [node.type, node]));
    this.missionTree = mission;
    this.fallbackTree = fallback;
    this.treeRead = wanted;
  }

  private async readTree(which: { libraryId: number } | { fallback: true }) {
    return (await read(this.id, GetTreeRequestSchema, GetTreeReplySchema, which)).tree;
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
