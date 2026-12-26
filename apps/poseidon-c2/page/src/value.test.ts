import { create, type MessageInitShape } from "@bufbuild/protobuf";
import { expect, test } from "vitest";
import {
  KeyRole,
  KeySpecSchema,
  NodeDefinitionSchema,
  NodeKind,
  NodeManifestSchema,
  NodeStatus,
  TypeDescriptorSchema,
  TypeKind,
  TypeRefSchema,
  ValueListSchema,
  ValueSchema,
} from "./generated/poseidon/triton/v1/triton_pb";
import { headingKeyIn, inDegrees, kindWord, portsText, statusWord, toHeading, toText, type Types } from "./value";

const value = (kind: MessageInitShape<typeof ValueSchema>["kind"]) => create(ValueSchema, { kind });
const point = create(TypeRefSchema, { kind: TypeKind.STRUCT, name: "example.Point" });
const types: Types = new Map([
  [
    "example.Point",
    create(TypeDescriptorSchema, {
      name: "example.Point",
      fields: [
        { name: "x", type: { kind: TypeKind.FLOAT } },
        { name: "gait", type: { kind: TypeKind.ENUM, name: "example.Gait" } },
        { name: "label", type: { kind: TypeKind.STRING } },
      ],
    }),
  ],
  ["example.Gait", create(TypeDescriptorSchema, { name: "example.Gait", labels: ["Slow", "Fast"] })],
]);
const at = value({
  case: "structValue",
  value: {
    items: [
      value({ case: "floatValue", value: 2 }),
      value({ case: "enumValue", value: 1 }),
      value({ case: "stringValue", value: "" }),
    ],
  },
});

test("a struct is written with the names of its type", () => {
  expect(toText(at, point, types)).toBe('{x: 2.0, gait: Fast, label: ""}');
});

test("a list and an optional are written by what is in them", () => {
  const list = value({ case: "listValue", value: { items: [at] } });
  const text = '{x: 2.0, gait: Fast, label: ""}';
  expect(toText(list, create(TypeRefSchema, { kind: TypeKind.LIST, element: point }), types)).toBe(`[${text}]`);
  expect(toText(at, create(TypeRefSchema, { kind: TypeKind.OPTIONAL, element: point }), types)).toBe(text);
});

test("an empty optional is a tilde", () => {
  expect(toText(value({ case: undefined }), point, types)).toBe("~");
});

test.each([
  [{ case: "durationNs", value: 90_500_000_000n }, "90.5s"],
  [{ case: "timeNs", value: 1_766_592_000_000_000_000n }, "2025-12-24T16:00:00.000Z"],
  [{ case: "idValue", value: Uint8Array.from({ length: 16 }, (_, i) => i) }, "00010203-0405-0607-0809-0a0b0c0d0e0f"],
  [{ case: "intValue", value: -3n }, "-3"],
] as const)("%o is written as %s", (kind, text) => {
  expect(toText(value(kind), undefined, types)).toBe(text);
});

test("ports are written with the names of their type, for a subtree with a hash too", () => {
  const manifests = new Map([["Go", create(NodeManifestSchema, { type: "Go", ports: [{ name: "to", type: point }] })]]);
  const items = [value({ case: "floatValue", value: 1 }), value({ case: "enumValue", value: 1 })];
  const go = create(NodeDefinitionSchema, {
    type: "Go@3fa9c2",
    ports: [
      { port: "to", to: { case: "literal", value: value({ case: "structValue", value: create(ValueListSchema, { items }) }) } },
      { port: "speed", to: { case: "key", value: "example.speed" } },
    ],
  });
  expect(portsText(go, manifests, types)).toBe("to: {x: 1.0, gait: Fast}\nspeed: $example.speed");
});

test.each([
  [NodeKind.ACTION, "action"],
  [undefined, ""],
  [99 as NodeKind, "kind 99"],
])("a node's kind has a word, one that this page does not know too: %s", (kind, word) => {
  expect(kindWord(kind)).toBe(word);
});

test("a status has a word, one that this page does not know too", () => {
  expect([undefined, NodeStatus.FAILURE, 9 as NodeStatus].map(statusWord)).toEqual(["", "failure", "status 9"]);
});

test.each([
  [0, "000°"],
  [-Math.PI / 2, "270°"],
  [(359.7 * Math.PI) / 180, "000°"],
  [(45 * Math.PI) / 180, "045°"],
])("%d radians are read as %s", (radians, text) => {
  expect(inDegrees(radians)).toBe(text);
});

test("the heading is the telemetry nav.yaw, and no other number", () => {
  const key = (name: string, role: KeyRole, kind = TypeKind.FLOAT) => create(KeySpecSchema, { name, role, type: { kind } });
  const others = [
    key("nav.depth", KeyRole.TELEMETRY),
    key("nav.yaw", KeyRole.COMMAND),
    key("nav.yaw", KeyRole.TELEMETRY, TypeKind.STRING),
  ];
  const yaw = key("nav.yaw", KeyRole.TELEMETRY);
  expect(headingKeyIn(others)).toBeUndefined();
  expect(headingKeyIn([...others, yaw])).toBe(yaw);
});

test("a heading that is no finite number is none", () => {
  const heading = (yaw: number) => toHeading(value({ case: "floatValue", value: yaw }));
  expect([0, Number.NaN, Infinity].map(heading)).toEqual([0, undefined, undefined]);
  expect(toHeading(undefined)).toBeUndefined();
});
