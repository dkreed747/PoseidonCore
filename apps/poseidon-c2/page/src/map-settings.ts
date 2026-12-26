import { Setting } from "./setting";

const minutes = (count: number) => count * 60_000;

const historyChoices = { off: 0, "5 min": minutes(5), "30 min": minutes(30), all: Infinity };
const courseChoices = { off: 0, "30 s": minutes(0.5), "1 min": minutes(1), "5 min": minutes(5) };
const words = <Words extends string>(choices: Record<Words, number>) => Object.keys(choices) as Words[];

export const historyLine = new Setting("historyLine", words(historyChoices), "all");
export const courseLine = new Setting("courseLine", words(courseChoices), "1 min");
export const headingLine = new Setting("headingLine", ["off", "on"], "on");

const lines = { history: historyLine, heading: headingLine, course: courseLine };

export function linesOff() {
  const off = Object.entries(lines).flatMap(([name, { get }]) => (get() === "off" ? [name] : []));
  return off.length ? `The ${new Intl.ListFormat("en-GB").format(off)} lines are off. ` : "";
}

export const historyMs = () => historyChoices[historyLine.get()];
export const courseMs = () => courseChoices[courseLine.get()];
