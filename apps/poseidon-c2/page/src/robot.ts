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
  ListTypesReplySchema,
  ListTypesRequestSchema,
  MissionState,
  ReadKeysReplySchema,
  ReadKeysRequestSchema,
  StopMissionReplySchema,
  StopMissionRequestSchema,
  type Summary,
  type Value,
} from "./generated/poseidon/triton/v1/triton_pb";
import { type Heard, insist, read } from "./triton";
import type { Types } from "./value";

type Reading = { spec: KeySpec; value?: Value; writtenAt?: number };
type Fault = { at: Date; node: string; description: string };
type Mission = { libraryId: number; state: MissionState; name: string; role: string; restartNote: string };

const silentAfterMs = 3000;
const stopForMs = 30_000;
const faultsKept = 50;

export class Robot {
  summary?: Summary;
  heardAt = 0;
  restartedAt?: Date;
  name = "";
  types: Types = new Map();
  mission?: Mission;
  readings: Reading[] = [];
  faults: Fault[] = [];
  trouble = "";
  stopping: "" | "sent" | "unconfirmed" = "";

  private keys: KeySpec[] = [];
  private knownBoot?: number;
  private looking = false;

  constructor(
    readonly id: string,
    private readonly changed: () => void,
  ) {}

  get silent() {
    return Date.now() - this.heardAt > silentAfterMs;
  }

  get flies() {
    return this.summary?.state === MissionState.RUNNING || !!this.summary?.fallbackActive;
  }

  get faultsNotListed() {
    return Math.max(0, (this.summary?.faultCount ?? 0) - this.faults.length);
  }

  hear(heard: Heard) {
    this.heardAt = Date.now();
    if ("events" in heard) this.takeEvents(heard.events);
    else this.takeSummary(heard.summary);
    this.changed();
  }

  async look() {
    if (this.looking || this.silent || !this.summary) return;
    this.looking = true;
    try {
      const { boot, libraryId, state } = this.summary;
      if (boot !== this.knownBoot) await this.meet(boot);
      if (libraryId !== this.mission?.libraryId || state !== this.mission.state) {
        await this.askMission(libraryId, state);
      }
      await this.readValues();
      this.trouble = "";
    } catch (error) {
      this.trouble = error instanceof Error ? error.message : String(error);
    } finally {
      this.looking = false;
      this.changed();
    }
  }

  async stop() {
    if (this.stopping === "sent") return;
    this.stopping = "sent";
    this.changed();
    const end = Date.now() + stopForMs;
    try {
      await insist(
        this.id,
        StopMissionRequestSchema,
        StopMissionReplySchema,
        () => this.stopping === "sent" && Date.now() < end,
      );
      this.stopping = "";
    } catch {
      if (this.stopping) this.stopping = "unconfirmed";
    }
    this.changed();
  }

  private takeSummary(summary: Summary) {
    if (this.summary && this.summary.boot !== summary.boot) {
      this.restartedAt = new Date();
      this.mission = undefined;
      this.faults = [];
    }
    this.summary = summary;
    if (!this.flies) this.stopping = "";
  }

  private takeEvents({ boot, events }: ChangeEventBatch) {
    if (boot !== this.summary?.boot) return;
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

  private async askMission(libraryId: number, state: MissionState) {
    const { role, restartNote } = await read(this.id, GetMissionStateRequestSchema, GetMissionStateReplySchema);
    const tree = libraryId
      ? (await read(this.id, GetTreeRequestSchema, GetTreeReplySchema, { libraryId })).tree
      : undefined;
    this.mission = { libraryId, state, name: tree?.name ?? "", role, restartNote };
  }

  private async readValues() {
    const { values, boot } = await read(this.id, ReadKeysRequestSchema, ReadKeysReplySchema);
    if (boot !== this.knownBoot) return;
    const now = Date.now();
    this.readings = values.map(({ value, ageMs }, i) => ({
      spec: this.keys[i]!,
      value,
      writtenAt: ageMs === undefined ? undefined : now - Number(ageMs),
    }));
  }
}
