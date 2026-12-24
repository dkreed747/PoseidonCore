import { Component, type ReactNode } from "react";
import { KeyRole, Lease, MissionState } from "./generated/poseidon/triton/v1/triton_pb";
import type { Robot } from "./robot";
import { TreeView } from "./tree";
import { toText } from "./value";

export function age(ms: number) {
  if (ms < 1000) return "< 1 s";
  if (ms < 60_000) return `${(ms / 1000).toFixed(1)} s`;
  const minutes = Math.floor(ms / 60_000);
  return minutes < 60 ? `${minutes} min` : `${Math.floor(minutes / 60)} h ${minutes % 60} min`;
}
const clock = (at: Date) => at.toLocaleTimeString();
const lastHeard = ({ heardAt }: Robot) => (heardAt ? clock(heardAt) : "this page was opened");

function missionLine({ boot: { summary, missionTree } }: Robot) {
  if (!summary) return "";
  const name = missionTree?.libraryId === summary.libraryId ? missionTree.name : "";
  const words = `${name} ${MissionState[summary.state]?.toLowerCase() ?? `is in state ${summary.state}, which this page does not know`}`.trim();
  return summary.fallbackActive ? `${words}, the fallback tree is flying` : words;
}

export const headline = (robot: Robot) =>
  (robot.stopIsOpen ? "stop not confirmed, " : "") +
  (robot.silent ? `not heard since ${lastHeard(robot)}` : missionLine(robot));

function controlLine({ summary }: Robot) {
  if (!summary) return "";
  if (!summary.holder) return "nobody holds control";
  const lapsed = summary.lease === Lease.LAPSED ? ", who has gone silent" : "";
  return `control is with ${summary.holder}${lapsed}`;
}

function StopNotice({ robot }: { robot: Robot }) {
  if (robot.stopping === "confirmed") return <p role="status">Stop confirmed at {clock(robot.confirmedAt!)}.</p>;
  const why = robot.stopTrouble && `: ${robot.stopTrouble}`;
  return (
    <p className="alarm" role="alert">
      {robot.stopping === "sent"
        ? `The stop is not confirmed yet${why}. Still trying. The platform's own stop does not need this page.`
        : `The stop is not confirmed, and is not sent any more${why}. The robot may still be moving: use the platform's own stop, or press Stop again.`}
    </p>
  );
}

export const Disconnected = () => (
  <p className="alarm" role="alert">
    The program poseidon-c2 does not answer. Nothing on this page is live, and a stop does not reach any robot.
  </p>
);

function Notices({ robot }: { robot: Robot }) {
  const restartNote = robot.boot.mission?.restartNote;
  return (
    <div className="notices">
      {robot.silent ? (
        <p className="alarm">Not heard since {lastHeard(robot)}.{robot.summary && " What is below is the last that it said."}</p>
      ) : (
        robot.trouble && <p className="alarm">Not all of what is below is up to date: {robot.trouble}</p>
      )}
      {robot.restartedAt && <p>The Core restarted at {clock(robot.restartedAt)}.</p>}
      {restartNote && <p>{restartNote}</p>}
      {robot.summary?.state === MissionState.FAILED && !restartNote && (
        <p>Why the mission failed, node by node: <code>poseidon failure</code> says it.</p>
      )}
    </div>
  );
}

function Faults({ robot }: { robot: Robot }) {
  return (
    <section className="faults">
      <h3>Faults since the Core started: {robot.summary?.faultCount ?? 0}</h3>
      <ul>
        {robot.boot.faults.map(({ at, node, description }, i) => (
          <li key={robot.boot.faults.length - i}>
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

function LiveTree({ robot }: { robot: Robot }) {
  const { tree, treeId, treeIsGone, live, manifests } = robot.boot;
  if (!tree?.root) return treeIsGone && <p className="tree">The tree that flew is not saved any more.</p>;
  const wasEdited = robot.treeWasEditedSince;
  return (
    <section className={robot.silent || robot.trouble ? "tree old" : "tree"}>
      <h3>
        {live.isFallback ? `The fallback tree, ${tree.name}` : `The mission tree, ${tree.name}`}
        {wasEdited && ", edited after it ended: this is how it is now, without its results"}
        {!robot.flies && !wasEdited && ", as it was when it ended"}
      </h3>
      <Drawn key={treeId}>
        <TreeView
          root={tree.root}
          manifests={manifests}
          types={robot.types}
          statuses={robot.statuses}
          isHeard={!robot.silent}
        />
      </Drawn>
      <p className="legend">
        A filled node {robot.silent ? "ran when last heard" : "runs now"}. An outlined one shows how it last ended, which
        may be long ago. Idle was stopped before it ended, and a node without a word was not asked yet.
      </p>
    </section>
  );
}

function Values({ robot }: { robot: Robot }) {
  const now = performance.now();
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

export class Drawn extends Component<{ children: ReactNode }, { trouble?: string }> {
  override state: { trouble?: string } = {};
  static getDerivedStateFromError = (error: unknown) => ({ trouble: String(error) });
  override render() {
    if (this.state.trouble === undefined) return this.props.children;
    return <p className="alarm empty">This part of the page cannot be shown: {this.state.trouble}. Stop still works.</p>;
  }
}

export function Panel({ robot, connected }: { robot: Robot; connected: boolean }) {
  return (
    <main>
      <header>
        {!connected && <Disconnected />}
        <div className="robot">
          <div>
            <h2>{robot.name || robot.id}</h2>
            <p className={robot.summary?.fallbackActive ? "mission alarm" : "mission"}>
              {missionLine(robot)}
              {robot.summary && robot.silent && ", when last heard"}
            </p>
            <p>
              {controlLine(robot)}
              {robot.boot.mission?.role && `, its role is ${robot.boot.mission.role}`}
            </p>
          </div>
          <button className="stop" onClick={() => void robot.stop()}>
            Stop {robot.name}
          </button>
        </div>
        {robot.stopping && <StopNotice robot={robot} />}
      </header>
      <Drawn>
        <Notices robot={robot} />
        <LiveTree robot={robot} />
        <div className="details">
          <Values robot={robot} />
          <Faults robot={robot} />
        </div>
      </Drawn>
    </main>
  );
}
