import { create, type MessageInitShape } from "@bufbuild/protobuf";
import { expect, test } from "vitest";
import {
  KeyRole,
  KeySpecSchema,
  PortDirection,
  PortSpecSchema,
  TypeDescriptorSchema,
  TypeKind,
  type TypeRefSchema,
} from "./generated/poseidon/triton/v1/triton_pb";
import { offers } from "./offers";

type Type = MessageInitShape<typeof TypeRefSchema>;
const { TELEMETRY, COMMAND } = KeyRole;
const float: Type = { kind: TypeKind.FLOAT };
const maybeFloat: Type = { kind: TypeKind.OPTIONAL, element: float };
const mode: Type = { kind: TypeKind.ENUM, name: "example.Mode" };
const types = new Map([["example.Mode", create(TypeDescriptorSchema, { name: "example.Mode", labels: ["slow", "fast"] })]]);
const keys = [
  { name: "level", type: float, role: TELEMETRY },
  { name: "goal", type: float, role: COMMAND },
  { name: "maybe", type: maybeFloat, role: COMMAND },
  { name: "mode", type: mode, role: COMMAND },
].map((key) => create(KeySpecSchema, key));
const own = new Map([["found", "float"]]);
const offered = (direction: PortDirection, type: Type) =>
  offers(create(PortSpecSchema, { direction, type }), types, keys, own);

test("an input is offered each key that it can read, also the mission's own", () => {
  expect(offered(PortDirection.INPUT, float)).toEqual(["$level", "$goal", "$found"]);
  expect(offered(PortDirection.INPUT, maybeFloat)).toEqual(["$level", "$goal", "$maybe", "$found"]);
});

test("an output is offered only keys of its very type that a mission may write", () => {
  expect(offered(PortDirection.OUTPUT, float)).toEqual(["$goal"]);
  expect(offered(PortDirection.OUTPUT, maybeFloat)).toEqual(["$maybe"]);
  expect(offered(PortDirection.OUTPUT, mode)).toEqual(["$mode"]);
});

test("an input is offered the words that its type has", () => {
  expect(offered(PortDirection.INPUT, mode)).toEqual(["slow", "fast", "$mode"]);
  expect(offered(PortDirection.INPUT, { kind: TypeKind.BOOL })).toEqual(["true", "false"]);
});
