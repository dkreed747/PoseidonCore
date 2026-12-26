import { useMemo } from "react";
import { Bench } from "./builder-view";
import { type Change, effectOf, nodeWords } from "./changes";
import { allNodes } from "./draft";
import type { FlightEdit } from "./flight-edit";
import "./flight-edit.css";
import type { Robot } from "./robot";
import type { Statuses } from "./tree";

const clock = (at: Date) => at.toLocaleTimeString();
const count = (many: number, word: string) => `${many} ${word}${many === 1 ? "" : "s"}`;

function changeWords(change: Change) {
  const { node } = change;
  const below = allNodes(node).length - 1;
  const withBelow = below ? `, with ${count(below, "node")} below it` : "";
  if (change.what === "gone") return `${nodeWords(node)} is taken away${withBelow}.`;
  if (change.what === "new") {
    const before = change.parent.children[change.place - 1];
    const where = before ? `after ${nodeWords(before)}` : "first";
    return `${nodeWords(node)} is new in ${nodeWords(change.parent)}, ${where}${withBelow}.`;
  }
  const ports = change.ports.map(({ port, was, now }) => `${port} from ${was || "left out"} to ${now || "left out"}`);
  return `${nodeWords(node)}: ${ports.join(", ")}.`;
}

function Changes({ edit, changes, statuses }: { edit: FlightEdit; changes: Change[]; statuses: Statuses }) {
  return (
    <ul className="changes" aria-label="Changes that are not sent">
      {changes.map((change) => {
        const { words, stops } = effectOf(change, statuses, edit.manifests);
        return (
          <li key={`${change.what} ${change.node.id}`}>
            <button onClick={() => edit.choose(change.node.id)}>{changeWords(change)}</button>{" "}
            {words && <span className={stops ? "stops" : ""}>{words}</span>}
          </li>
        );
      })}
    </ul>
  );
}

function standingWords({ base, standing, changes, busyWith, isUnconfirmed }: FlightEdit, isSilent: boolean) {
  if (standing === "none" || standing === "reading") return "Reading what flies now.";
  if (standing !== "flies") return changes.length ? "Your changes:" : "";
  const { name, revision } = base!.tree;
  const flew = `The robot flew ${name} at revision ${revision} when it last answered`;
  if (!changes.length) return isSilent ? `${flew}.` : `This is ${name} as it flies now, revision ${revision}.`;
  if (isSilent || busyWith === "send" || isUnconfirmed) return `${flew}, without these changes:`;
  return `The robot flies ${name} at revision ${revision}, without these changes until you send them:`;
}

function sentWords({ base, sent, standing, isUnconfirmed }: FlightEdit) {
  if (isUnconfirmed) return `The last edit is not confirmed, so the robot may fly it.${standing === "flies" ? " If it is sent again it still counts once." : ""}`;
  if (!sent?.revision || base?.tree.libraryId !== sent.base.tree.libraryId) return "";
  if (!sent.live && base.left) return `${base.tree.name} had ended before the edit came. The robot keeps the edit, and the next start flies it.`;
  const since = standing === "ended" ? " The mission has ended since, and the next start flies the edit." : "";
  return `The robot took your edit at ${clock(sent.at!)}.${since}`;
}

const askWords = "The mission was changed on the robot, maybe by your last edit. Send asks the robot again, and it cannot count twice.";
const troubleWords = {
  ended: "The mission does not fly any more, so nothing can be sent to it.",
  other: "Another mission, or another revision of it, flies now, so these changes cannot be sent. Drop them to edit what flies now.",
  changed: "The mission was changed on the robot since you began, so these changes cannot be sent. Drop them to edit what flies now. This is new there:",
};

function Overtaken({ edit }: { edit: FlightEdit }) {
  const { standing, changesOfOthers } = edit;
  if (standing !== "ended" && standing !== "other" && standing !== "changed") return null;
  return (
    <div role="alert">
      <p className="alarm">{edit.mayBeOurs ? askWords : troubleWords[standing]}</p>
      {changesOfOthers.length > 0 && (
        <ul className="changes">
          {changesOfOthers.map((change) => (
            <li key={`${change.what} ${change.node.id}`}>{changeWords(change)}</li>
          ))}
        </ul>
      )}
    </div>
  );
}

export function FlightEditView({ robot }: { robot: Robot }) {
  const { flightEdit: edit, statuses } = robot;
  const { base, draft, sent, busyWith, standing } = edit;
  const changes = useMemo(() => edit.changes, [edit, base, draft]);
  const marks = useMemo(() => {
    const isNew = new Set(changes.flatMap(({ what, node }) => (what === "new" ? allNodes(node) : [])));
    return new Map([...changes.map(({ node }) => node), ...isNew].map((node) => [node.id, isNew.has(node) ? "new" : "changed"]));
  }, [changes]);
  const known = useMemo(() => new Set(base ? allNodes(base.root).map(({ id }) => String(id)) : []), [base]);
  const shown = useMemo(
    () => new Map(standing === "flies" && !robot.silent ? [...statuses].filter(([path]) => known.has(path)) : []),
    [statuses, known, standing, robot.silent],
  );
  const isAlarm = edit.isUnconfirmed || (sent?.live === false && !!base?.left);
  return (
    <section className="builder">
      <header>
        <h3>Edit of the mission that flies</h3>
        <button disabled={!edit.canUndo} onClick={edit.undo}>
          Undo
        </button>
        <button disabled={!edit.canDrop} onClick={edit.drop}>
          Drop the changes
        </button>
        <button className="send" disabled={!edit.canSend || robot.silent || !robot.isMine} onClick={() => void edit.send()}>
          {busyWith === "send" ? "Sending" : edit.mayBeOurs ? "Send again" : changes.length ? `Send ${count(changes.length, "change")}` : "Send"}
        </button>
        <button onClick={robot.backToNow}>Back to now</button>
      </header>
      <p role="status" className={isAlarm ? "alarm" : ""}>
        {sentWords(edit)}
      </p>
      {edit.trouble && (
        <p className="alarm" role="alert">
          {edit.trouble}
        </p>
      )}
      <Overtaken edit={edit} />
      <p>
        {!robot.isMine && "To send, take control first. "}
        {standingWords(edit, robot.silent)}
      </p>
      {changes.length > 0 && <Changes edit={edit} changes={changes} statuses={shown} />}
      <Bench robot={robot} editor={edit} marks={marks} statuses={shown}>
        <p className="first">{edit.trouble || "Reading what flies now."}</p>
      </Bench>
      <p className="legend">
        All changes go out as one edit, which the robot takes whole or not at all. A node that you move is a new one for
        the robot, and starts from its beginning. The saved mission stays as it is, but the next start flies the edit too.
      </p>
    </section>
  );
}
