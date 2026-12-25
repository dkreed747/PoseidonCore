import type { ReactNode } from "react";

const drawings = {
  settings: <path d="M4 7h9m6 0h1M4 17h1m6 0h9M16 4.500a2.500 2.500 0 1 0 0 5 2.500 2.500 0 0 0 0-5zM8 14.500a2.500 2.500 0 1 0 0 5 2.500 2.500 0 0 0 0-5z" />,
  sun: <path d="M12 8a4 4 0 1 0 0 8 4 4 0 0 0 0-8zM12 2v2m0 16v2M4.9 4.9l1.4 1.4m11.4 11.4 1.4 1.4M2 12h2m16 0h2M4.9 19.1l1.4-1.4M17.7 6.3l1.4-1.4" />,
  moon: <path d="M20 14.5A8.5 8.5 0 0 1 9.5 4 8.5 8.5 0 1 0 20 14.5z" />,
  horizontal: <path d="M3 9h6v6H3zM15 3h6v6h-6zM15 15h6v6h-6zM9 12h3m3-6h-3v12h3" />,
  vertical: <path d="M9 3h6v6H9zM3 15h6v6H3zM15 15h6v6h-6zM12 9v3m-6 3v-3h12v3" />,
  success: <path d="M5 12.500l5 5 9-10.500" />,
  failure: <path d="M6 6l12 12M18 6L6 18" />,
  composite: <path d="M4 12h5m0 0c4 0 3-6 7-6h4M9 12h11M9 12c4 0 3 6 7 6h4" />,
  decorator: <path d="M12 3l9 9-9 9-9-9z" />,
  condition: <path d="M9 9a3 3 0 1 1 4.5 2.6c-1 .6-1.5 1.200-1.500 2.400m0 3.500v.1" />,
  action: <path d="M7 4.500v15l12-7.500z" />,
  subtree: <path d="M4 4h16v16H4zM9 9h6v6H9z" />,
  Sequence: <path d="M4 12h16m-6-6 6 6-6 6" />,
  Fallback: <path d="M4 5h6v6h6v6h5m-4-4 4 4-4 4" />,
  Parallel: <path d="M4 7h15m-4-4 4 4-4 4M4 17h15m-4-4 4 4-4 4" />,
} satisfies Record<string, ReactNode>;

export type IconName = keyof typeof drawings;

const composites = ["Sequence", "Fallback", "Parallel"] as const;
const kinds = ["composite", "decorator", "condition", "action", "subtree"] as const;

export function iconOf(type: string, kind: string): IconName {
  const composite = kind === "composite" && composites.find((name) => name === type);
  return composite || (kinds.find((name) => name === kind) ?? "action");
}

export const Icon = ({ name }: { name: IconName }) => (
  <svg className={`icon ${name}`} viewBox="0 0 24 24" aria-hidden="true">
    {drawings[name]}
  </svg>
);
