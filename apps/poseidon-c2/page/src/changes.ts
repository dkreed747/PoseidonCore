import { create, type MessageInitShape } from "@bufbuild/protobuf";
import { allNodes, type Draft, type DraftNode } from "./draft";
import {
  type EditOp,
  EditOpSchema,
  type NodeDefinition,
  NodeDefinitionSchema,
  NodeKind,
  NodeStatus,
} from "./generated/poseidon/triton/v1/triton_pb";
import { portText, toBinding } from "./port-text";
import type { Statuses } from "./tree";
import { bareName, type Manifests, shortType, type Types } from "./value";

export type Catalog = { manifests: Manifests; types: Types };
type SetPort = { port: string; was: string; now: string };
export type Change =
  | { what: "set"; node: DraftNode; ports: SetPort[] }
  | { what: "gone"; node: DraftNode }
  | { what: "new"; node: DraftNode; parent: DraftNode; place: number };
type Ids = Map<number, DraftNode>;
type Op = MessageInitShape<typeof EditOpSchema>["op"];

const textIn = ({ ports }: DraftNode, port: string) => (ports[port] ?? "").trim();
const typeOf = ({ manifests }: Catalog, node: string, port: string) =>
  manifests.get(bareName(node))?.ports.find(({ name }) => name === port)?.type;

export const toDraftNode = ({ path, type, ports, children }: NodeDefinition, catalog: Catalog): DraftNode => ({
  id: Number(path),
  type,
  ports: Object.fromEntries(
    ports.map((bound) => [bound.port, portText(bound, typeOf(catalog, type, bound.port), catalog.types)]),
  ),
  children: children.filter((child) => !child.path.includes("/")).map((child) => toDraftNode(child, catalog)),
});

const byId = (root: DraftNode) => new Map(allNodes(root).map((node) => [node.id, node]));

export function changesBetween(before: DraftNode, after: DraftNode): Change[] {
  const old = byId(before);
  const kept = byId(after);
  const gone = [...old.values()].flatMap((parent) =>
    kept.has(parent.id) ? parent.children.filter(({ id }) => !kept.has(id)) : [],
  );
  const changed = [...kept.values()].flatMap((node): Change[] => {
    const was = old.get(node.id);
    if (!was) return [];
    const ports = [...new Set([...Object.keys(was.ports), ...Object.keys(node.ports)])]
      .map((port) => ({ port, was: textIn(was, port), now: textIn(node, port) }))
      .filter((one) => one.was !== one.now);
    const made = node.children.flatMap((child, place): Change[] =>
      old.has(child.id) ? [] : [{ what: "new", node: child, parent: node, place }],
    );
    return ports.length ? [{ what: "set", node, ports }, ...made] : made;
  });
  return [...gone.map((node): Change => ({ what: "gone", node })), ...changed];
}

export function toOps(changes: Change[], catalog: Catalog): EditOp[] {
  const bind = (node: DraftNode, port: string) => {
    try {
      return toBinding(port, textIn(node, port), typeOf(catalog, node.type, port), catalog.types);
    } catch (error) {
      throw new Error(`node ${node.id} (${shortType(node.type)}): ${(error as Error).message}`);
    }
  };
  const toDefinition = (node: DraftNode): NodeDefinition =>
    create(NodeDefinitionSchema, {
      type: node.type,
      ports: Object.keys(node.ports).filter((port) => textIn(node, port)).map((port) => bind(node, port)),
      children: node.children.map(toDefinition),
    });
  const toOp = (change: Change): Op[] => {
    const node = String(change.node.id);
    if (change.what === "gone") return [{ case: "remove", value: { node } }];
    if (change.what === "set") {
      return change.ports.map(({ port }) => ({ case: "set", value: { node, binding: bind(change.node, port) } }));
    }
    const { parent, place } = change;
    return [{ case: "insert", value: { parent: String(parent.id), position: place, node: toDefinition(change.node) } }];
  };
  return changes.flatMap(toOp).map((op) => create(EditOpSchema, { op }));
}

export const nodeWords = ({ type, id }: DraftNode) => `${shortType(type)} ${id}`;

export function effectOf(change: Change, statuses: Statuses, manifests: Manifests) {
  const { node } = change;
  const status = statuses.get(String(change.what === "new" ? change.parent.id : node.id));
  const isRunning = status === NodeStatus.RUNNING;
  const hasEnded = status === NodeStatus.SUCCESS || status === NodeStatus.FAILURE;
  const says = (words: string, stops = false) => ({ words, stops });
  if (change.what === "gone") return isRunning ? says("It runs now, and is stopped.", true) : says("");
  if (change.what === "set") {
    if (hasEnded) return says("It has ended, so this counts from its next run.");
    if (!isRunning) return says("");
    const kind = manifests.get(bareName(node.type))?.kind;
    if (kind === NodeKind.ACTION) return says("It runs now. It is stopped and starts again with this.", true);
    if (kind === NodeKind.SUBTREE) return says("It runs now. What reads this inside it is stopped and starts again.", true);
    return says("It runs on, with this from the next tick.");
  }
  const { parent, place } = change;
  if (hasEnded) return says(`${nodeWords(parent)} has ended, so this runs only if that runs again.`);
  if (!isRunning) return says("");
  if (bareName(parent.type) === "Parallel") return says("It starts at once, beside the others.");
  const running = parent.children.find(({ id }, i) => i > place && statuses.get(String(id)) === NodeStatus.RUNNING);
  return running ? says(`It runs before ${nodeWords(running)}, which runs now and is stopped for it.`, true) : says("");
}

function matchIds(sent: DraftNode, now: DraftNode, ids: Ids = new Map()): Ids | undefined {
  if (sent.type !== now.type && bareName(sent.type) !== bareName(now.type)) return undefined;
  if (sent.children.length !== now.children.length) return undefined;
  ids.set(sent.id, now);
  return sent.children.every((child, i) => matchIds(child, now.children[i]!, ids)) ? ids : undefined;
}

export const lastIdIn = (root: DraftNode) => allNodes(root).reduce((last, { id }) => Math.max(last, id), 0);

export function carryOver(sent: DraftNode, now: DraftNode, lastId: number) {
  const ids = matchIds(sent, now);
  if (!ids) return undefined;
  const sentNodes = byId(sent);
  const last = Math.max(lastId, lastIdIn(now));
  const newId = (id: number) => ids.get(id)?.id ?? (id > lastId ? id + last - lastId : id);
  const carry = (node: DraftNode): DraftNode => {
    const was = sentNodes.get(node.id);
    const flies = ids.get(node.id);
    const isAsSent = (port: string) => !!was && textIn(was, port) === textIn(node, port);
    const own = Object.entries<string>(node.ports).filter(([port]) => !isAsSent(port));
    const taken = Object.entries<string>(flies?.ports ?? {}).filter(([port]) => isAsSent(port));
    return {
      ...node,
      id: newId(node.id),
      type: flies?.type ?? node.type,
      ports: Object.fromEntries([...taken, ...own]),
      children: node.children.map(carry),
    };
  };
  return {
    last,
    newId,
    carry: (draft: Draft): Draft => ({
      ...draft,
      lastId: draft.lastId + last - lastId,
      root: draft.root && carry(draft.root),
    }),
  };
}
