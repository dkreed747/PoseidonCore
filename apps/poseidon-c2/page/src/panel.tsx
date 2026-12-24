import { KeyRole, Lease, MissionState } from "./generated/poseidon/triton/v1/triton_pb";
import type { Robot } from "./robot";
import { toText } from "./value";

const age = (ms: number) => (ms < 1000 ? "< 1 s" : `${(ms / 1000).toFixed(1)} s`);
const clock = (at: Date | number) => new Date(at).toLocaleTimeString();

function missionLine({ summary, mission }: Robot) {
  if (!summary) return "";
  const name = mission?.libraryId === summary.libraryId ? mission.name : "";
  const words = `${name} ${MissionState[summary.state].toLowerCase()}`.trim();
  return summary.fallbackActive ? `${words}, the fallback tree is flying` : words;
}

export const headline = (robot: Robot) =>
  robot.silent ? `not heard since ${clock(robot.heardAt)}` : missionLine(robot);

function controlLine({ summary }: Robot) {
  if (!summary?.holder) return "nobody holds control";
  const lapsed = summary.lease === Lease.LAPSED ? ", who has gone silent" : "";
  return `control is with ${summary.holder}${lapsed}`;
}

function Notices({ robot }: { robot: Robot }) {
  const restartNote = robot.mission?.restartNote;
  return (
    <>
      {robot.stopping && (
        <p className="alarm" role="alert">
          {robot.stopping === "sent"
            ? "The stop is not confirmed yet. Still trying. The platform's own stop works without the Core."
            : "The stop is not confirmed, and is not sent any more. The robot may still be moving: use the platform's own stop, or press Stop again."}
        </p>
      )}
      {robot.silent ? (
        <p className="alarm">
          Not heard since {clock(robot.heardAt)}. What is below is the last that it said.
        </p>
      ) : (
        robot.trouble && <p className="alarm">The values are not up to date: {robot.trouble}</p>
      )}
      {robot.restartedAt && <p className="alarm">The Core restarted at {clock(robot.restartedAt)}.</p>}
      {restartNote && <p>{restartNote}</p>}
    </>
  );
}

function Faults({ robot }: { robot: Robot }) {
  return (
    <section className="faults">
      <h3>Faults since the Core started: {robot.summary?.faultCount ?? 0}</h3>
      <ul>
        {robot.faults.map(({ at, node, description }, i) => (
          <li key={robot.faults.length - i}>
            <time>{clock(at)}</time> {node && `node ${node}: `}
            {description}
          </li>
        ))}
      </ul>
      {robot.faultsNotListed > 0 && (
        <p>{robot.faultsNotListed} not listed: this page did not hear them, or they are older. The Core's log has them.</p>
      )}
    </section>
  );
}

function Values({ robot }: { robot: Robot }) {
  const now = Date.now();
  return (
    <table className={robot.silent ? "old" : ""}>
      <thead>
        <tr>
          <th>Key</th>
          <th>Value</th>
          <th>Age</th>
        </tr>
      </thead>
      <tbody>
        {robot.readings.map(({ spec, value, writtenAt }) => (
          <tr key={spec.name} title={spec.description} className={value ? "" : "none"}>
            <th scope="row">
              {spec.name}
              {spec.role === KeyRole.COMMAND && <small> command</small>}
            </th>
            <td>{value ? toText(value, spec.type, robot.types) : "no value"}</td>
            <td>{writtenAt !== undefined && age(now - writtenAt)}</td>
          </tr>
        ))}
      </tbody>
    </table>
  );
}

export function Panel({ robot }: { robot: Robot }) {
  return (
    <main>
      <header>
        <div>
          <h2>{robot.name || robot.id}</h2>
          <p className="mission">
            {missionLine(robot)}
            {robot.silent && ", when last heard"}
          </p>
          <p>
            {controlLine(robot)}
            {robot.mission?.role && `, its role is ${robot.mission.role}`}
          </p>
        </div>
        <button className="stop" onClick={() => void robot.stop()}>
          Stop {robot.name}
        </button>
      </header>
      <div className="notices">
        <Notices robot={robot} />
      </div>
      <div className="details">
        <Values robot={robot} />
        <Faults robot={robot} />
      </div>
    </main>
  );
}
