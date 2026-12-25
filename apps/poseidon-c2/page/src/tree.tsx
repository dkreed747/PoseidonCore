import {
  BaseEdge,
  Controls,
  type Edge,
  type EdgeProps,
  getSmoothStepPath,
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
import { card, centered, corner, nextView, place, type Placed } from "./layout";
import "./tree.css";
import { bareName, kindWord, type Manifests, portsText, statusWord, type Types } from "./value";

type Statuses = ReadonlyMap<string, NodeStatus>;
export type Card = Node<{ name: string; kind: string; ports: string }, "card">;
type Tree = { root: NodeDefinition; manifests: Manifests; types: Types; statuses: Statuses };
type Marked = { marked: NodeDefinition[]; words: string };

const handles = [
  { type: "target" as const, position: Position.Left, x: 0, y: card.height / 2 },
  { type: "source" as const, position: Position.Right, x: card.width, y: card.height / 2 },
];

export const StatusContext = createContext<Statuses>(new Map());
export const ReachedContext = createContext<ReadonlySet<string> | undefined>(undefined);
const useStatus = (path: string) => statusWord(useContext(StatusContext).get(path));

export const CardView = memo(({ id, data: { name, kind, ports } }: NodeProps<Card>) => {
  const status = useStatus(id);
  const isPale = useContext(ReachedContext)?.has(id) === false;
  return (
    <div className={`card ${status}${isPale ? " pale" : ""}`} title={ports || undefined}>
      <Handle type="target" position={Position.Left} />
      <b>{name}</b>
      <small>
        {id} {kind} <em>{status}</em>
      </small>
      <Handle type="source" position={Position.Right} />
    </div>
  );
});

const LineView = memo(({ id, target, ...ends }: EdgeProps) => (
  <BaseEdge id={id} path={getSmoothStepPath(ends)[0]} className={useStatus(target)} />
));

const plainCards = { card: CardView };
const edgeTypes = { line: LineView };

type Focus = { id: number };
type Cards = { card: ComponentType<NodeProps<Card>> };
type Shape = Pick<Tree, "manifests" | "types"> & { cards: Cards; placed: Placed[]; wasMoved: RefObject<boolean> };

const Drawing = memo(({ placed, manifests, types, wasMoved, cards }: Shape) => {
  const nodes = useMemo(
    () =>
      placed.map((one): Card => {
        const { node } = one;
        const name = bareName(node.type);
        return {
          id: node.path,
          type: "card",
          position: corner(one),
          ...card,
          measured: card,
          handles,
          data: { name, kind: kindWord(manifests.get(name)?.kind), ports: portsText(node, manifests, types) },
        };
      }),
    [placed, manifests, types],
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
      <Controls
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

function useView(placed: Placed[], running?: string, focus?: Focus) {
  const { getViewport, setViewport, viewportInitialized } = useReactFlow();
  const width = useViewportStore((view) => view.width);
  const height = useViewportStore((view) => view.height);
  const wasMoved = useRef(false);
  const wasSet = useRef(false);
  const last = useRef("");
  const lastFocus = useRef(focus);
  useEffect(() => {
    if (focus !== lastFocus.current) wasMoved.current = false;
    lastFocus.current = focus;
    last.current = running ?? last.current;
    if (!viewportInitialized || !width || !height || wasMoved.current) return;
    void setViewport(nextView(placed, last.current, { width, height }, wasSet.current ? getViewport() : undefined));
    wasSet.current = true;
  }, [placed, running, focus, width, height, viewportInitialized, getViewport, setViewport]);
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

type View = Tree & Marked & { reached?: ReadonlySet<string>; cards?: Cards; focus?: Focus };

function TreeWithView(tree: View) {
  const { root, statuses, reached, manifests, types, marked, words, cards = plainCards, focus } = tree;
  const placed = useMemo(() => place(root), [root]);
  const { wasMoved, goTo } = useView(placed, focus ? String(focus.id) : marked[0]?.path, focus);
  return (
    <StatusContext value={statuses}>
      <MarkedNodes marked={marked} words={words} goTo={goTo} />
      <ReachedContext value={reached}>
        <div className="drawing">
          <Drawing placed={placed} manifests={manifests} types={types} wasMoved={wasMoved} cards={cards} />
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
