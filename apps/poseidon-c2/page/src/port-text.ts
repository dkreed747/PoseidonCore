import { create, type MessageInitShape } from "@bufbuild/protobuf";
import { isMap, isScalar, isSeq, parseDocument, type Scalar } from "yaml";
import {
  type PortBinding,
  PortBindingSchema,
  TypeKind,
  type TypeRef,
  type Value,
  type ValueSchema,
} from "./generated/poseidon/triton/v1/triton_pb";
import { reason } from "./triton";
import { fieldsOf, leafText, toText, type Types, withoutOptional } from "./value";

type Sent = MessageInitShape<typeof ValueSchema>;

const second = 1_000_000_000n;
const units = [
  ["h", 3600n * second],
  ["min", 60n * second],
  ["s", second],
  ["ms", 1_000_000n],
  ["us", 1000n],
  ["ns", 1n],
] as const;

function floatText(number: number) {
  if (Number.isNaN(number)) return ".nan";
  if (!Number.isFinite(number)) return number < 0 ? "-.inf" : ".inf";
  const text = Object.is(number, -0) ? "-0" : String(number);
  return /[.e]/.test(text) ? text : `${text}.0`;
}

function durationText(ns: bigint) {
  const [unit, length] = (ns && units.find(([, length]) => ns % length === 0n)) || units[2];
  return `${ns / length}${unit}`;
}

function timeText(ns: bigint) {
  const after = ((ns % second) + second) % second;
  const clock = new Date(Number((ns - after) / 1_000_000n)).toISOString().slice(0, 19);
  return `${clock}.${String(after).padStart(9, "0")}Z`;
}

function exactLeaf(value: Value, type: TypeRef | undefined, types: Types) {
  const { kind } = value;
  switch (kind.case) {
    case "floatValue":
      return floatText(kind.value);
    case "stringValue":
      return JSON.stringify(kind.value.startsWith("$") ? `$${kind.value}` : kind.value);
    case "durationNs":
      return durationText(kind.value);
    case "timeNs":
      return JSON.stringify(timeText(kind.value));
    case "enumValue":
    case "idValue":
      return JSON.stringify(leafText(value, type, types));
    default:
      return leafText(value, type, types);
  }
}

export function portText({ to }: PortBinding, type: TypeRef | undefined, types: Types) {
  return to.case === "key" ? `$${to.value}` : toText(to.value, type, types, exactLeaf);
}

const isPlain = ({ type }: Scalar) => type === "PLAIN";
const sourceOf = (yaml: unknown) => (isScalar(yaml) ? (yaml.source ?? "") : "");
const isNothing = (yaml: unknown) =>
  yaml === null || (isScalar(yaml) && isPlain(yaml) && ["", "~", "null", "Null", "NULL"].includes(sourceOf(yaml)));
const isKey = (yaml: unknown) => sourceOf(yaml).startsWith("$") && !sourceOf(yaml).startsWith("$$");

function readScalar(yaml: Scalar): Sent["kind"] {
  const source = sourceOf(yaml);
  const text = source.startsWith("$") ? source.slice(1) : source;
  if (isPlain(yaml)) {
    if (text === "true" || text === "false") return { case: "boolValue", value: text === "true" };
    const whole = /^[-+]?\d+$/.test(text) ? BigInt(text) : undefined;
    if (whole !== undefined && whole === BigInt.asIntN(64, whole)) return { case: "intValue", value: whole };
    const number = /^[-+]?(\d+\.?\d*|\.\d+)(e[-+]?\d+)?$/i.test(text) ? Number(text) : NaN;
    if (Number.isFinite(number)) return { case: "floatValue", value: number };
    if (/^[-+]?\.(inf|Inf|INF)$/.test(text)) return { case: "floatValue", value: text.startsWith("-") ? -Infinity : Infinity };
    if (/^\.(nan|NaN|NAN)$/.test(text)) return { case: "floatValue", value: NaN };
  }
  return { case: "stringValue", value: text };
}

function read(yaml: unknown, type: TypeRef | undefined, types: Types): Sent {
  if (isNothing(yaml)) return {};
  if (isKey(yaml)) throw new Error("has a key inside a list or a map");
  if (isScalar(yaml)) return { kind: readScalar(yaml) };
  const inside = withoutOptional(type);
  if (isSeq(yaml)) {
    return { kind: { case: "listValue", value: { items: yaml.items.map((item) => read(item, inside?.element, types)) } } };
  }
  const fields = fieldsOf(inside, types);
  if (!isMap(yaml) || !fields.length) throw new Error("cannot be read by this page");
  const given = new Map(yaml.items.map(({ key, value }) => [sourceOf(key), value]));
  const unknown = [...given.keys()].find((name) => !fields.some((field) => field.name === name));
  if (unknown !== undefined) throw new Error(`has no field '${unknown}'`);
  const items = fields.map(({ name, type: ofField, defaultValue }) => {
    const isOptional = ofField?.kind === TypeKind.OPTIONAL;
    if (!given.has(name)) return (isOptional && defaultValue) || {};
    if (!isOptional && isNothing(given.get(name))) throw new Error(`has nothing in its field '${name}'`);
    return read(given.get(name), ofField, types);
  });
  return { kind: { case: "structValue", value: { items } } };
}

export function toBinding(port: string, text: string, type: TypeRef | undefined, types: Types) {
  const { contents, errors } = parseDocument(text, { prettyErrors: false });
  try {
    if (errors[0]) throw errors[0];
    if (isNothing(contents)) return create(PortBindingSchema, { port });
    if (isKey(contents)) return create(PortBindingSchema, { port, to: { case: "key", value: sourceOf(contents).slice(1) } });
    const value = read(contents, type, types);
    return create(PortBindingSchema, { port, to: { case: "literal", value } } as MessageInitShape<typeof PortBindingSchema>);
  } catch (error) {
    throw new Error(`port '${port}' ${reason(error)}`);
  }
}
