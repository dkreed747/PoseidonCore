import {
  Background,
  BaseEdge,
  Controls,
  type Edge,
  type EdgeProps,
  getBezierPath,
  Handle,
  type Node,
  type NodeProps,
  Position,
  ReactFlow,
  ReactFlowProvider,
  useReactFlow,
  useViewportStore,
} from "@xyflow/react";
import "@xyflow/react/dist/base.css";
import { type ComponentType, createContext, memo, type RefObject, useContext, useEffect, useMemo, useRef } from "react";
import {
  type NodeDefinition,
  NodeStatus,
} from "./generated/poseidon/triton/v1/triton_pb";
import { Icon, iconOf } from "./icons";
import { card, centered, type Direction, directions, nextView, place, type Placed } from "./layout";
import { Setting, useSetting } from "./setting";
import { Shape } from "./shape";
import "./tree.css";
import { bareName, kindWord, type Manifests, portsText, statusWord, type Types } from "./value";

export type Statuses = ReadonlyMap<string, NodeStatus>;
export type Card = Node<{ name: string; kind: string; ports: string }, "card">;
type Tree = { root: NodeDefinition; manifests: Manifests; types: Types; statuses: Statuses };
type Marked = { marked: NodeDefinition[]; words: string };

export const treeDirection = new Setting("treeDirection", directions, "horizontal");

const handles = {
  horizontal: [
    { type: "target" as const, position: Position.Left, x: 0, y: card.height / 2 },
    { type: "source" as const, position: Position.Right, x: card.width, y: card.height / 2 },
  ],
  vertical: [
    { type: "target" as const, position: Position.Top, x: card.width / 2, y: 0 },
    { type: "source" as const, position: Position.Bottom, x: card.width / 2, y: card.height },
  ],
};

export const StatusContext = createContext<Statuses>(new Map());
export const ReachedContext = createContext<ReadonlySet<string> | undefined>(undefined);
const useStatus = (path: string) => statusWord(useContext(StatusContext).get(path));

export const CardView = memo(({ id, data: { name, kind, ports }, targetPosition, sourcePosition }: NodeProps<Card>) => {
  const status = useStatus(id);
  const icon = iconOf(name, kind);
  const isComposite = kind === "composite";
  const isPale = useContext(ReachedContext)?.has(id) === false;
  return (
    <div className={`card ${icon} ${isComposite ? "composite " : ""}${status}${isPale ? " pale" : ""}`} title={ports || undefined}>
      <Shape icon={icon} isComposite={isComposite} />
      <Handle type="target" position={targetPosition!} />
      <span className="kind">
        <Icon name={icon} />
      </span>
      <b>{name}</b>
      <small>
        {id} {kind} <em>{status}</em>
      </small>
      {(status === "success" || status === "failure") && (
        <span className="result">
          <Icon name={status} />
        </span>
      )}
      <Handle type="source" position={sourcePosition!} />
    </div>
  );
});

const LineView = memo(({ id, target, ...ends }: EdgeProps) => (
  <BaseEdge id={id} path={getBezierPath(ends)[0]} className={useStatus(target)} />
));

const plainCards = { card: CardView };
const edgeTypes = { line: LineView };

type Focus = { id: number };
type Cards = { card: ComponentType<NodeProps<Card>> };
type DrawingProps = Pick<Tree, "manifests" | "types"> & { direction: Direction; cards: Cards; placed: Placed[]; wasMoved: RefObject<boolean> };

const Drawing = memo(({ placed, direction, manifests, types, wasMoved, cards }: DrawingProps) => {
  const nodes = useMemo(
    () =>
      placed.map((one): Card => {
        const { node, x, y } = one;
        const name = bareName(node.type);
        return {
          id: node.path,
          type: "card",
          position: { x, y },
          ...card,
          measured: card,
          handles: handles[direction],
          targetPosition: handles[direction][0]!.position,
          sourcePosition: handles[direction][1]!.position,
          data: { name, kind: kindWord(manifests.get(name)?.kind), ports: portsText(node, manifests, types) },
        };
      }),
    [placed, direction, manifests, types],
  );
  const edges = useMemo(
    () =>
      placed.flatMap(({ node: { path }, parent }): Edge[] =>
        parent === undefined ? [] : [{ id: path, source: parent, target: path, type: "line" }],
      ),
    [placed],
  );
  return (
    <ReactFlow
      nodes={nodes}
      edges={edges}
      nodeTypes={cards}
      edgeTypes={edgeTypes}
      nodesDraggable={false}
      nodesConnectable={false}
      nodesFocusable={false}
      edgesFocusable={false}
      elementsSelectable={false}
      zoomOnScroll={false}
      preventScrolling={false}
      onlyRenderVisibleElements
      minZoom={0.02}
      onMoveStart={(byHand) => {
        if (byHand) wasMoved.current = true;
      }}
    >
      <Background gap={20} size={1.5} />
      <Controls
        position="top-left"
        orientation="horizontal"
        showInteractive={false}
        fitViewOptions={{ padding: 0.05, maxZoom: 1 }}
        onZoomIn={() => (wasMoved.current = true)}
        onZoomOut={() => (wasMoved.current = true)}
        onFitView={() => (wasMoved.current = false)}
      />
    </ReactFlow>
  );
});

export function runningLeaves(root: NodeDefinition, statuses: Statuses): NodeDefinition[] {
  if (!root.children.length) return statuses.get(root.path) === NodeStatus.RUNNING ? [root] : [];
  return root.children.flatMap((child) => runningLeaves(child, statuses));
}

function useView(placed: Placed[], direction: Direction, running?: string, focus?: Focus) {
  const { getViewport, setViewport, viewportInitialized } = useReactFlow();
  const width = useViewportStore((view) => view.width);
  const height = useViewportStore((view) => view.height);
  const wasMoved = useRef(false);
  const wasSet = useRef(false);
  const last = useRef("");
  const lastFocus = useRef(focus);
  const lastDirection = useRef(direction);
  useEffect(() => {
    if (focus !== lastFocus.current) wasMoved.current = false;
    if (direction !== lastDirection.current) wasMoved.current = wasSet.current = false;
    lastFocus.current = focus;
    lastDirection.current = direction;
    last.current = running ?? last.current;
    if (!viewportInitialized || !width || !height || wasMoved.current) return;
    void setViewport(nextView(placed, last.current, { width, height }, wasSet.current ? getViewport() : undefined));
    wasSet.current = true;
  }, [placed, direction, running, focus, width, height, viewportInitialized, getViewport, setViewport]);
  const goTo = (path: string) => {
    wasMoved.current = false;
    void setViewport(centered(placed.find(({ node }) => node.path === path)!, { width, height }));
  };
  return { wasMoved, goTo };
}

function MarkedNodes({ marked, words, goTo }: Marked & { goTo: (path: string) => void }) {
  return (
    <p className="marked">
      {words}
      {marked.map(({ type, path }) => (
        <button key={path} onClick={() => goTo(path)}>
          {bareName(type)} <small>{path}</small>
        </button>
      ))}
    </p>
  );
}

const DirectionChoice = ({ now }: { now: Direction }) => (
  <div className="choice" role="group" aria-label="Layout of the tree">
    {directions.map((direction) => (
      <button key={direction} aria-pressed={direction === now} onClick={() => treeDirection.set(direction)}>
        <Icon name={direction} />
        {direction === "horizontal" ? "Horizontal" : "Vertical"}
      </button>
    ))}
  </div>
);

type View = Tree & Marked & { reached?: ReadonlySet<string>; cards?: Cards; focus?: Focus };

function TreeWithView(tree: View) {
  const { root, statuses, reached, manifests, types, marked, words, cards = plainCards, focus } = tree;
  const direction = useSetting(treeDirection);
  const placed = useMemo(() => place(root, direction), [root, direction]);
  const { wasMoved, goTo } = useView(placed, direction, focus ? String(focus.id) : marked[0]?.path, focus);
  return (
    <StatusContext value={statuses}>
      <div className="tree-head">
        <MarkedNodes marked={marked} words={words} goTo={goTo} />
        <DirectionChoice now={direction} />
      </div>
      <ReachedContext value={reached}>
        <div className={`drawing ${direction}`}>
          <Drawing placed={placed} direction={direction} manifests={manifests} types={types} wasMoved={wasMoved} cards={cards} />
        </div>
      </ReachedContext>
    </StatusContext>
  );
}

export const TreeView = (tree: View) => (
  <ReactFlowProvider>
    <TreeWithView {...tree} />
  </ReactFlowProvider>
);
