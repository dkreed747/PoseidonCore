import { isMap, isScalar, isSeq, type Pair, parseDocument, type Scalar } from "yaml";
import { allNodes, type Draft, type DraftNode, keyIn } from "./draft";
import { reason } from "./triton";

const keptAsTheyAre = ["role", "fallback", "interface"];

const textOf = (node: unknown) => (isScalar(node) ? ((node as Scalar).source ?? "") : "");

function entries(node: unknown, what: string, known: readonly string[] | "any") {
  if (!isMap(node)) throw new Error(`${what} is no map`);
  return node.items.map((pair: Pair) => {
    const name = textOf(pair.key);
    if (known !== "any" && !known.includes(name)) throw new Error(`${what} has '${name}', which this page does not know`);
    return { name, key: pair.key as Scalar, value: pair.value as Scalar };
  });
}

const partsOf = (node: unknown, what: string, known: readonly string[]) =>
  new Map(entries(node, what, known).map(({ name, value }) => [name, value]));

export function fromFile(file: string): Draft {
  const { contents, errors } = parseDocument(file, { prettyErrors: false });
  if (errors[0]) throw errors[0];
  let lastId = 0;

  const toNode = (yaml: unknown): DraftNode => {
    const parts = partsOf(yaml, "a node of the file", ["id", "type", "ports", "children"]);
    const id = Number(textOf(parts.get("id")));
    if (!(id > 0)) throw new Error("a node of the file has no id");
    lastId = Math.max(lastId, id);
    const ports = parts.has("ports") ? entries(parts.get("ports"), `ports of node ${id}`, "any") : [];
    const children: unknown = parts.get("children");
    if (parts.has("children") && !isSeq(children)) throw new Error(`children of node ${id} is no list`);
    return {
      id,
      type: textOf(parts.get("type")),
      ports: Object.fromEntries(
        ports.map(({ name, value }) => [name, file.slice(value.range![0], value.range![1]) || "~"]),
      ),
      children: isSeq(children) ? children.items.map(toNode) : [],
    };
  };

  const all = entries(contents, "the file", ["poseidon", "tree", "blackboard", "root", ...keptAsTheyAre]);
  const parts = new Map(all.map(({ name, value }) => [name, value]));
  if (textOf(parts.get("poseidon")) !== "1") throw new Error("the file is not of format 1");
  const sides = parts.has("interface") ? entries(parts.get("interface"), "the interface", ["inputs", "outputs"]) : [];
  const root = toNode(parts.get("root"));
  const ownPorts = new Map(
    sides.flatMap(({ value }) =>
      entries(value, "the interface", "any").map(({ name, value: port }) => {
        const type = isMap(port) ? port.get("type", true) : port;
        return [name, textOf(type)] as const;
      }),
    ),
  );
  const declared = new Map(
    parts.has("blackboard")
      ? entries(parts.get("blackboard"), "the blackboard", "any").map(({ name, value }) => [name, textOf(value)])
      : [],
  );
  const named = allNodes(root).flatMap(({ ports }) => Object.values(ports).flatMap((text) => keyIn(text) ?? []));
  return {
    name: textOf(parts.get("tree")),
    lastId,
    root,
    kept: all
      .filter(({ name }) => keptAsTheyAre.includes(name))
      .map(({ key, value }) => file.slice(key.range![0], value.range![1]).trimEnd())
      .join("\n"),
    ownPorts,
    declared,
    seen: new Map(),
    undeclared: new Set(named.filter((key) => !declared.has(key) && !ownPorts.has(key))),
  };
}

export function openFile(name: string, file: string) {
  try {
    return fromFile(file);
  } catch (error) {
    throw new Error(`${name} cannot be shown here, and stays as it is: ${reason(error)}`);
  }
}
