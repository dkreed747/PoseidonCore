import { memo, useMemo } from "react";
import { Drawn } from "./drawn";
import type { GetFailureReply, NodeDefinition } from "./generated/poseidon/triton/v1/triton_pb";
import { KeyTable } from "./key-table";
import "./look-back.css";
import { type LookBack, type Moment, momentAt, ticksWithAChange } from "./record";
import { runningLeaves, TreeView } from "./tree";
import { bareName, type Manifests, type Types } from "./value";

const seconds = (ms: number | bigint) => `${(Number(ms) / 1000).toFixed(1)} s`;

type Steps = { record: GetFailureReply; index: number; goTo: (ticksBeforeLast: number) => void };

function StepButtons({ record, index, goTo, when }: Steps & { when: string }) {
  const last = record.ticks.length - 1;
  const eventful = useMemo(() => ticksWithAChange(record), [record]);
  const step = (words: string, to = -1) => (
    <button disabled={to < 0 || to > last} onClick={() => goTo(last - to)}>
      {words}
    </button>
  );
  return (
    <div className="steps">
      {step("Previous change", eventful.findLast((i) => i < index))}
      {step("Previous tick", index - 1)}
      <input
        type="range"
        aria-label="Tick"
        aria-valuetext={when}
        max={last}
        value={index}
        onChange={({ target }) => goTo(last - target.valueAsNumber)}
      />
      {step("Next tick", index + 1)}
      {step("Next change", eventful.find((i) => i > index))}
    </div>
  );
}

function Happened({ moment, isFirst }: { moment: Moment; isFirst: boolean }) {
  const { happened, wasEdited, failed } = moment;
  const again = failed && !happened.some(({ path }) => path === failed.path);
  return (
    <section className="happened">
      <h3>{isFirst ? "Each node that this tick reached, the first of the record" : "What changed in this tick"}</h3>
      <ol>
        {wasEdited && <li>The mission was edited.</li>}
        {happened.map(({ path, name, what, ports }, i) => (
          <li key={i}>
            {path && `node ${path} ${name} `}
            <b>{what}</b>
            {ports && <pre>{ports}</pre>}
          </li>
        ))}
        {again && (
          <li>
            node {failed.path} {bareName(failed.type)} <b>failure</b>, as in the tick before
          </li>
        )}
      </ol>
      {!wasEdited && !happened.length && !again && <p>No node changed.</p>}
    </section>
  );
}

function wordsFor({ failed, happened }: Moment, running: NodeDefinition[], isLast: boolean) {
  if (failed) return "It failed at:";
  if (isLast) {
    const why = happened.filter(({ path }) => !path).map(({ what }) => what);
    return ["No node failed the mission", ...why].join(": ");
  }
  return running.length ? "Running then:" : "No behavior was running.";
}

type Shown = Steps & { manifests: Manifests; types: Types };

export const Ticks = memo(({ record, index, goTo, manifests, types }: Shown) => {
  const moment = useMemo(() => momentAt(record, index, manifests, types), [record, index, manifests, types]);
  const { beforeFailureMs, root, statuses, reached, failed, readings } = moment;
  const last = record.ticks.length - 1;
  const when = index === last ? "The tick in which it failed" : `${seconds(beforeFailureMs)} before the failure`;
  const running = runningLeaves(root, statuses);
  return (
    <>
      <div className="ticks">
        <p>
          <b>{when}</b>
          {last > 0 ? `, of the last ${seconds(record.ticks[0]!.beforeFailureMs)}` : ", the only one of the record"}
        </p>
        <StepButtons record={record} index={index} goTo={goTo} when={when} />
      </div>
      <div className="details">
        <div className="tree">
          <TreeView
            root={root}
            manifests={manifests}
            types={types}
            statuses={statuses}
            reached={reached}
            marked={failed ? [failed] : running}
            words={wordsFor(moment, running, index === last)}
          />
          <p className="legend">
            A filled node was running after this tick. A pale one was not reached in it, so its result is older.
          </p>
        </div>
        <Happened moment={moment} isFirst={index === 0} />
      </div>
      <KeyTable rows={readings} types={types} isOld={false} />
    </>
  );
});

export function LookBackView({ lookBack, types, leave }: { lookBack: LookBack; types: Types; leave: () => void }) {
  const { record, manifests, isAsking, trouble, ticksBeforeLast, goTo } = lookBack;
  const failedAt = record && new Date(Number(record.failedAtNs / 1_000_000n)).toLocaleString();
  return (
    <section className="look-back">
      <header>
        <h3>
          {record
            ? `Looking back at ${record.mission}, revision ${record.revision}, which failed at ${failedAt}`
            : "Looking back at the last failure"}
        </h3>
        <button onClick={leave}>Back to now</button>
      </header>
      {isAsking && <p role="status">{record ? "Asking for what was before." : "Asking the robot."}</p>}
      {trouble && (
        <p role="status">
          {record && "What was before cannot be shown: "}
          {trouble}.
        </p>
      )}
      {record && (
        <Drawn key={String(record.failedAtNs)}>
          <Ticks
            record={record}
            index={Math.max(0, record.ticks.length - 1 - ticksBeforeLast)}
            goTo={goTo}
            manifests={manifests}
            types={types}
          />
        </Drawn>
      )}
    </section>
  );
}
