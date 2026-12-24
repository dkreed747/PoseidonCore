import type { NodeDefinition } from "./generated/poseidon/triton/v1/triton_pb";

export type Placed = { node: NodeDefinition; parent?: string; depth: number; row: number };

export function place(root: NodeDefinition): Placed[] {
  const placed: Placed[] = [];
  let rows = 0;
  const visit = (node: NodeDefinition, depth: number, parent?: string): number => {
    const here: Placed = { node, parent, depth, row: 0 };
    placed.push(here);
    const below = node.children.map((child) => visit(child, depth + 1, node.path));
    here.row = below.length ? (below[0]! + below.at(-1)!) / 2 : rows++;
    return here.row;
  };
  visit(root, 0);
  return placed;
}
