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

  constructor(
    private readonly robot: string,
    private readonly changed: () => void,
  ) {}

  async ask() {
    try {
      const { nodes } = await read(this.robot, ListNodesRequestSchema, ListNodesReplySchema);
      this.manifests = new Map(nodes.map((node) => [node.type, node]));
      for (let lastTicks = ticksAskedFirst; ; lastTicks *= timesAsMany) {
        const { record, seconds } = await this.askFor(lastTicks);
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

function depthFirst(node: NodeDefinition): NodeDefinition[] {
  return [node, ...node.children.flatMap(depthFirst)];
}

const isSet = (bits: Uint8Array, place: number) => ((bits[place >> 3] ?? 0) >> (place & 7)) & 1;

export function whyItFailed(node: NodeDefinition, hasFailed: (path: string) => boolean): NodeDefinition[] {
  if (!hasFailed(node.path)) return [];
  const below = node.children.flatMap((child) => whyItFailed(child, hasFailed));
  return below.length ? below : [node];
}

export function momentAt({ ticks, keys }: GetFailureReply, index: number, manifests: Manifests, types: Types) {
  const specs = new Map(keys.map((spec) => [spec.name, spec]));
  const told = new Map<string, Told>();
  const statuses = new Map<string, NodeStatus>();
  const beforeFailureMs = Number(ticks[index]!.beforeFailureMs);
  let root = ticks[0]!.root!;
  let nodes: NodeDefinition[] = [];
  let places = new Map<string, number>();
  let visited = new Uint8Array();
  let happened: Happening[] = [];

  const ageOf = ({ ageAtFailureMs }: Told) =>
    ageAtFailureMs === undefined ? undefined : Math.max(0, ageAtFailureMs - beforeFailureMs);

  function heldBy(node: NodeDefinition) {
    const manifest = manifests.get(bareName(node.type));
    if (manifest?.kind === NodeKind.COMPOSITE) return "";
    const outputs = new Set(
      manifest?.ports.filter(({ direction }) => direction === PortDirection.OUTPUT).map(({ name }) => name),
    );
    const written = new Set(node.ports.flatMap(({ port, to }) => (outputs.has(port) ? [to.value] : [])));
    return portsText(node, manifests, types, (key, port) => {
      if (written.has(key) && !outputs.has(port)) return `not known, the node writes it too ($${key})`;
      const last = told.get(key);
      const ageMs = last && ageOf(last);
      const text = last?.value ? toText(last.value, specs.get(key)?.type, types) : "no value";
      return `${text} ($${key}${ageMs ? `, ${age(ageMs)} old` : ""})`;
    });
  }

  for (const [i, tick] of ticks.slice(0, index + 1).entries()) {
    happened = [];
    if (tick.root) {
      root = tick.root;
      nodes = depthFirst(root);
      places = new Map(nodes.map(({ path }, place) => [path, place]));
      if (i > 0) happened.push({ path: "", name: "", what: "the mission was edited", ports: "" });
    }
    visited = tick.visited ? Uint8Array.from(tick.visited) : visited;
    for (const { change } of tick.changes) {
      if (change.case === "value") {
        const { key, value, ageMs } = change.value;
        const ageAtFailureMs = ageMs === undefined ? undefined : Number(ageMs + tick.beforeFailureMs);
        told.set(key, { value, ageAtFailureMs });
        continue;
      }
      if (change.case === "node") statuses.set(change.value.node, change.value.status);
      if (i < index || !change.case) continue;
      const path = change.value.node;
      const place = places.get(path) ?? -1;
      const node = nodes[place];
      const name = node ? bareName(node.type) : "";
      if (change.case === "fault") {
        happened.push({ path, name, what: `fault: ${change.value.description}`, ports: "" });
      } else if (i > 0 || isSet(visited, place)) {
        const { status } = change.value;
        const ports = node && status !== NodeStatus.IDLE ? heldBy(node) : "";
        happened.push({ path, name, what: statusWord(status), ports });
      }
    }
  }

  const reached: ReadonlySet<string> = new Set(nodes.filter((_, i) => isSet(visited, i)).map(({ path }) => path));
  const failed = whyItFailed(root, (path) => reached.has(path) && statuses.get(path) === NodeStatus.FAILURE);
  const readings = [...told].map(([key, last]): { spec: KeySpec; value?: Value; ageMs?: number } => ({
    spec: specs.get(key)!,
    value: last.value,
    ageMs: ageOf(last),
  }));
  readings.sort((a, b) => a.spec.name.localeCompare(b.spec.name));
  return { beforeFailureMs, root, statuses, reached, failed, happened, readings };
}
