import "@fontsource/overpass/400.css";
import "@fontsource/overpass/700.css";
import { StrictMode, useEffect, useState } from "react";
import { createRoot } from "react-dom/client";
import { headline, Panel } from "./panel";
import { Robot } from "./robot";
import "./style.css";
import { listen, takesAPlace } from "./triton";

const lookEveryMs = 500;

function useRobots() {
  const [robots] = useState(() => new Map<string, Robot>());
  const [connected, setConnected] = useState(true);
  const [, draw] = useState(0);
  useEffect(() => {
    const changed = () => draw((count) => count + 1);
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
  }, [robots]);
  return { robots: [...robots.values()], connected };
}

function Page() {
  const { robots, connected } = useRobots();
  const [chosenId, choose] = useState("");
  const chosen = robots.find(({ id }) => id === chosenId) ?? robots[0];
  const byName = robots.toSorted((a, b) => a.name.localeCompare(b.name));
  return (
    <>
      <nav>
        <h1>Poseidon C2</h1>
        {byName.map((robot) => (
          <button
            key={robot.id}
            title={robot.id}
            className={robot.silent ? "silent" : ""}
            aria-pressed={robot === chosen}
            onClick={() => choose(robot.id)}
          >
            {robot.name || robot.id.slice(0, 8)} <small>{headline(robot)}</small>
          </button>
        ))}
      </nav>
      {!connected && (
        <p className="alarm banner" role="alert">
          The program poseidon-c2 does not answer. Nothing on this page is live, and a stop does not reach any robot.
        </p>
      )}
      {chosen ? <Panel key={chosen.id} robot={chosen} /> : <main className="empty">No robot has been heard yet.</main>}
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
