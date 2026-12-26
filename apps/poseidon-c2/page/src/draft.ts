import {
  type NodeDefinition,
  NodeDefinitionSchema,
  NodeKind,
  PortDirection,
  type SavedTree,
} from "./generated/poseidon/triton/v1/triton_pb";
import { create } from "@bufbuild/protobuf";
import { bareName, type Manifests, typeText } from "./value";

export type DraftNode = {
  id: number;
  type: string;
  ports: Readonly<Record<string, string>>;
  children: readonly DraftNode[];
};
export type Draft = {
  name: string;
  lastId: number;
  root?: DraftNode;
  kept: string;
  ownPorts: ReadonlyMap<string, string>;
  declared: ReadonlyMap<string, string>;
  undeclared: ReadonlySet<string>;
  from?: SavedTree;
  seen: Map<string, SavedTree | undefined>;
};
export type Where = "before" | "inside" | "after";
type Place = { at: number; where: Where };

export const newDraft = (): Draft => ({
  name: "mission",
  lastId: 0,
  kept: "",
  ownPorts: new Map(),
  declared: new Map(),
  undeclared: new Set(),
  seen: new Map(),
});

export function find(node: DraftNode | undefined, id: number): DraftNode | undefined {
  if (!node || node.id === id) return node;
  for (const child of node.children) {
    const found = find(child, id);
    if (found) return found;
  }
  return undefined;
}

const changed = (node: DraftNode, id: number, change: (node: DraftNode) => DraftNode): DraftNode =>
  node.id === id ? change(node) : { ...node, children: node.children.map((child) => changed(child, id, change)) };

const without = (node: DraftNode, id: number): DraftNode => ({
  ...node,
  children: node.children.filter((child) => child.id !== id).map((child) => without(child, id)),
});

function beside(node: DraftNode, made: DraftNode, at: number, offset: number): DraftNode {
  const i = node.children.findIndex(({ id }) => id === at);
  return {
    ...node,
    children:
      i < 0
        ? node.children.map((child) => beside(child, made, at, offset))
        : node.children.toSpliced(i + offset, 0, made),
  };
}

const takesChildren = ({ type }: DraftNode, manifests: Manifests) =>
  [NodeKind.COMPOSITE, NodeKind.DECORATOR].includes(manifests.get(bareName(type))?.kind ?? NodeKind.UNSPECIFIED);

function put(draft: Draft, made: DraftNode, { at, where }: Place, manifests: Manifests): Draft {
  const { root, lastId } = draft;
  const target = find(root, at) ?? root;
  if (!root || !target) return { ...draft, root: made };
  if (target !== root) {
    if (where === "before") return { ...draft, root: beside(root, made, at, 0) };
    if (where === "after" || !takesChildren(target, manifests)) return { ...draft, root: beside(root, made, at, 1) };
  }
  if (target === root && where === "before" && takesChildren(made, manifests)) {
    return { ...draft, root: { ...made, children: [...made.children, root] } };
  }
  if (takesChildren(target, manifests)) {
    return {
      ...draft,
      root: changed(root, target.id, (node) => ({
        ...node,
        children: where === "before" ? [made, ...node.children] : [...node.children, made],
      })),
    };
  }
  const children = where === "before" ? [made, root] : [root, made];
  return { ...draft, lastId: lastId + 1, root: { id: lastId + 1, type: "Sequence", ports: {}, children } };
}

export const nextId = ({ lastId }: Draft) => lastId + 1;

export function add(draft: Draft, type: string, place: Place, manifests: Manifests): Draft {
  const id = nextId(draft);
  return put({ ...draft, lastId: id }, { id, type, ports: {}, children: [] }, place, manifests);
}

export function move(draft: Draft, id: number, place: Place, manifests: Manifests): Draft {
  const moved = find(draft.root, id);
  if (!draft.root || !moved || find(moved, place.at)) return draft;
  return put({ ...draft, root: without(draft.root, id) }, moved, place, manifests);
}

export const remove = (draft: Draft, id: number): Draft => ({
  ...draft,
  root: !draft.root || draft.root.id === id ? undefined : without(draft.root, id),
});

export function renew(draft: Draft, id: number): Draft {
  let { lastId } = draft;
  const made = (node: DraftNode): DraftNode => ({ ...node, id: ++lastId, children: node.children.map(made) });
  const root = draft.root && changed(draft.root, id, made);
  return { ...draft, lastId, root };
}

export const setPort = (draft: Draft, id: number, port: string, text: string): Draft => ({
  ...draft,
  root: draft.root && changed(draft.root, id, (node) => ({ ...node, ports: { ...node.ports, [port]: text } })),
});

export const toDefinition = ({ id, type, children }: DraftNode): NodeDefinition =>
  create(NodeDefinitionSchema, { path: String(id), type, children: children.map(toDefinition) });

export const allNodes = (node: DraftNode): DraftNode[] => [node, ...node.children.flatMap(allNodes)];

function isClosed(text: string) {
  const bare = text.replace(/"(\\.|[^"\\])*"|'[^']*'/g, "");
  const open: string[] = [];
  for (const letter of bare.replace(/[^{}[\]]/g, "")) {
    if (letter === "{" || letter === "[") open.push(letter === "{" ? "}" : "]");
    else if (open.pop() !== letter) return false;
  }
  return !open.length && !/^["']|[{[,:]\s*["']/.test(bare);
}

export const brokenPorts = ({ root }: Draft) =>
  (root ? allNodes(root) : []).flatMap(({ id, type, ports }) =>
    Object.entries(ports)
      .filter(([, text]) => !isClosed(text.trim()))
      .map(([port]) => `node ${id} (${type}): port '${port}' has a bracket or a quote without its other half`),
  );

export const keyIn = (text = "") => text.trim().match(/^\$([^$\s]\S*)$/)?.[1];

export function ownKeys(draft: Draft, manifests: Manifests, vehicleKeys: ReadonlySet<string>) {
  const { root, declared, undeclared, ownPorts } = draft;
  const own = new Map(declared);
  for (const { type, ports } of root ? allNodes(root) : []) {
    for (const { name, direction, type: portType } of manifests.get(bareName(type))?.ports ?? []) {
      const key = keyIn(ports[name]);
      if (!key || direction !== PortDirection.OUTPUT) continue;
      if (![vehicleKeys, own, ownPorts, undeclared].some((known) => known.has(key))) own.set(key, typeText(portType));
    }
  }
  return own;
}

export const portLines = ({ ports }: DraftNode) =>
  Object.entries(ports).flatMap(([port, text]) => (text.trim() ? [`${port}: ${text.trim()}`] : []));

function nodeLines(node: DraftNode): string[] {
  const { id, type, children } = node;
  const ports = portLines(node);
  return [
    `id: ${id}`,
    `type: ${type}`,
    ...(ports.length ? ["ports:", ...ports.map((line) => `  ${line}`)] : []),
    ...(children.length
      ? ["children:", ...children.flatMap((child) => nodeLines(child).map((line, i) => (i ? "    " : "  - ") + line))]
      : []),
  ];
}

export function toFile({ name, root, kept }: Draft, ownKeys: ReadonlyMap<string, string>) {
  if (!root) return "";
  const own = [...ownKeys];
  return [
    "poseidon: 1",
    `tree: ${JSON.stringify(name)}`,
    ...(kept ? [kept] : []),
    ...(own.length ? ["blackboard:", ...own.map(([key, type]) => `  ${JSON.stringify(key)}: ${type}`)] : []),
    "root:",
    ...nodeLines(root).map((line) => `  ${line}`),
    "",
  ].join("\n");
}
