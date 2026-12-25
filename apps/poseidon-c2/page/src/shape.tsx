import type { IconName } from "./icons";
import { card } from "./layout";

const { width, height } = card;
const slant = 14;
const step = 15;

const composites: Partial<Record<IconName, (inset: number) => string>> = {
  Sequence: (i) => `M${i} ${i}H${width - slant - i / 2}L${width - i} ${height / 2}L${width - slant - i / 2} ${height - i}H${i}Z`,
  Fallback: (i) =>
    `M${i} ${i}H${width - 2 * step - i}V${height / 3 + i / 2}H${width - step - i}V${(2 * height) / 3 + i / 2}H${width - i}V${height - i}H${i}Z`,
  Parallel: (i) => `M${slant + i} ${i}H${width - i}L${width - slant - i} ${height - i}H${i}Z`,
};
const rounded = (radius: number) => (i: number) => {
  const r = radius - i;
  const corner = (x: number, y: number) => `a${r} ${r} 0 0 1 ${x} ${y}`;
  return `M${i + r} ${i}H${width - i - r}${corner(r, r)}V${height - i - r}${corner(-r, r)}H${i + r}${corner(-r, -r)}V${i + r}${corner(r, -r)}Z`;
};
const box = rounded(10);
const pill = rounded(height / 2);

export function Shape({ icon, isComposite }: { icon: IconName; isComposite: boolean }) {
  const outline = composites[icon] ?? (icon === "condition" ? pill : box);
  return (
    <svg className="shape" viewBox={`0 0 ${width} ${height}`} aria-hidden="true">
      <path className="inside" d={outline(isComposite ? 5 : 1.5)} />
      <path className="outline" d={outline(1.5)} />
      <path className="turning" d={outline(1.5)} pathLength={100} />
    </svg>
  );
}
