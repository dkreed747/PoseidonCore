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
  SetControlReplySchema,
  SetControlRequestSchema,
  StopMissionReplySchema,
  StopMissionRequestSchema,
  type Summary,
  type Value,
} from "./generated/poseidon/triton/v1/triton_pb";
import { Boot } from "./boot";
import { Builder } from "./builder";
import { FlightEdit } from "./flight-edit";
import type { Live } from "./live";
import { LookBack } from "./record";
import { remember } from "./setting";
import { oldAfterMs, Track } from "./track";
import { ask, type Heard, me, newId, reason, Refused, send } from "./triton";
import { whileSame } from "./trouble";
import { headingKeyIn, placeKeyIn, toHeading, toPlace, type Types } from "./value";

type Reading = { spec: KeySpec; value?: Value; writtenAt?: number };

const silentAfterMs = 3000;
const stopForMs = 30_000;
const stopWaitsSeconds = 2;
const faultsKept = 50;
const nameLength = 40;
const onTheGround = [MissionState.IDLE, MissionState.SUCCEEDED, MissionState.FAILED, MissionState.STOPPED];

const noStatuses: Live["statuses"] = new Map();

export class Robot {
  boot = new Boot();
  heardAt?: Date;
  restartedAt?: Date;
  name = "";
  types: Types = new Map();
  readings: Reading[] = [];
  readonly track = new Track();
  trouble = "";
  lookBack?: LookBack;
  isBuilding = false;
  isEditing = false;
  stopping: "" | "sent" | "unconfirmed" | "confirmed" = "";
  confirmedAt?: Date;
  stopTrouble = "";
  isChangingControl = false;

  readonly builder: Builder;
  readonly flightEdit: FlightEdit;

  private keys: KeySpec[] = [];
  private placeKey?: KeySpec;
  private headingKey?: KeySpec;
  private knownBoot?: number;
  private builderKnows?: Boot;
  private controlSaid = () => "";
  private looking = false;
  private stops = 0;
  private openStop?: Uint8Array;
  private lastHeardMs = performance.now();

  constructor(
    readonly id: string,
    private readonly changed: () => void,
  ) {
    this.builder = new Builder(id, () => this.around, changed);
    this.flightEdit = new FlightEdit(id, () => this.around, changed);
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

  get missionFlies() {
    return this.summary?.state === MissionState.RUNNING;
  }

  get canEdit() {
    return this.missionFlies && this.boot.hasMissionTree && !this.isEditing;
  }

  get isLive() {
    return !this.lookBack && !this.isBuilding && !this.isEditing;
  }

  get stopIsOpen() {
    return this.stopping === "sent" || this.stopping === "unconfirmed";
  }

  get controlTrouble() {
    return this.controlSaid();
  }

  private get control() {
    return `${this.boot.number} ${this.summary?.holder} ${this.summary?.lease}`;
  }

  private get around() {
    const { state, libraryId, fallbackActive } = this.summary ?? {};
    return {
      keys: new Set(this.keys.map(({ name }) => name)),
      control: this.control,
      mission: `${this.boot.number} ${state} ${libraryId} ${fallbackActive}`,
      stops: this.stops,
      isStopping: this.stopping === "sent",
      isFlying: this.missionFlies,
      tree: this.missionFlies && this.boot.hasMissionTree ? this.boot.missionTree : undefined,
      types: this.types,
      running: Number(this.summary?.activeNode.split("/")[0]),
      boot: this.boot.number,
      heardAt: this.heardAt,
    };
  }

  get isMine() {
    return !!me.name && this.summary?.holder === me.name;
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

  get heading() {
    const { value, writtenAt } = this.readings.find(({ spec }) => spec === this.headingKey) ?? {};
    const isOld = writtenAt === undefined || performance.now() - writtenAt > oldAfterMs;
    return isOld ? undefined : toHeading(value);
  }

  get faultsNotListed() {
    return Math.max(0, (this.summary?.faultCount ?? 0) - this.boot.faults.length);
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
      if (this.isEditing) await this.keepEditing(boot);
      this.trouble = "";
    } catch (error) {
      this.trouble = reason(error);
    } finally {
      this.looking = false;
      this.changed();
    }
  }

  async stop() {
    this.stops++;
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
    this.isEditing = false;
    this.changed();
  };

  readonly build = () => {
    this.backToNow();
    this.isBuilding = true;
    this.builderKnows = undefined;
    return this.look();
  };

  readonly edit = async () => {
    this.backToNow();
    this.isEditing = true;
    this.flightEdit.learn(this.boot.manifests);
    if (this.flightEdit.changes.length) this.flightEdit.follow();
    else await this.flightEdit.open();
  };

  readonly startBuilt = async () => {
    if (await this.builder.start()) this.backToNow();
  };

  async takeControl(name: string) {
    if (!(await this.giveControlTo(name, name))) return;
    me.name = name;
    remember("name", name);
    this.changed();
  }

  readonly giveUpControl = () => this.giveControlTo("", me.name);

  private async giveControlTo(holder: string, principal: string) {
    if (this.isChangingControl) return false;
    this.isChangingControl = true;
    this.changed();
    const about = () => [this.control];
    const before = about();
    const trouble = await ask(this.id, SetControlRequestSchema, SetControlReplySchema, { holder }, principal).then(
      () => "",
      reason,
    );
    this.isChangingControl = false;
    this.controlSaid = whileSame(trouble, about, before);
    this.changed();
    return !trouble;
  }

  private endStop(stopping: "" | "unconfirmed" | "confirmed") {
    this.stopping = stopping;
    this.openStop = undefined;
    if (stopping === "confirmed") this.confirmedAt = new Date();
  }

  private enter(number: number) {
    if (number === this.boot.number) return;
    if (this.boot.number !== undefined) {
      this.restartedAt = new Date();
      this.builder.restarted();
    }
    this.boot = new Boot(number);
    this.track.cut();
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
    const { participantName } = await ask(this.id, GetIdentityRequestSchema, GetIdentityReplySchema);
    this.name = participantName.length > nameLength ? `${participantName.slice(0, nameLength)}…` : participantName;
    const { types } = await ask(this.id, ListTypesRequestSchema, ListTypesReplySchema);
    this.types = new Map(types.map((type) => [type.name, type]));
    this.keys = (await ask(this.id, ListKeysRequestSchema, ListKeysReplySchema)).keys;
    this.placeKey = placeKeyIn(this.keys, this.types);
    this.headingKey = headingKeyIn(this.keys);
    this.knownBoot = boot.number;
  }

  private async keepBuilding(boot: Boot) {
    if (boot !== this.builderKnows) this.builder.learn(await this.readNodes());
    this.builderKnows = boot;
    await this.builder.askAgain();
  }

  private async keepEditing({ manifests }: Boot) {
    if (manifests.size && manifests !== this.flightEdit.manifests) this.flightEdit.learn(manifests);
    await this.flightEdit.askAgain();
    this.flightEdit.follow();
  }

  private async readNodes() {
    const { nodes } = await ask(this.id, ListNodesRequestSchema, ListNodesReplySchema);
    return new Map(nodes.map((node) => [node.type, node]));
  }

  private async askMission(boot: Boot, libraryId: number, state: MissionState) {
    const reply = await ask(this.id, GetMissionStateRequestSchema, GetMissionStateReplySchema);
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
      return (await ask(this.id, GetTreeRequestSchema, GetTreeReplySchema, which)).tree;
    } catch (error) {
      if (error instanceof Refused && error.code === ResultCode.NOT_FOUND) return undefined;
      throw error;
    }
  }

  private async readValues() {
    const { values, boot } = await ask(this.id, ReadKeysRequestSchema, ReadKeysReplySchema).catch((error) => {
      this.track.cut();
      throw error;
    });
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
