import "@fontsource-variable/inter";
import { StrictMode, useEffect, useRef, useState } from "react";
import { createRoot } from "react-dom/client";
import { Drawn } from "./drawn";
import { MissionState } from "./generated/poseidon/triton/v1/triton_pb";
import { Icon } from "./icons";
import { type Choice, MapView } from "./map";
import { Disconnected, headline, Panel } from "./panel";
import { Robot } from "./robot";
import { recall, useSetting } from "./setting";
import { Settings, SettingsButton } from "./settings";
import "./style.css";
import { theme } from "./theme";
import { isRobotId, listen, me, takesAPlace } from "./triton";

const lookEveryMs = 500;
const robotsAreHeardWithinMs = 2000;
const inAddress = location.hash.slice(1);
const robotInAddress = isRobotId(inAddress) ? inAddress : undefined;

me.name = recall("name");

const byName = (a: Robot, b: Robot) => a.name.localeCompare(b.name) || a.id.localeCompare(b.id);

function useRobots() {
  const [, draw] = useState(0);
  const [connected, setConnected] = useState(true);
  const [changed] = useState(() => () => draw((count) => count + 1));
  const [robots] = useState(
    () => new Map(robotInAddress ? [[robotInAddress, new Robot(robotInAddress, changed)]] : []),
  );
  useEffect(() => {
    const close = listen((id, heard) => {
      let robot = robots.get(id);
      if (!robot) {
        robot = new Robot(id, changed);
        robots.set(id, robot);
      }
      robot.hear(heard);
    }, setConnected);
    const looks = setInterval(() => {
      for (const robot of robots.values()) void robot.look();
      changed();
    }, lookEveryMs);
    return () => {
      close();
      clearInterval(looks);
    };
  }, [robots, changed]);
  return { robots: [...robots.values()].sort(byName), connected };
}

function ThemeButton() {
  const other = useSetting(theme) === "dark" ? "light" : "dark";
  return (
    <button className="plain" aria-label={`Change to the ${other} theme`} title={`Change to the ${other} theme`} onClick={() => theme.set(other)}>
      <Icon name={other === "dark" ? "moon" : "sun"} />
    </button>
  );
}

function Page() {
  const { robots, connected } = useRobots();
  const [isSetting, setIsSetting] = useState(false);
  const settingsButton = useRef<HTMLButtonElement>(null);
  const closeSettings = () => {
    setIsSetting(false);
    settingsButton.current?.focus();
  };
  const [choice, setChoice] = useState<Choice>({ id: robotInAddress, showOnMap: true });
  const chosenId = choice.id;
  const choose = (next: Choice) => {
    history.replaceState(null, "", `#${next.id}`);
    setChoice(next);
  };
  const first = robots[0]?.id;
  useEffect(() => {
    if (chosenId || !first) return;
    const wait = setTimeout(() => choose({ id: first, showOnMap: true }), Math.max(0, robotsAreHeardWithinMs - performance.now()));
    return () => clearTimeout(wait);
  }, [chosenId, first]);
  const chosen = robots.find(({ id }) => id === chosenId);
  return (
    <>
      <header>
        <img src="/icon.svg" alt="" />
        <h1>Poseidon C2</h1>
        <div className="tools">
          <SettingsButton ref={settingsButton} isOpen={isSetting} toggle={() => setIsSetting(!isSetting)} />
          <ThemeButton />
        </div>
      </header>
      {isSetting && <Settings close={closeSettings} />}
      <nav aria-label="Robots">
        {robots.map((robot) => (
          <button
            key={robot.id}
            title={robot.id}
            className={robot.needsAttention ? "alarmed" : robot.flies ? "flying" : robot.summary?.state === MissionState.FAILED ? "failed" : ""}
            aria-pressed={robot === chosen}
            onClick={() => choose({ id: robot.id, showOnMap: true })}
          >
            {robot.name || robot.id.slice(0, 8)} <small>{headline(robot)}</small>
          </button>
        ))}
      </nav>
      <Drawn>
        <MapView robots={robots} choice={choice} choose={choose} />
      </Drawn>
      {chosen ? (
        <Panel key={chosen.id} robot={chosen} connected={connected} />
      ) : (
        <main className="empty">
          {!connected && <Disconnected />}
          {!robots.length && "No robot has been heard since this page was opened."}
        </main>
      )}
    </>
  );
}

const root = createRoot(document.getElementById("page")!);
while (!(await takesAPlace())) {
  root.render(
    <main className="empty">
      Poseidon C2 is open in as many tabs as this browser has connections for. With one more, a stop might not get
      through. Close one of them, and this page goes on by itself.
    </main>,
  );
  await new Promise((resume) => setTimeout(resume, 1000));
}
root.render(
  <StrictMode>
    <Page />
  </StrictMode>,
);
