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
import { createContext, memo, type ReactNode, type RefObject, useContext, useEffect, useMemo, useRef, useState } from "react";
import {
  type NodeDefinition,
  NodeStatus,
} from "./generated/poseidon/triton/v1/triton_pb";
import { card, centered, corner, nextView, place, type Placed } from "./layout";
import "./tree.css";
import { bareName, kindWord, type Manifests, portsText, statusWord, type Types } from "./value";

type Statuses = ReadonlyMap<string, NodeStatus>;
type Card = Node<{ name: string; kind: string; ports: string }, "card">;
type Tree = { root: NodeDefinition; manifests: Manifests; types: Types; statuses: Statuses; isHeard: boolean };

const handles = [
  { type: "target" as const, position: Position.Left, x: 0, y: card.height / 2 },
  { type: "source" as const, position: Position.Right, x: card.width, y: card.height / 2 },
];

export const StatusContext = createContext<Statuses>(new Map());
const useStatus = (path: string) => statusWord(useContext(StatusContext).get(path));

export const CardView = memo(({ id, data: { name, kind, ports } }: NodeProps<Card>) => {
  const status = useStatus(id);
  return (
    <div className={`card ${status}`} title={ports}>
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

const nodeTypes = { card: CardView };
const edgeTypes = { line: LineView };

type Shape = Pick<Tree, "manifests" | "types"> & { placed: Placed[]; wasMoved: RefObject<boolean>; children: ReactNode };

const Drawing = memo(({ placed, manifests, types, wasMoved, children }: Shape) => {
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
      nodeTypes={nodeTypes}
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
      {children}
    </ReactFlow>
  );
});

export function runningLeaves(root: NodeDefinition, statuses: Statuses): NodeDefinition[] {
  if (!root.children.length) return statuses.get(root.path) === NodeStatus.RUNNING ? [root] : [];
  return root.children.flatMap((child) => runningLeaves(child, statuses));
}

function KeepInView({ placed, path, wasMoved }: { placed: Placed[]; path: string; wasMoved: RefObject<boolean> }) {
  const { getViewport, setViewport, viewportInitialized } = useReactFlow();
  const width = useViewportStore((view) => view.width);
  const height = useViewportStore((view) => view.height);
  const wasSet = useRef(false);
  useEffect(() => {
    if (!viewportInitialized || !width || !height || wasMoved.current) return;
    void setViewport(nextView(placed, path, { width, height }, wasSet.current ? getViewport() : undefined));
    wasSet.current = true;
  }, [placed, path, width, height, viewportInitialized, getViewport, setViewport, wasMoved]);
  return null;
}

function RunningNow({ running, isHeard, goTo }: { running: NodeDefinition[]; isHeard: boolean; goTo: (path: string) => void }) {
  return (
    <p className="running-now">
      {running.length ? (isHeard ? "Running now:" : "Ran when last heard:") : "No behavior is running."}
      {running.map(({ type, path }) => (
        <button key={path} onClick={() => goTo(path)}>
          {bareName(type)} <small>{path}</small>
        </button>
      ))}
    </p>
  );
}

function TreeWithView({ root, statuses, manifests, types, isHeard }: Tree) {
  const placed = useMemo(() => place(root), [root]);
  const running = runningLeaves(root, statuses);
  const [path, setPath] = useState(root.path);
  const now = running[0]?.path ?? path;
  if (now !== path) setPath(now);
  const wasMoved = useRef(false);
  const { setViewport } = useReactFlow();
  const window = useRef<HTMLDivElement>(null);
  const goTo = (to: string) => {
    const at = placed.find(({ node }) => node.path === to);
    if (!at || !window.current) return;
    wasMoved.current = false;
    void setViewport(centered(at, { width: window.current.clientWidth, height: window.current.clientHeight }));
  };
  const view = useMemo(() => <KeepInView placed={placed} path={path} wasMoved={wasMoved} />, [placed, path]);
  return (
    <StatusContext value={statuses}>
      <RunningNow running={running} isHeard={isHeard} goTo={goTo} />
      <div className="drawing" ref={window}>
        <Drawing placed={placed} manifests={manifests} types={types} wasMoved={wasMoved}>
          {view}
        </Drawing>
      </div>
    </StatusContext>
  );
}

export const TreeView = (tree: Tree) => (
  <ReactFlowProvider>
    <TreeWithView {...tree} />
  </ReactFlowProvider>
);
