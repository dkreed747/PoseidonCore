import type { Viewport } from "@xyflow/react";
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

export const card = { width: 190, height: 44 };
const columnWidth = card.width + 32;
const rowHeight = card.height + 12;
const margin = 12;
const readableZoom = 0.6;

export type Size = { width: number; height: number };

export const corner = ({ depth, row }: Placed) => ({ x: depth * columnWidth, y: row * rowHeight });

function whole(placed: Placed[], window: Size): Viewport {
  const corners = placed.map(corner);
  const width = corners.reduce((most, { x }) => Math.max(most, x), 0) + card.width;
  const height = corners.reduce((most, { y }) => Math.max(most, y), 0) + card.height;
  const zoom = Math.min(1, (window.width - 2 * margin) / width, (window.height - 2 * margin) / height);
  return { x: (window.width - width * zoom) / 2, y: (window.height - height * zoom) / 2, zoom };
}

export function centered(at: Placed, window: Size): Viewport {
  const { x, y } = corner(at);
  return { x: (window.width - card.width) / 2 - x, y: (window.height - card.height) / 2 - y, zoom: 1 };
}

function isInView(at: Placed, window: Size, { x, y, zoom }: Viewport) {
  const left = x + corner(at).x * zoom;
  const top = y + corner(at).y * zoom;
  return (
    left >= 0 && top >= 0 && left + card.width * zoom <= window.width && top + card.height * zoom <= window.height
  );
}

export function nextView(placed: Placed[], path: string, window: Size, now?: Viewport): Viewport {
  const all = whole(placed, window);
  if (all.zoom >= readableZoom) return all;
  const at = placed.find(({ node }) => node.path === path) ?? placed[0]!;
  return now && isInView(at, window, now) ? now : centered(at, window);
}
