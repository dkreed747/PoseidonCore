import type { NodeProps } from "@xyflow/react";
import { createContext, type DragEvent, memo, useContext, useMemo, useState } from "react";
import { type Builder, nodeOf, type Piece } from "./builder";
import "./builder.css";
import { type Draft, find, portLines, toDefinition, type Where } from "./draft";
import { NodeKind, type NodeManifest, PortDirection, type PortSpec, TypeKind } from "./generated/poseidon/triton/v1/triton_pb";
import { Icon, iconOf } from "./icons";
import { offers } from "./offers";
import type { Robot } from "./robot";
import { Library, treeWords } from "./library";
import { useSetting } from "./setting";
import { type Card, CardView, treeDirection, TreeView } from "./tree";
import { bareName, kindWord, shortKey, shortType, toText, type Types, typeText } from "./value";

const pieceFormat = "application/x-poseidon-node";
const kinds = [NodeKind.COMPOSITE, NodeKind.DECORATOR, NodeKind.CONDITION, NodeKind.ACTION, NodeKind.SUBTREE];
const edgeWords = {
  horizontal: { before: "on its upper edge", after: "on its lower edge" },
  vertical: { before: "on its left edge", after: "on its right edge" },
};
const noStatuses = new Map();

const drag = (piece: Piece) => (event: DragEvent) => {
  event.stopPropagation();
  event.dataTransfer.setData(pieceFormat, JSON.stringify(piece));
};
const isPiece = ({ dataTransfer }: DragEvent) => dataTransfer.types.includes(pieceFormat);
const dropped = ({ dataTransfer }: DragEvent): Piece => JSON.parse(dataTransfer.getData(pieceFormat));

export function whereOn({ currentTarget, clientX, clientY }: Pick<DragEvent, "currentTarget" | "clientX" | "clientY">): Where {
  const { left, top, width, height } = currentTarget.getBoundingClientRect();
  const part = treeDirection.get() === "horizontal" ? (clientY - top) / height : (clientX - left) / width;
  if (part < 0.3) return "before";
  return part > 0.7 ? "after" : "inside";
}

type Editing = { builder: Builder; draft: Draft; chosen: number; wrong: ReadonlySet<string> };
const EditingContext = createContext<Editing | undefined>(undefined);

const EditCard = memo((props: NodeProps<Card>) => {
  const { builder, draft, chosen, wrong } = useContext(EditingContext)!;
  const [where, setWhere] = useState<Where>();
  const id = Number(props.id);
  const isChosen = chosen === id;
  const node = find(draft.root, id);
  return (
    <div
      className={`edit-card nopan ${where ?? ""} ${isChosen ? "chosen" : ""} ${wrong.has(props.id) ? "wrong" : ""}`}
      title={node && portLines(node).join("\n")}
      role="button"
      tabIndex={0}
      aria-pressed={isChosen}
      draggable
      onClick={() => builder.choose(id)}
      onKeyDown={({ key }) => {
        if (key === "Enter" || key === " ") builder.choose(id);
        if (key === "Delete") builder.remove(id);
      }}
      onDragStart={drag({ id })}
      onDragOver={(event) => {
        if (!isPiece(event)) return;
        event.preventDefault();
        setWhere(whereOn(event));
      }}
      onDragLeave={() => setWhere(undefined)}
      onDrop={(event) => {
        event.preventDefault();
        setWhere(undefined);
        if (isPiece(event)) builder.place(dropped(event), id, whereOn(event));
      }}
    >
      <CardView {...props} />
    </div>
  );
});
const editCards = { card: EditCard };

function Palette({ builder }: { builder: Builder }) {
  const [wanted, setWanted] = useState("");
  const nodes = [...builder.manifests.values()].filter(({ type }) => type.toLowerCase().includes(wanted.toLowerCase()));
  const group = (kind: NodeKind, ofKind: NodeManifest[]) =>
    ofKind.length > 0 && (
      <section key={kind}>
        <h4>{kindWord(kind)}</h4>
        {ofKind.map(({ type, description }) => (
          <button key={type} title={description} draggable onDragStart={drag({ type })} onClick={() => builder.place({ type })}>
            <Icon name={iconOf(type, kindWord(kind))} />
            <span>{type}</span>
          </button>
        ))}
      </section>
    );
  return (
    <div className="palette">
      <input
        type="search"
        aria-label="Find a node"
        placeholder="Find a node"
        value={wanted}
        onChange={({ target }) => setWanted(target.value)}
      />
      {kinds.map((kind) => group(kind, nodes.filter((node) => node.kind === kind)))}
    </div>
  );
}

function leftOut({ fallback, type }: PortSpec, types: Types) {
  if (fallback.case === "defaultValue") return toText(fallback.value, type, types);
  if (fallback.case === "defaultKey") return `$${fallback.value}`;
  return type?.kind === TypeKind.OPTIONAL ? "~" : "";
}

function shape({ type }: PortSpec, types: Types) {
  const inside = type?.element ?? type;
  const fields = types.get(inside?.name ?? "")?.fields ?? [];
  return fields.length ? `{ ${fields.map((field) => `${field.name}: ${typeText(field.type)}`).join(", ")} }` : "";
}

type PortProps = { spec: PortSpec; text: string; set: (text: string) => void; robot: Robot };

function PortField({ spec, text, set, robot: { types, readings, builder } }: PortProps) {
  const isOutput = spec.direction === PortDirection.OUTPUT;
  const { ownKeys, draft } = builder;
  const key = text.trim().slice(1);
  const isNew = isOutput && ownKeys.has(key) && !draft.declared.has(key);
  const list = `offers-${spec.name}`;
  return (
    <label>
      <b>{spec.name}</b> <small>{`${isOutput ? "output, " : ""}${typeText(spec.type)} ${shape(spec, types)}`}</small>
      <input
        value={text}
        list={list}
        spellCheck={false}
        placeholder={leftOut(spec, types) || (isOutput ? "$key to write it to" : "needed")}
        onChange={({ target }) => set(target.value)}
        onBlur={builder.leaveField}
      />
      <datalist id={list}>
        {offers(spec, types, readings.map((reading) => reading.spec), new Map([...draft.ownPorts, ...ownKeys])).map((offer) => (
          <option key={offer} value={offer} />
        ))}
      </datalist>
      {isNew && <em>{text.trim()} is a new key of this mission.</em>}
      <small>{spec.description}</small>
    </label>
  );
}

function ChosenNode({ robot }: { robot: Robot }) {
  const { builder } = robot;
  const node = find(builder.draft.root, builder.chosen);
  if (!node) return <p>Choose a node to see its ports.</p>;
  const manifest = builder.manifests.get(bareName(node.type));
  const listed = new Set(manifest?.ports.map(({ name }) => name));
  const unlisted = Object.keys(node.ports).filter((name) => !listed.has(name));
  return (
    <div key={node.id} className="ports">
      <h4>
        {shortType(node.type)} <small>{node.id}</small>
      </h4>
      <p>{manifest?.description}</p>
      <button onClick={() => builder.remove(node.id)}>
        Take away{node.children.length > 0 && " with everything below"}
      </button>
      {manifest?.ports.map((spec) => (
        <PortField
          key={spec.name}
          spec={spec}
          text={node.ports[spec.name] ?? ""}
          set={(text) => builder.setPort(node.id, spec.name, text)}
          robot={robot}
        />
      ))}
      {unlisted.map((name) => (
        <label key={name}>
          <b>{name}</b> <small>
            {manifest ? `not a port of the ${bareName(node.type)} that the robot has now` : `the robot has no ${bareName(node.type)}`}
          </small>
          <input
            value={node.ports[name]}
            spellCheck={false}
            onChange={({ target }) => builder.setPort(node.id, name, target.value)}
            onBlur={builder.leaveField}
          />
        </label>
      ))}
    </div>
  );
}

function standing({ comesFrom, isChanged, isSaved }: Builder) {
  if (!comesFrom) return "";
  const which = `${shortKey(comesFrom)}${treeWords(comesFrom)}`;
  if (isSaved) return `This is ${which}, as it is saved.`;
  const what = isChanged ? `Not saved. This comes from ${which}.` : `This is ${which}. Save it to start it.`;
  return comesFrom.revision > 1 ? `${what} The edits that the robot has of it are not in this draft.` : what;
}

function OpenedNotice({ builder }: { builder: Builder }) {
  const { hasReplaced, draft } = builder;
  const { kept, declared } = draft;
  const alsoIn = [kept, ...[...declared].map(([key, type]) => `$${key}: ${type}`)].filter(Boolean);
  return (
    <>
      {hasReplaced && <p>Undo brings back the draft that was here.</p>}
      {alsoIn.length > 0 && (
        <details open>
          <summary>Also in the file, and saved as it is</summary>
          <pre>{alsoIn.join("\n")}</pre>
        </details>
      )}
    </>
  );
}

function verdict({ draft, refusals, isChecked, checkTrouble }: Builder) {
  if (!draft.root) return "";
  if (isChecked) return refusals.length ? "The robot cannot fly this yet:" : "The robot can fly this.";
  return checkTrouble ? `The robot did not check this: ${checkTrouble}.` : "Asking the robot.";
}

export function BuilderView({ robot }: { robot: Robot }) {
  const { builder, types, trouble } = robot;
  const { draft, refusals, manifests, chosen, isSaved, busyWith } = builder;
  const edges = edgeWords[useSetting(treeDirection)];
  const root = useMemo(() => draft.root && toDefinition(draft.root), [draft.root]);
  const wrong = useMemo(() => builder.wrongNodes, [refusals]);
  const editing = useMemo(() => ({ builder, draft, chosen, wrong }), [builder, draft, chosen, wrong]);
  const cannot = !!busyWith || robot.silent || !robot.isMine;
  return (
    <section className="builder">
      <header>
        <label>
          Mission{" "}
          <input value={draft.name} maxLength={64} spellCheck={false} onChange={({ target }) => builder.rename(target.value)} onBlur={builder.leaveField} />
        </label>
        <button disabled={!!busyWith || !root} onClick={builder.startOver}>
          New
        </button>
        <button
          aria-expanded={!!builder.library}
          id="open-saved"
          disabled={robot.silent || !manifests.size}
          onClick={() => (builder.library ? builder.closeLibrary() : void builder.browse())}
        >
          {busyWith === "list" || busyWith === "open" ? "Opening" : "Open"}
        </button>
        <button disabled={!builder.canUndo} onClick={builder.undo}>
          Undo
        </button>
        <button disabled={cannot || !root || isSaved} onClick={() => void builder.save()}>
          {busyWith === "save" ? "Saving" : "Save"}
        </button>
        <button disabled={cannot || !isSaved || robot.stopping === "sent"} onClick={() => void robot.startBuilt()}>
          {busyWith === "start" ? "Starting" : `Start on ${robot.name}`}
        </button>
        <button onClick={robot.backToNow}>Back to now</button>
      </header>
      <p role="status">
        {!robot.isMine && "To save and start, take control first. "}
        {standing(builder)}
      </p>
      {builder.trouble && (
        <div role="alert">
          <p className="alarm">{builder.trouble}</p>
          {builder.canSaveAllTheSame && (
            <button disabled={cannot} onClick={() => void builder.saveAllTheSame()}>
              Save all the same
            </button>
          )}
        </div>
      )}
      {builder.library && <Library builder={builder} trees={builder.library} />}
      <OpenedNotice builder={builder} />
      <div className="bench">
        <Palette builder={builder} />
        <div className="tree">
          {root ? (
            <EditingContext value={editing}>
              <TreeView
                root={root}
                manifests={manifests}
                types={types}
                statuses={noStatuses}
                marked={[]}
                words={verdict(builder)}
                cards={editCards}
                focus={builder.focus}
              />
            </EditingContext>
          ) : (
            <p
              className="first"
              onDragOver={(event) => isPiece(event) && event.preventDefault()}
              onDrop={(event) => {
                event.preventDefault();
                if (isPiece(event)) builder.place(dropped(event));
              }}
            >
              {manifests.size
                ? "Drag the first node here, or click on it."
                : `Asking the robot for its nodes${trouble && `: ${trouble}`}.`}
            </p>
          )}
          <ul className="refusals">
            {refusals.map((line, i) => {
              const id = nodeOf(line);
              return <li key={i}>{id ? <button onClick={() => builder.choose(Number(id))}>{line}</button> : line}</li>;
            })}
          </ul>
          <p className="legend">
            Drop a node on another one to put it inside, {edges.before} to put it before, or {edges.after} to put
            it after. A click adds a node to the chosen one.
          </p>
        </div>
        <ChosenNode robot={robot} />
      </div>
    </section>
  );
}
