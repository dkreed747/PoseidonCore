import { useEffect, useState } from "react";
import type { Builder } from "./builder";
import { type SavedTree, TreeKind } from "./generated/poseidon/triton/v1/triton_pb";
import { shortKey } from "./value";

const isSubtree = ({ kind }: SavedTree) => kind === TreeKind.SUBTREE;

export const treeWords = (tree: SavedTree) =>
  [
    isSubtree(tree) && "a subtree",
    !tree.newest && "an older one",
    tree.revision > 1 && "edited since",
    !tree.hash.length && `does not compile on this robot: \`poseidon start ${tree.name}\` and the Core's log say why`,
  ]
    .filter(Boolean)
    .map((words) => `, ${words}`)
    .join("");

export function namesWith(trees: SavedTree[], wanted: string) {
  const found = trees.filter(({ name }) => name.toLowerCase().includes(wanted.toLowerCase()));
  const byName = [...Map.groupBy(found, ({ name }) => name)];
  return byName.sort(([, [a]], [, [b]]) => Number(isSubtree(a!)) - Number(isSubtree(b!)));
}

const Choices = ({ builder, trees }: { builder: Builder; trees: SavedTree[] }) =>
  trees.map((tree) => (
    <button key={tree.libraryId} disabled={!tree.hash.length || !!builder.busyWith} onClick={() => void builder.open(tree)}>
      {shortKey(tree)}
      <small>{treeWords(tree)}</small>
    </button>
  ));

export function Library({ builder, trees }: { builder: Builder; trees: SavedTree[] }) {
  const [wanted, setWanted] = useState("");
  useEffect(() => () => document.getElementById("open-saved")?.focus(), []);
  const found = namesWith(trees, wanted);
  return (
    <section
      className="library"
      aria-label="Saved on the robot"
      onKeyDown={({ key }) => key === "Escape" && builder.closeLibrary()}
    >
      <input
        type="search"
        aria-label="Find a mission"
        placeholder="Find a mission"
        autoFocus
        value={wanted}
        onChange={({ target }) => setWanted(target.value)}
      />
      {!found.length && <p>{trees.length ? "Nothing saved has that name." : "Nothing is saved on the robot."}</p>}
      {found.map(([name, ofName]) => {
        const older = ofName.filter(({ newest }) => !newest);
        return (
          <div key={name}>
            <Choices builder={builder} trees={ofName.filter(({ newest }) => newest)} />
            {older.length > 0 && (
              <details>
                <summary>
                  {older.length} older of {name}
                </summary>
                <Choices builder={builder} trees={older} />
              </details>
            )}
          </div>
        );
      })}
    </section>
  );
}
