import type { Viewport } from "@xyflow/react";
import type { NodeDefinition } from "./generated/poseidon/triton/v1/triton_pb";

export const directions = ["horizontal", "vertical"] as const;
export type Direction = (typeof directions)[number];
export type Placed = { node: NodeDefinition; parent?: string; x: number; y: number };

export const card = { width: 204, height: 50 };
const steps = {
  horizontal: { deeper: card.width + 36, beside: card.height + 14 },
  vertical: { deeper: card.height + 44, beside: card.width + 14 },
};

export function place(root: NodeDefinition, direction: Direction): Placed[] {
  const { deeper, beside } = steps[direction];
  const placed: Placed[] = [];
  let rows = 0;
  const visit = (node: NodeDefinition, depth: number, parent?: string): number => {
    const here: Placed = { node, parent, x: 0, y: 0 };
    placed.push(here);
    const below = node.children.map((child) => visit(child, depth + 1, node.path));
    const row = below.length ? (below[0]! + below.at(-1)!) / 2 : rows++;
    const [along, across] = [depth * deeper, row * beside];
    [here.x, here.y] = direction === "horizontal" ? [along, across] : [across, along];
    return row;
  };
  visit(root, 0);
  return placed;
}

const margin = 12;
const readableZoom = 0.55;

export type Size = { width: number; height: number };

function whole(placed: Placed[], window: Size): Viewport {
  const width = placed.reduce((most, { x }) => Math.max(most, x), 0) + card.width;
  const height = placed.reduce((most, { y }) => Math.max(most, y), 0) + card.height;
  const zoom = Math.min(1, (window.width - 2 * margin) / width, (window.height - 2 * margin) / height);
  return { x: (window.width - width * zoom) / 2, y: (window.height - height * zoom) / 2, zoom };
}

export function centered({ x, y }: Placed, window: Size): Viewport {
  return { x: (window.width - card.width) / 2 - x, y: (window.height - card.height) / 2 - y, zoom: 1 };
}

function isInView(at: Placed, window: Size, { x, y, zoom }: Viewport) {
  const left = x + at.x * zoom;
  const top = y + at.y * zoom;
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
