import {
  KeyRole,
  type KeySpec,
  type NodeDefinition,
  NodeKind,
  type NodeManifest,
  NodeStatus,
  type SavedTree,
  type TypeDescriptor,
  TypeKind,
  type TypeRef,
  type Value,
} from "./generated/poseidon/triton/v1/triton_pb";
import type { Place } from "./track";

export type Types = Map<string, TypeDescriptor>;
export type Manifests = ReadonlyMap<string, NodeManifest>;

export function age(ms: number) {
  if (ms < 1000) return "< 1 s";
  if (ms < 60_000) return `${(ms / 1000).toFixed(1)} s`;
  const minutes = Math.floor(ms / 60_000);
  return minutes < 60 ? `${minutes} min` : `${Math.floor(minutes / 60)} h ${minutes % 60} min`;
}

const hex = (bytes: Uint8Array) => Array.from(bytes, (byte) => byte.toString(16).padStart(2, "0")).join("");

export const withoutOptional = (type: TypeRef | undefined) => (type?.kind === TypeKind.OPTIONAL ? type.element : type);
export const fieldsOf = (type: TypeRef | undefined, types: Types) => types.get(withoutOptional(type)?.name ?? "")?.fields ?? [];

export function placeKeyIn(keys: KeySpec[], types: Types) {
  const places = new Set<string>();
  for (const { name, fields } of types.values()) {
    const names = new Set(fields.map((field) => field.name));
    if (names.has("latitude") && names.has("longitude")) places.add(name);
  }
  return keys.find(({ role, type }) => role === KeyRole.TELEMETRY && places.has(withoutOptional(type)?.name ?? ""));
}

export const headingKeyIn = (keys: KeySpec[]) =>
  keys.find(({ name, role, type }) => name === "nav.yaw" && role === KeyRole.TELEMETRY && type?.kind === TypeKind.FLOAT);

export const toHeading = (value: Value | undefined) =>
  value?.kind.case === "floatValue" && Number.isFinite(value.kind.value) ? value.kind.value : undefined;

export function inDegrees(radians: number) {
  const degrees = Math.round((radians * 180) / Math.PI) % 360;
  return `${String((degrees + 360) % 360).padStart(3, "0")}°`;
}

export function toPlace(value: Value | undefined, type: TypeRef | undefined, types: Types): Place | undefined {
  if (value?.kind.case !== "structValue") return undefined;
  const { items } = value.kind.value;
  const degrees = (field: string, most: number) => {
    const kind = items[fieldsOf(type, types).findIndex(({ name }) => name === field)]?.kind;
    return kind?.case === "floatValue" && Math.abs(kind.value) <= most ? kind.value : undefined;
  };
  const longitude = degrees("longitude", 180);
  const latitude = degrees("latitude", 90);
  return longitude === undefined || latitude === undefined ? undefined : [longitude, latitude];
}

export function leafText({ kind }: Value, type: TypeRef | undefined, types: Types) {
  switch (kind.case) {
    case "floatValue":
      return Number.isInteger(kind.value) ? kind.value.toFixed(1) : String(+kind.value.toPrecision(9));
    case "stringValue":
      return JSON.stringify(kind.value);
    case "enumValue":
      return types.get(type?.name ?? "")?.labels[kind.value] ?? String(kind.value);
    case "durationNs":
      return `${Number(kind.value) / 1e9}s`;
    case "timeNs":
      return new Date(Number(kind.value / 1_000_000n)).toISOString();
    case "idValue":
      return hex(kind.value).replace(/^(.{8})(.{4})(.{4})(.{4})/, "$1-$2-$3-$4-");
    default:
      return String(kind.value);
  }
}

export function toText(value: Value | undefined, type: TypeRef | undefined, types: Types, toLeaf = leafText): string {
  const inside = withoutOptional(type);
  if (!value?.kind.case) return "~";
  const { kind } = value;
  if (kind.case === "listValue") {
    return `[${kind.value.items.map((item) => toText(item, inside?.element, types, toLeaf)).join(", ")}]`;
  }
  if (kind.case === "structValue") {
    const fields = fieldsOf(inside, types);
    const items = kind.value.items.map(
      (item, i) => `${fields[i]?.name ?? i}: ${toText(item, fields[i]?.type, types, toLeaf)}`,
    );
    return `{${items.join(", ")}}`;
  }
  return toLeaf(value, inside, types);
}

export function typeText(type?: TypeRef): string {
  if (type?.name) return type.name;
  const word = TypeKind[type?.kind ?? 0]!.toLowerCase();
  if (type?.element) return `${word}<${typeText(type.element)}>`;
  return type?.kind === TypeKind.INTEGER ? "int" : word;
}

export const kindWord = (kind?: NodeKind) => (kind ? (NodeKind[kind]?.toLowerCase() ?? `kind ${kind}`) : "");

export const statusWord = (status?: NodeStatus) =>
  status === undefined ? "" : (NodeStatus[status]?.toLowerCase() ?? `status ${status}`);

export const shortKey = ({ name, hash }: SavedTree) => (hash.length ? `${name}@${hex(hash.slice(0, 3))}` : name);
export const shortType = (type: string) => type.replace(/(@.{6}).*/, "$1");
export const bareName = (type: string) => type.split("@")[0]!;

export function portsText(
  { type, ports }: NodeDefinition,
  manifests: Manifests,
  types: Types,
  ofKey = (key: string, _port: string) => `$${key}`,
) {
  const specs = manifests.get(bareName(type))?.ports ?? [];
  return ports
    .map(({ port, to }) => {
      if (to.case === "key") return `${port}: ${ofKey(to.value, port)}`;
      return `${port}: ${toText(to.value, specs.find(({ name }) => name === port)?.type, types)}`;
    })
    .join("\n");
}
