import { memo, useMemo } from "react";
import type { GetFailureReply } from "./generated/poseidon/triton/v1/triton_pb";
import { KeyTable } from "./key-table";
import "./look-back.css";
import { type LookBack, type Moment, momentAt } from "./record";
import { runningLeaves, TreeView } from "./tree";
import { bareName, type Manifests, type Types } from "./value";

const seconds = (ms: number | bigint) => `${(Number(ms) / 1000).toFixed(1)} s`;

type Steps = { record: GetFailureReply; index: number; goTo: (ticksBeforeLast: number) => void };

function StepButtons({ record, index, goTo, when }: Steps & { when: string }) {
  const last = record.ticks.length - 1;
  const eventful = useMemo(
    () =>
      record.ticks.flatMap(({ root, changes }, i) =>
        i === 0 || root || changes.some(({ change }) => change.case !== "value") ? [i] : [],
      ),
    [record],
  );
  const step = (words: string, to = -1) => (
    <button disabled={to < 0 || to > last} onClick={() => goTo(last - to)}>
      {words}
    </button>
  );
  return (
    <div className="steps">
      {step("Change before", eventful.findLast((i) => i < index))}
      {step("Tick before", index - 1)}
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

function Happened({ happened, failed, isFirst }: Pick<Moment, "happened" | "failed"> & { isFirst: boolean }) {
  const again = failed.filter(({ path }) => !happened.some((one) => one.path === path));
  return (
    <section className="happened">
      <h3>{isFirst ? "Each node that this tick reached, the first of the record" : "What changed in this tick"}</h3>
      <ol>
        {happened.map(({ path, name, what, ports }, i) => (
          <li key={i}>
            {path && `node ${path} ${name} `}
            <b>{what}</b>
            {ports && <pre>{ports}</pre>}
          </li>
        ))}
        {again.map(({ path, type }) => (
          <li key={path}>
            node {path} {bareName(type)} <b>failure</b>, as in the tick before
          </li>
        ))}
      </ol>
      {!happened.length && !again.length && <p>No node changed.</p>}
    </section>
  );
}

export const Ticks = memo(({ record, index, goTo, manifests, types }: Steps & { manifests: Manifests; types: Types }) => {
  const moment = useMemo(() => momentAt(record, index, manifests, types), [record, index, manifests, types]);
  const { beforeFailureMs, root, statuses, reached, failed, happened, readings } = moment;
  const last = record.ticks.length - 1;
  const when = index === last ? "The tick in which it failed" : `${seconds(beforeFailureMs)} before the failure`;
  const running = runningLeaves(root, statuses);
  return (
    <>
      <div className="ticks">
        <p>
          <b>{when}</b>, of the last {seconds(record.ticks[0]!.beforeFailureMs)}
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
            marked={failed.length ? failed : running}
            words={failed.length ? "It failed at:" : running.length ? "Running then:" : "No behavior was running."}
          />
          <p className="legend">
            A filled node was running after this tick. A pale one was not reached in it, so its result is older.
          </p>
        </div>
        <Happened happened={happened} failed={failed} isFirst={index === 0} />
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
        <Ticks
          record={record}
          index={Math.max(0, record.ticks.length - 1 - ticksBeforeLast)}
          goTo={goTo}
          manifests={manifests}
          types={types}
        />
      )}
    </section>
  );
}
