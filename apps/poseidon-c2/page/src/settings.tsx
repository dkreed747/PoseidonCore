import { type Ref, useEffect } from "react";
import { Icon } from "./icons";
import { courseLine, headingLine, historyLine } from "./map-settings";
import { type Setting, useSetting } from "./setting";
import "./settings.css";
import { theme } from "./theme";
import { treeDirection } from "./tree";

function Row<Choice extends string>({ label, hint, setting }: { label: string; hint?: string; setting: Setting<Choice> }) {
  const now = useSetting(setting);
  return (
    <div className="setting">
      <span>
        {label}
        {hint && <small>{hint}</small>}
      </span>
      <div className="choice" role="group" aria-label={label}>
        {setting.choices.map((choice) => (
          <button key={choice} aria-pressed={choice === now} onClick={() => setting.set(choice)}>
            {choice}
          </button>
        ))}
      </div>
    </div>
  );
}

export const SettingsButton = ({ ref, isOpen, toggle }: { ref: Ref<HTMLButtonElement>; isOpen: boolean; toggle: () => void }) => (
  <button ref={ref} className="plain" aria-expanded={isOpen} aria-label="Settings" title="Settings" onClick={toggle}>
    <Icon name="settings" />
  </button>
);

export function Settings({ close }: { close: () => void }) {
  useEffect(() => {
    const closeOnEscape = ({ key }: KeyboardEvent) => void (key === "Escape" && close());
    document.addEventListener("keydown", closeOnEscape);
    return () => document.removeEventListener("keydown", closeOnEscape);
  });
  return (
    <section className="settings-menu" aria-label="Settings">
      <h2>Settings</h2>
      <h3>Map</h3>
      <Row label="History line" hint="Where each robot has been since this page was opened" setting={historyLine} />
      <Row label="Heading line" hint="Where its bow points" setting={headingLine} />
      <Row label="Course line" hint="Where it will be after this time, if it goes on as now" setting={courseLine} />
      <h3>Page</h3>
      <Row label="Theme" setting={theme} />
      <Row label="Tree layout" setting={treeDirection} />
      <p>This browser remembers them.</p>
    </section>
  );
}
