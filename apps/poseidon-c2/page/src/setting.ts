import { useSyncExternalStore } from "react";

export function recall(name: string) {
  try {
    return localStorage.getItem(name) ?? "";
  } catch {
    return "";
  }
}

export function remember(name: string, value: string) {
  try {
    localStorage.setItem(name, value);
  } catch {
    return;
  }
}

export class Setting<Choice extends string> {
  private readonly listeners = new Set<() => void>();
  private chosen: Choice;

  constructor(
    private readonly name: string,
    readonly choices: readonly Choice[],
    fallback: Choice,
  ) {
    this.chosen = choices.find((choice) => choice === recall(name)) ?? fallback;
  }

  readonly get = () => this.chosen;

  readonly set = (choice: Choice) => {
    this.chosen = choice;
    remember(this.name, choice);
    for (const heard of this.listeners) heard();
  };

  readonly follow = (heard: () => void) => {
    this.listeners.add(heard);
    return () => void this.listeners.delete(heard);
  };
}

export const useSetting = <Choice extends string>({ follow, get }: Setting<Choice>) => useSyncExternalStore(follow, get, get);
