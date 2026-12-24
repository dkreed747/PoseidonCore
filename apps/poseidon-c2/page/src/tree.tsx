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
} from "@xyflow/react";
import "@xyflow/react/dist/base.css";
import { createContext, memo, type RefObject, useContext, useEffect, useMemo, useRef, useState } from "react";
import {
  type NodeDefinition,
  NodeStatus,
} from "./generated/poseidon/triton/v1/triton_pb";
import { place } from "./layout";
import "./tree.css";
import { bareName, kindWord, type Manifests, portsText, statusWord, type Types } from "./value";

type Statuses = ReadonlyMap<string, NodeStatus>;
type Card = Node<{ name: string; kind: string; ports: string }, "card">;
type Tree = { root: NodeDefinition; manifests: Manifests; types: Types; statuses: Statuses };

const width = 190;
const height = 44;
const columnWidth = width + 32;
const rowHeight = height + 12;
const nodesInOneView = 60;
const handles = [
  { type: "target" as const, position: Position.Left, x: 0, y: height / 2 },
  { type: "source" as const, position: Position.Right, x: width, y: height / 2 },
];

export const StatusContext = createContext<Statuses>(new Map());
const useStatus = (path: string) => statusWord(useContext(StatusContext).get(path));

const wholeTree = { padding: 0.05, maxZoom: 1 };
const isSmall = (nodes: number) => nodes <= nodesInOneView;
export const firstView = (nodes: number, startAt: string[]) =>
  isSmall(nodes) ? wholeTree : { ...wholeTree, nodes: startAt.map((id) => ({ id })), minZoom: 0.4 };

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

type Shape = Omit<Tree, "statuses"> & { startAt: string[]; wasMoved: RefObject<boolean> };

const Drawing = memo(({ root, manifests, types, startAt, wasMoved }: Shape) => {
  const placed = useMemo(() => place(root), [root]);
  const { fitView } = useReactFlow();
  useEffect(() => {
    if (isSmall(placed.length) && !wasMoved.current) void fitView(wholeTree);
  }, [placed, fitView, wasMoved]);
  const nodes = useMemo(
    () =>
      placed.map(({ node, depth, row }): Card => {
        const name = bareName(node.type);
        return {
          id: node.path,
          type: "card",
          position: { x: depth * columnWidth, y: row * rowHeight },
          width,
          height,
          measured: { width, height },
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
      fitView
      fitViewOptions={firstView(placed.length, startAt)}
      onMoveStart={(byHand) => {
        if (byHand) wasMoved.current = true;
      }}
    >
      <Controls
        showInteractive={false}
        fitViewOptions={wholeTree}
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

function RunningNow({ running, wasMoved }: { running: NodeDefinition[]; wasMoved: RefObject<boolean> }) {
  const { fitView } = useReactFlow();
  const goTo = (id: string) => {
    wasMoved.current = true;
    void fitView({ nodes: [{ id }], maxZoom: 1 });
  };
  return (
    <p className="running-now">
      {running.length ? "Running now:" : "No behavior is running."}
      {running.map(({ type, path }) => (
        <button key={path} onClick={() => goTo(path)}>
          {bareName(type)} <small>{path}</small>
        </button>
      ))}
    </p>
  );
}

export function TreeView({ statuses, ...tree }: Tree) {
  const running = runningLeaves(tree.root, statuses);
  const [startAt] = useState(() => (running.length ? running : [tree.root]).map(({ path }) => path));
  const wasMoved = useRef(false);
  return (
    <ReactFlowProvider>
      <StatusContext value={statuses}>
        <RunningNow running={running} wasMoved={wasMoved} />
        <div className="drawing">
          <Drawing {...tree} startAt={startAt} wasMoved={wasMoved} />
        </div>
      </StatusContext>
    </ReactFlowProvider>
  );
}
