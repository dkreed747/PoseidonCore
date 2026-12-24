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
import { Track } from "./track";
import { type Heard, newId, read, send } from "./triton";
import { placeKeyIn, toPlace, type Types } from "./value";

type Reading = { spec: KeySpec; value?: Value; writtenAt?: number };
type Fault = { at: Date; node: string; description: string };
type Mission = { libraryId: number; state: MissionState; name: string; role: string; restartNote: string };

const silentAfterMs = 3000;
const stopForMs = 30_000;
const stopWaitsSeconds = 2;
const faultsKept = 50;
const nameLength = 40;
const onTheGround = [MissionState.IDLE, MissionState.SUCCEEDED, MissionState.FAILED, MissionState.STOPPED];

const reason = (error: unknown) => (error instanceof Error ? error.message : String(error));

export class Robot {
  summary?: Summary;
  heardAt?: Date;
  restartedAt?: Date;
  name = "";
  types: Types = new Map();
  mission?: Mission;
  readings: Reading[] = [];
  readonly track = new Track();
  faults: Fault[] = [];
  trouble = "";
  stopping: "" | "sent" | "unconfirmed" | "confirmed" = "";
  confirmedAt?: Date;
  stopTrouble = "";

  private keys: KeySpec[] = [];
  private placeKey?: KeySpec;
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

  get faultsNotListed() {
    return Math.max(0, (this.summary?.faultCount ?? 0) - this.faults.length);
  }

  hear(heard: Heard) {
    if (this.silent) this.track.cut();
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
      const { boot, libraryId, state } = this.summary;
      if (boot !== this.knownBoot) await this.meet(boot);
      if (libraryId !== this.mission?.libraryId || state !== this.mission.state) {
        await this.askMission(libraryId, state);
      }
      await this.readValues();
      this.trouble = "";
    } catch (error) {
      this.trouble = reason(error);
      this.track.cut();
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
    this.track.cut();
    this.summary = undefined;
    this.mission = undefined;
    this.faults = [];
  }

  private takeSummary(summary: Summary) {
    this.enter(summary.boot);
    const flew = this.flies;
    this.summary = summary;
    if (!this.flies && this.stopIsOpen) this.endStop("confirmed");
    if (this.flies && !flew && this.stopping === "confirmed") this.endStop("");
  }

  private takeEvents({ boot, events }: ChangeEventBatch) {
    this.enter(boot);
    const faults = events.flatMap(({ event }) =>
      event.case === "fault" ? [{ at: new Date(), ...event.value }] : [],
    );
    this.faults = [...faults.reverse(), ...this.faults].slice(0, faultsKept);
  }

  private async meet(boot: number) {
    const { participantName } = await read(this.id, GetIdentityRequestSchema, GetIdentityReplySchema);
    this.name = participantName.length > nameLength ? `${participantName.slice(0, nameLength)}…` : participantName;
    const { types } = await read(this.id, ListTypesRequestSchema, ListTypesReplySchema);
    this.types = new Map(types.map((type) => [type.name, type]));
    this.keys = (await read(this.id, ListKeysRequestSchema, ListKeysReplySchema)).keys;
    this.placeKey = placeKeyIn(this.keys, this.types);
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
    const now = performance.now();
    const sent = new Map(values.map((one) => [one.key, one]));
    this.readings = this.keys.map((spec) => {
      const { value, ageMs } = sent.get(spec.name) ?? {};
      return { spec, value, writtenAt: ageMs === undefined ? undefined : now - Number(ageMs) };
    });
    this.followPlace();
  }

  private followPlace() {
    const reading = this.readings.find(({ spec }) => spec === this.placeKey);
    const place = reading && toPlace(reading.value, reading.spec.type, this.types);
    if (place) this.track.add(place, reading.writtenAt ?? performance.now(), performance.now());
    else this.track.cut();
  }
}
