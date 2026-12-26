import { type Draft, newDraft } from "./draft";
import { Editor, refusalsIn } from "./editor";
import {
  GetSavedTreeReplySchema,
  GetSavedTreeRequestSchema,
  GetTreeReplySchema,
  GetTreeRequestSchema,
  ListSavedTreesReplySchema,
  ListSavedTreesRequestSchema,
  ResultCode,
  type SavedTree,
  SaveTreeReplySchema,
  SaveTreeRequestSchema,
  StartMissionReplySchema,
  StartMissionRequestSchema,
} from "./generated/poseidon/triton/v1/triton_pb";
import { openFile } from "./mission-file";
import { ask, inTurn, newId, readWaitsSeconds, reason, Refused, send } from "./triton";
import { shortKey } from "./value";

const newestOf = (trees: SavedTree[], name: string) => trees.find((tree) => tree.newest && tree.name === name);
const isSame = (one?: SavedTree, other?: SavedTree) =>
  one?.hash.join() === other?.hash.join() && one?.revision === other?.revision;
const isKept = (newest?: SavedTree, known?: SavedTree) =>
  isSame(newest, known) || (newest?.revision === 1 && newest.hash.join() === known?.hash.join());

export class Builder extends Editor {
  base?: { draft: Draft; tree: SavedTree; canStart: boolean };
  library?: SavedTree[];

  private unknown?: { newest?: SavedTree };
  private saveWasLost = false;

  get isSaved() {
    return !!this.base?.canStart && this.base.draft === this.draft;
  }

  get comesFrom() {
    const { base, draft } = this;
    return base?.draft.seen === draft.seen ? base?.tree : draft.from;
  }

  get isChanged() {
    return this.base?.draft !== this.draft;
  }

  get hasReplaced() {
    const before = this.past.at(-1);
    return !!before?.root && before.seen !== this.draft.seen;
  }

  get canSaveAllTheSame() {
    return !!this.unknown && !!this.trouble;
  }

  restarted() {
    if (this.base) this.base.canStart = false;
  }

  readonly startOver = () => this.change(newDraft());

  readonly rename = (name: string) => this.change({ ...this.draft, name }, "name");

  readonly browse = () =>
    this.during("list", () => [], async () => {
      this.library = await this.readLibrary();
    });

  readonly closeLibrary = () => {
    this.library = undefined;
    this.drawn();
  };

  readonly open = ({ name, hash }: SavedTree) =>
    this.during("open", () => [this.library], async () => {
      const shown = this.library;
      const { file } = await ask(this.robot, GetSavedTreeRequestSchema, GetSavedTreeReplySchema, { hash });
      const opened = openFile(name, file);
      const trees = await this.readLibrary();
      const from = trees.find((tree) => tree.name === name && tree.hash.join() === hash.join());
      if (!from) throw new Error(`${name} was deleted on the robot`);
      this.library = undefined;
      const draft = { ...opened, from, seen: new Map([[name, newestOf(shown ?? trees, name)]]) };
      this.focus = { id: opened.root!.id };
      this.change(draft);
      this.base = { draft, tree: from, canStart: from.newest && from.revision === 1 };
    });

  readonly saveAllTheSame = () => {
    if (this.unknown) this.draft.seen.set(this.draft.name, this.unknown.newest);
    return this.save();
  };

  readonly save = () => {
    const { draft, file } = this;
    return this.during("save", () => [this.draft, this.around().control], async () => {
      const newest = newestOf(await this.readLibrary(), draft.name);
      if (!isKept(newest, draft.seen.get(draft.name))) {
        this.unknown = { newest };
        throw new Error(`Not saved yet. ${this.whyNotYet(draft, newest)}`);
      }
      try {
        const { tree } = await ask(this.robot, SaveTreeRequestSchema, SaveTreeReplySchema, { file });
        if (tree) this.base = { draft, tree, canStart: tree.revision <= 1 };
        draft.seen.set(draft.name, tree);
        this.saveWasLost = false;
      } catch (error) {
        const code = error instanceof Refused ? error.code : undefined;
        this.saveWasLost ||= code === undefined || code === ResultCode.NOT_WRITABLE;
        if (!(error instanceof Refused) || code !== ResultCode.VALIDATION_FAILED) throw error;
        if (draft === this.draft) this.refusals = refusalsIn(error, file);
        throw new Error("The robot refuses to save it");
      }
      if (this.base?.draft === draft && !this.base.canStart) {
        throw new Error(`${draft.name} is saved, but the robot keeps the edits of it that fly now, and a start would fly them. Stop it and save again to start this draft`);
      }
    });
  };

  readonly start = async () => {
    const { base } = this;
    if (!base || !this.isSaved || this.around().isStopping) return false;
    const { tree } = base;
    const { stops } = this.around();
    const about = () => [this.around().control, this.around().mission, this.around().stops];
    return this.during("start", about, async () => {
      if (!(await this.isStill(tree))) {
        base.canStart = false;
        throw new Error(`${tree.name} is not what was saved here any more. Save it again to start it`);
      }
      await inTurn(() => {
        if (this.around().stops !== stops) throw new Error("Stop was pressed after Start");
        return this.sendStart(tree);
      });
    });
  };

  private whyNotYet(draft: Draft, newest?: SavedTree) {
    const { name } = draft;
    if (!newest) return `${name} was deleted on the robot. A save brings the name back.`;
    if (draft.seen.get(name)?.hash.join() === newest.hash.join()) {
      return `The robot has edits of ${name} that are not in this draft. After a save it starts this draft, without them.`;
    }
    const lost = this.saveWasLost ? " It may be your last save, which the robot did not confirm." : "";
    return `The robot has another ${shortKey(newest)}, which this draft does not come from.${lost} After a save this draft is the newest, and that one is among the older ones.`;
  }

  private async readLibrary() {
    return (await ask(this.robot, ListSavedTreesRequestSchema, ListSavedTreesReplySchema)).trees;
  }

  private async isStill({ libraryId, name, revision }: SavedTree) {
    try {
      const { tree } = await ask(this.robot, GetTreeRequestSchema, GetTreeReplySchema, { libraryId });
      return tree?.name === name && tree.revision === revision;
    } catch (error) {
      if (error instanceof Refused && error.code === ResultCode.NOT_FOUND) return false;
      throw error;
    }
  }

  private async sendStart({ libraryId }: SavedTree) {
    try {
      await send(this.robot, StartMissionRequestSchema, StartMissionReplySchema, { libraryId }, newId(), readWaitsSeconds);
    } catch (error) {
      if (error instanceof Refused) throw error;
      throw new Error(`${reason(error)}. The mission may still start. Stop takes that back`);
    }
  }

  protected override begins() {
    this.unknown = undefined;
  }
}
