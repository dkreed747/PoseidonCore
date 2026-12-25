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

export const SettingsButton = ({ isOpen, toggle }: { isOpen: boolean; toggle: () => void }) => (
  <button className="plain" aria-expanded={isOpen} aria-label="Settings" title="Settings" onClick={toggle}>
    <Icon name="settings" />
  </button>
);

export const Settings = () => (
  <section className="settings-menu" aria-label="Settings">
    <h2>Settings</h2>
    <h3>Map</h3>
    <Row label="History line" hint="Where each robot has been" setting={historyLine} />
    <Row label="Heading line" hint="Where its bow points" setting={headingLine} />
    <Row label="Course line" hint="Where it will be after this time" setting={courseLine} />
    <h3>Page</h3>
    <Row label="Theme" setting={theme} />
    <Row label="Tree layout" setting={treeDirection} />
    <p>This browser remembers them.</p>
  </section>
);
