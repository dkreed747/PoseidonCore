export type Side = "beside" | "right" | "left";
export type Spot = { x: number; y: number; labelWidth: number; side: Side };
type Box = { left: number; right: number; y: number };

export const dotSize = 24;
const labelFromDot = dotSize / 2 + 2;

const clearly = 0.3;

export function sideFor(direction: number | undefined, before: Side): Side {
  if (direction === undefined) return "beside";
  const slant = Math.sin(2 * direction);
  if (Math.abs(slant) < clearly && before !== "beside") return before;
  return slant < 0 ? "left" : "right";
}

export function lineUp(spots: Spot[]) {
  const taken: Box[] = spots
    .map(({ x, y }) => ({ left: x - dotSize / 2, right: x + dotSize / 2, y }))
    .sort((a, b) => a.y - b.y);
  return spots.map(({ x, y, labelWidth, side }) => {
    const left = side === "left" ? x - labelFromDot - labelWidth : x + labelFromDot;
    const label = { left, right: left + labelWidth, y: side === "beside" ? y : y + dotSize };
    for (const box of taken) {
      const touches = box.left < label.right && label.left < box.right && Math.abs(box.y - label.y) < dotSize;
      if (touches) label.y = box.y + dotSize;
    }
    const below = taken.findIndex((box) => box.y > label.y);
    taken.splice(below < 0 ? taken.length : below, 0, label);
    return { right: left - x - labelFromDot, down: label.y - y };
  });
}
