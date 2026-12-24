import {
  GetFailureReplySchema,
  type GetFailureReply,
  GetFailureRequestSchema,
  type KeySpec,
  ListNodesReplySchema,
  ListNodesRequestSchema,
  type NodeDefinition,
  NodeKind,
  NodeStatus,
  PortDirection,
  type RecordedChange,
  type RecordedTick,
  type Value,
} from "./generated/poseidon/triton/v1/triton_pb";
import { inTurn, newId, read, readWaitsSeconds, reason, send } from "./triton";
import { age, bareName, type Manifests, portsText, statusWord, toText, type Types } from "./value";

const ticksAskedFirst = 10;
const timesAsMany = 4;

export class LookBack {
  record?: GetFailureReply;
  manifests: Manifests = new Map();
  isAsking = true;
  trouble = "";
  ticksBeforeLast = 0;
  private isLeft = false;

  constructor(
    private readonly robot: string,
    private readonly changed: () => void,
  ) {}

  async ask() {
    try {
      const { nodes } = await read(this.robot, ListNodesRequestSchema, ListNodesReplySchema);
      this.manifests = new Map(nodes.map((node) => [node.type, node]));
      for (let lastTicks = ticksAskedFirst; !this.isLeft; lastTicks *= timesAsMany) {
        const { record, seconds } = await this.askFor(lastTicks);
        if (this.record && this.record.failedAtNs !== record.failedAtNs) throw new Error("another mission has failed since");
        this.record = record;
        this.changed();
        if (record.ticks.length < lastTicks) break;
        if (seconds * timesAsMany > readWaitsSeconds) throw new Error("the link is too slow for more");
      }
    } catch (error) {
      this.trouble = reason(error);
    } finally {
      this.isAsking = false;
      this.changed();
    }
  }

  leave() {
    this.isLeft = true;
  }

  readonly goTo = (ticksBeforeLast: number) => {
    this.ticksBeforeLast = ticksBeforeLast;
    this.changed();
  };

  private askFor(lastTicks: number) {
    return inTurn(async () => {
      const began = performance.now();
      const record = await send(
        this.robot,
        GetFailureRequestSchema,
        GetFailureReplySchema,
        { lastTicks },
        newId(),
        readWaitsSeconds,
      );
      return { record, seconds: (performance.now() - began) / 1000 };
    });
  }
}

type Told = { value?: Value; ageAtFailureMs?: number };
type Happening = { path: string; name: string; what: string; ports: string };
export type Moment = ReturnType<typeof momentAt>;

const depthFirst = (node: NodeDefinition): NodeDefinition[] => [node, ...node.children.flatMap(depthFirst)];

export function nodeThatFailed(root: NodeDefinition, hasFailed: (path: string) => boolean) {
  let lowest: NodeDefinition | undefined;
  for (let next = [root].find(({ path }) => hasFailed(path)); next; ) {
    lowest = next;
    next = lowest.children.findLast(({ path }) => hasFailed(path));
  }
  return lowest;
}

export const ticksWithAChange = ({ ticks }: GetFailureReply) =>
  ticks.flatMap(({ root, changes }, i) =>
    i === 0 || root || changes.some(({ change }) => change.case !== "value") ? [i] : [],
  );

class Replay {
  readonly told = new Map<string, Told>();
  readonly statuses = new Map<string, NodeStatus>();
  readonly names = new Map<string, string>();
  root?: NodeDefinition;
  nodes = new Map<string, NodeDefinition>();
  private visited: Uint8Array = new Uint8Array();
  private beforeFailureMs = 0n;

  begin({ root, visited, beforeFailureMs }: RecordedTick) {
    this.beforeFailureMs = beforeFailureMs;
    if (root) {
      this.root = root;
      this.nodes = new Map(depthFirst(root).map((node) => [node.path, node]));
      for (const { path, type } of this.nodes.values()) this.names.set(path, bareName(type));
    }
    this.visited = visited ?? this.visited;
  }

  reached(): ReadonlySet<string> {
    return new Set([...this.nodes.keys()].filter((_, i) => ((this.visited[i >> 3] ?? 0) >> (i & 7)) & 1));
  }

  take({ change }: RecordedChange) {
    if (change.case === "node") this.statuses.set(change.value.node, change.value.status);
    if (change.case !== "value") return;
    const { key, value, ageMs } = change.value;
    const ageAtFailureMs = ageMs === undefined ? undefined : Number(ageMs + this.beforeFailureMs);
    this.told.set(key, { value, ageAtFailureMs });
  }

  readings(specs: KeySpec[]) {
    return specs
      .filter(({ name }) => this.told.has(name))
      .sort((a, b) => a.name.localeCompare(b.name))
      .map((spec) => {
        const { value, ageAtFailureMs } = this.told.get(spec.name)!;
        const ageMs =
          ageAtFailureMs === undefined ? undefined : Math.max(0, ageAtFailureMs - Number(this.beforeFailureMs));
        return { spec, value, ageMs };
      });
  }
}

export function momentAt({ ticks, keys }: GetFailureReply, index: number, manifests: Manifests, types: Types) {
  const replay = new Replay();
  for (const tick of ticks.slice(0, index)) {
    replay.begin(tick);
    for (const change of tick.changes) replay.take(change);
  }
  const specs = new Map(keys.map((spec) => [spec.name, spec]));

  function heldBy(node: NodeDefinition) {
    const manifest = manifests.get(bareName(node.type));
    if (manifest?.kind === NodeKind.COMPOSITE) return "";
    const outputs = new Set(
      manifest?.ports.filter(({ direction }) => direction === PortDirection.OUTPUT).map(({ name }) => name),
    );
    const written = new Set(node.ports.flatMap(({ port, to }) => (outputs.has(port) ? [to.value] : [])));
    return portsText(node, manifests, types, (key, port) => {
      if (written.has(key) && !outputs.has(port)) return `not known, the node writes it too ($${key})`;
      const spec = specs.get(key);
      const { value, ageMs } = (spec && replay.readings([spec])[0]) ?? {};
      const text = value ? toText(value, spec?.type, types) : "no value";
      return `${text} ($${key}${ageMs ? `, ${age(ageMs)} old` : ""})`;
    });
  }

  const tick = ticks[index]!;
  const happened: Happening[] = [];
  replay.begin(tick);
  const reached = replay.reached();
  for (const one of tick.changes) {
    replay.take(one);
    const { change } = one;
    if (change.case !== "node" && change.case !== "fault") continue;
    const path = change.value.node;
    const name = replay.names.get(path) ?? "";
    if (change.case === "fault") {
      const { description } = change.value;
      happened.push({ path, name, what: path ? `fault: ${description}` : description, ports: "" });
    } else if (index > 0 || reached.has(path)) {
      const { status } = change.value;
      const node = status === NodeStatus.IDLE ? undefined : replay.nodes.get(path);
      happened.push({ path, name, what: statusWord(status), ports: node ? heldBy(node) : "" });
    }
  }

  const { statuses } = replay;
  const root = replay.root!;
  return {
    beforeFailureMs: tick.beforeFailureMs,
    root,
    statuses,
    reached,
    failed: nodeThatFailed(root, (path) => reached.has(path) && statuses.get(path) === NodeStatus.FAILURE),
    wasEdited: index > 0 && !!tick.root,
    happened,
    readings: replay.readings(keys),
  };
}
