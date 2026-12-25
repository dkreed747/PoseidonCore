import {
  type NodeDefinition,
  NodeKind,
  type NodeManifest,
  NodeStatus,
  type TypeDescriptor,
  TypeKind,
  type TypeRef,
  type Value,
} from "./generated/poseidon/triton/v1/triton_pb";

export type Types = Map<string, TypeDescriptor>;
export type Manifests = ReadonlyMap<string, NodeManifest>;

export function age(ms: number) {
  if (ms < 1000) return "< 1 s";
  if (ms < 60_000) return `${(ms / 1000).toFixed(1)} s`;
  const minutes = Math.floor(ms / 60_000);
  return minutes < 60 ? `${minutes} min` : `${Math.floor(minutes / 60)} h ${minutes % 60} min`;
}

const hex = (bytes: Uint8Array) => Array.from(bytes, (byte) => byte.toString(16).padStart(2, "0")).join("");

export function toText(value: Value | undefined, type: TypeRef | undefined, types: Types): string {
  const inside = type?.kind === TypeKind.OPTIONAL ? type.element : type;
  if (!value?.kind.case) return "~";
  const { kind } = value;
  switch (kind.case) {
    case "floatValue":
      return Number.isInteger(kind.value) ? kind.value.toFixed(1) : String(+kind.value.toPrecision(9));
    case "stringValue":
      return JSON.stringify(kind.value);
    case "enumValue":
      return types.get(inside?.name ?? "")?.labels[kind.value] ?? String(kind.value);
    case "durationNs":
      return `${Number(kind.value) / 1e9}s`;
    case "timeNs":
      return new Date(Number(kind.value / 1_000_000n)).toISOString();
    case "idValue":
      return hex(kind.value).replace(/^(.{8})(.{4})(.{4})(.{4})/, "$1-$2-$3-$4-");
    case "listValue":
      return `[${kind.value.items.map((item) => toText(item, inside?.element, types)).join(", ")}]`;
    case "structValue": {
      const fields = types.get(inside?.name ?? "")?.fields ?? [];
      const items = kind.value.items.map(
        (item, i) => `${fields[i]?.name ?? i}: ${toText(item, fields[i]?.type, types)}`,
      );
      return `{${items.join(", ")}}`;
    }
    default:
      return String(kind.value);
  }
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
