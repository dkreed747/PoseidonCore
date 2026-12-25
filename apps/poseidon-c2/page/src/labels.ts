export type Spot = { x: number; y: number; labelWidth: number };
type Box = { left: number; right: number; y: number };

export const dotSize = 24;
const labelFromDot = dotSize / 2 + 2;

export function lineUp(spots: Spot[]) {
  const taken: Box[] = spots
    .map(({ x, y }) => ({ left: x - dotSize / 2, right: x + dotSize / 2, y }))
    .sort((a, b) => a.y - b.y);
  return spots.map(({ x, y, labelWidth }) => {
    const label = { left: x + labelFromDot, right: x + labelFromDot + labelWidth, y };
    for (const box of taken) {
      const touches = box.left < label.right && label.left < box.right && Math.abs(box.y - label.y) < dotSize;
      if (touches) label.y = box.y + dotSize;
    }
    const below = taken.findIndex((box) => box.y > label.y);
    taken.splice(below < 0 ? taken.length : below, 0, label);
    return label.y - y;
  });
}
