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
import { createContext, memo, useContext, useMemo, useState } from "react";
import {
  type NodeDefinition,
  NodeKind,
  type NodeManifest,
  NodeStatus,
} from "./generated/poseidon/triton/v1/triton_pb";
import { place } from "./layout";
import "./tree.css";
import { toText, type Types } from "./value";

export type Manifests = ReadonlyMap<string, NodeManifest>;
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

const StatusContext = createContext<Statuses>(new Map());
const useStatus = (path: string) => {
  const status = useContext(StatusContext).get(path);
  return status === undefined ? "" : (NodeStatus[status]?.toLowerCase() ?? `status ${status}`);
};

const bareName = (type: string) => type.split("@")[0]!;

export function portsText({ type, ports }: NodeDefinition, manifests: Manifests, types: Types) {
  const specs = manifests.get(bareName(type))?.ports ?? [];
  return ports
    .map(({ port, to }) => {
      if (to.case === "key") return `${port}: $${to.value}`;
      return `${port}: ${toText(to.value, specs.find(({ name }) => name === port)?.type, types)}`;
    })
    .join("\n");
}

const CardView = memo(({ id, data: { name, kind, ports } }: NodeProps<Card>) => {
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

type Drawn = Omit<Tree, "statuses"> & { startAt: NodeDefinition[] };

const Drawing = memo(({ root, manifests, types, startAt }: Drawn) => {
  const placed = useMemo(() => place(root), [root]);
  const nodes = useMemo(
    () =>
      placed.map(({ node, depth, row }): Card => {
        const name = bareName(node.type);
        const kind = manifests.get(name)?.kind;
        return {
          id: node.path,
          type: "card",
          position: { x: depth * columnWidth, y: row * rowHeight },
          width,
          height,
          measured: { width, height },
          handles,
          data: { name, kind: kind ? NodeKind[kind].toLowerCase() : "", ports: portsText(node, manifests, types) },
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
      fitViewOptions={{
        padding: 0.05,
        maxZoom: 1,
        ...(placed.length > nodesInOneView && { nodes: startAt.map(({ path }) => ({ id: path })), minZoom: 0.4 }),
      }}
    >
      <Controls showInteractive={false} fitViewOptions={{ padding: 0.05, maxZoom: 1 }} />
    </ReactFlow>
  );
});

export function runningLeaves(root: NodeDefinition, statuses: Statuses): NodeDefinition[] {
  if (!root.children.length) return statuses.get(root.path) === NodeStatus.RUNNING ? [root] : [];
  return root.children.flatMap((child) => runningLeaves(child, statuses));
}

function RunningNow({ running }: { running: NodeDefinition[] }) {
  const { fitView } = useReactFlow();
  return (
    <p className="running-now">
      {running.length ? "Running now:" : "No behavior is running."}
      {running.map(({ type, path }) => (
        <button key={path} onClick={() => void fitView({ nodes: [{ id: path }], maxZoom: 1 })}>
          {bareName(type)} <small>{path}</small>
        </button>
      ))}
    </p>
  );
}

export function TreeView({ statuses, ...tree }: Tree) {
  const running = runningLeaves(tree.root, statuses);
  const [startAt] = useState(running.length ? running : [tree.root]);
  return (
    <ReactFlowProvider>
      <StatusContext value={statuses}>
        <RunningNow running={running} />
        <div className="drawing">
          <Drawing {...tree} startAt={startAt} />
        </div>
      </StatusContext>
    </ReactFlowProvider>
  );
}
