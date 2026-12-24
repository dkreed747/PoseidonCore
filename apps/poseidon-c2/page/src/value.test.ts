import { create, type MessageInitShape } from "@bufbuild/protobuf";
import { expect, test } from "vitest";
import { TypeDescriptorSchema, TypeKind, TypeRefSchema, ValueSchema } from "./generated/poseidon/triton/v1/triton_pb";
import { toText, type Types } from "./value";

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
