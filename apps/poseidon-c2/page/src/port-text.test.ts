import { create, type MessageInitShape } from "@bufbuild/protobuf";
import { expect, test } from "vitest";
import { PortBindingSchema, TypeDescriptorSchema, TypeKind, TypeRefSchema, ValueSchema } from "./generated/poseidon/triton/v1/triton_pb";
import { portText, toBinding } from "./port-text";
import type { Types } from "./value";

type Kind = NonNullable<MessageInitShape<typeof ValueSchema>["kind"]>;
const float = { kind: TypeKind.FLOAT };
const point = create(TypeRefSchema, { kind: TypeKind.STRUCT, name: "example.Point" });
const types: Types = new Map([
  [
    "example.Point",
    create(TypeDescriptorSchema, {
      name: "example.Point",
      fields: [
        { name: "x", type: float },
        { name: "y", type: float, defaultValue: { kind: { case: "floatValue", value: 7 } } },
        { name: "depth", type: { kind: TypeKind.OPTIONAL, element: float } },
        {
          name: "speed",
          type: { kind: TypeKind.OPTIONAL, element: float },
          defaultValue: { kind: { case: "floatValue", value: 2.5 } },
        },
      ],
    }),
  ],
]);
const kindOf = (text: string, type = point) => toBinding("to", text, type, types).to;
const kinds = (text: string) => {
  const { to } = toBinding("to", text, point, types);
  return to.case === "literal" && to.value.kind.case === "structValue" ? to.value.kind.value.items.map(({ kind }) => kind.value) : [];
};

test.each<[Kind, string]>([
  [{ case: "floatValue", value: 50.123456789012 }, "50.123456789012"],
  [{ case: "floatValue", value: 3 }, "3.0"],
  [{ case: "floatValue", value: -0 }, "-0.0"],
  [{ case: "floatValue", value: 1e-7 }, "1e-7"],
  [{ case: "floatValue", value: 1e21 }, "1e+21"],
  [{ case: "floatValue", value: -Infinity }, "-.inf"],
  [{ case: "floatValue", value: NaN }, ".nan"],
  [{ case: "intValue", value: -9007199254740993n }, "-9007199254740993"],
  [{ case: "boolValue", value: true }, "true"],
  [{ case: "stringValue", value: '$5 "a"\nb' }, '"$$5 \\"a\\"\\nb"'],
  [{ case: "stringValue", value: "12" }, '"12"'],
])("%o is written as %s, and read back as it was", (kind, text) => {
  const literal = create(ValueSchema, { kind });
  expect(portText(create(PortBindingSchema, { to: { case: "literal", value: literal } }), undefined, types)).toBe(text);
  expect(kindOf(text)).toEqual({ case: "literal", value: literal });
});

test.each<[Kind, string]>([
  [{ case: "durationNs", value: 90_500_000_000n }, "90500ms"],
  [{ case: "durationNs", value: 120_000_000_000n }, "2min"],
  [{ case: "durationNs", value: 0n }, "0s"],
  [{ case: "timeNs", value: 1_766_592_000_000_000_001n }, '"2025-12-24T16:00:00.000000001Z"'],
  [{ case: "timeNs", value: -1n }, '"1969-12-31T23:59:59.999999999Z"'],
])("%o is written as %s, in the words of a mission file", (kind, text) => {
  expect(portText(create(PortBindingSchema, { to: { case: "literal", value: { kind } } }), undefined, types)).toBe(text);
});

test("the fields of a struct go in the order of its type", () => {
  expect(kinds("{ speed: 3, depth: 2, y: 0, x: 1.5 }")).toEqual([1.5, 0n, 2n, 3n]);
});

test("a field that is left out is left to the robot, but an optional one has its default", () => {
  expect(kinds("{ x: 1.5 }")).toEqual([1.5, undefined, undefined, 2.5]);
  expect(kinds("{ x: 1.5, speed: ~ }")).toEqual([1.5, undefined, undefined, undefined]);
});

test("a key, and a port that is left out, are told apart from a text", () => {
  expect(kindOf("$nav.depth")).toEqual({ case: "key", value: "nav.depth" });
  expect(kindOf("~")).toEqual({ case: undefined });
  expect(kindOf("'~'")).toMatchObject({ value: { kind: { case: "stringValue", value: "~" } } });
  expect(kindOf("90s")).toMatchObject({ value: { kind: { case: "stringValue", value: "90s" } } });
});

test.each([
  ["{ x: 1, z: 2 }", "port 'to' has no field 'z'"],
  ["{ x: Null }", "port 'to' has nothing in its field 'x'"],
  ["[$nav.depth]", "port 'to' has a key inside a list or a map"],
  ["{ x: 1, x: 2 }", "port 'to' Map keys must be unique"],
])("%s is not sent: %s", (text, why) => {
  expect(() => kindOf(text)).toThrow(why);
});

test("a list of structs keeps every digit, and comes back as it was", () => {
  const list = { kind: TypeKind.LIST, element: { kind: TypeKind.OPTIONAL, element: point } };
  const places = create(TypeRefSchema, { kind: TypeKind.OPTIONAL, element: list });
  const text = "[{x: 50.123456789012, y: 1.0, depth: ~, speed: 2.0}, ~]";
  const back = toBinding("to", text, places, types);
  expect(portText(back, places, types)).toBe(text);
});

test("a label of an enum is written as a text, as it can be a word for nothing", () => {
  const mode = create(TypeRefSchema, { kind: TypeKind.ENUM, name: "example.Mode" });
  const modes: Types = new Map([["example.Mode", create(TypeDescriptorSchema, { labels: ["Transit", "Null"] })]]);
  const kind: Kind = { case: "enumValue", value: 1 };
  expect(portText(create(PortBindingSchema, { to: { case: "literal", value: { kind } } }), mode, modes)).toBe('"Null"');
});

test("an id is written as a text", () => {
  const kind: Kind = { case: "idValue", value: new Uint8Array(16) };
  const id = create(PortBindingSchema, { to: { case: "literal", value: { kind } } });
  expect(portText(id, undefined, types)).toBe('"00000000-0000-0000-0000-000000000000"');
});

test.each([
  ["+5", 5n],
  [".5", 0.5],
  ["9223372036854775807", 9223372036854775807n],
  ["99999999999999999999", 1e20],
  ["1e400", "1e400"],
  ["9".repeat(400), "9".repeat(400)],
  [".INF", Infinity],
  [".iNf", ".iNf"],
  [".NAN", NaN],
  [".Nan", ".Nan"],
  ["Null", undefined],
])("%s is read as the Core reads it", (text, value) => {
  const { to } = toBinding("to", `[${text}]`, undefined, types);
  expect(to.case === "literal" && to.value.kind.case === "listValue" && to.value.kind.value.items[0]!.kind.value).toBe(value);
});

test("a struct whose type is unknown is not sent", () => {
  expect(() => toBinding("to", "{ x: 1 }", undefined, types)).toThrow("cannot be read by this page");
});
