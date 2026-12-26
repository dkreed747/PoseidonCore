import { create } from "@bufbuild/protobuf";
import { expect, test } from "vitest";
import { SavedTreeSchema, TreeKind } from "./generated/poseidon/triton/v1/triton_pb";
import { namesWith } from "./library";

test("a mission is found by a part of its name in any case, before the subtrees", () => {
  const trees = [
    { name: "DriftFor", kind: TreeKind.SUBTREE },
    { name: "drift", kind: TreeKind.MISSION },
    { name: "drift", kind: TreeKind.MISSION },
    { name: "home", kind: TreeKind.MISSION },
  ].map((tree) => create(SavedTreeSchema, tree));
  const found = (wanted: string) => namesWith(trees, wanted).map(([name, { length }]) => [name, length]);
  expect(found("DRI")).toEqual([["drift", 2], ["DriftFor", 1]]);
  expect(found("")).toHaveLength(3);
  expect(found("dive")).toEqual([]);
});
