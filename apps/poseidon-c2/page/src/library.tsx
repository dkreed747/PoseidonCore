import type { Builder } from "./builder";
import { type SavedTree, TreeKind } from "./generated/poseidon/triton/v1/triton_pb";
import { shortKey } from "./value";

export const treeWords = ({ kind, newest, byHand, revision, hash }: SavedTree) =>
  [
    kind === TreeKind.SUBTREE && "a subtree",
    !newest && "an older one",
    byHand && "written by hand",
    revision !== 1 && "edited since",
    !hash.length && "not usable on this robot",
  ]
    .filter(Boolean)
    .map((words) => `, ${words}`)
    .join("");

const Choices = ({ builder, trees }: { builder: Builder; trees: SavedTree[] }) =>
  trees.map((tree) => (
    <button key={tree.libraryId} disabled={!tree.hash.length || !!builder.busyWith} onClick={() => void builder.open(tree)}>
      {shortKey(tree)}
      <small>{treeWords(tree)}</small>
    </button>
  ));

export function Library({ builder, trees }: { builder: Builder; trees: SavedTree[] }) {
  return (
    <section className="library" aria-label="Saved on the robot">
      {!trees.length && <p>Nothing is saved on the robot.</p>}
      {[...Map.groupBy(trees, ({ name }) => name)].map(([name, ofName]) => {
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
