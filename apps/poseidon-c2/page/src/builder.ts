import { add, brokenPorts, type Draft, emptyDraft, find, move, nextId, ownKeys, remove, setPort, toFile, type Where } from "./draft";
import {
  CheckTreeReplySchema,
  CheckTreeRequestSchema,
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
import { fromFile } from "./mission-file";
import { ask, inTurn, newId, readWaitsSeconds, reason, Refused, send } from "./triton";
import { whileSame } from "./trouble";
import { type Manifests, shortKey } from "./value";

const checkAfterMs = 300;
const draftsKept = 100;

export type Around = { keys: ReadonlySet<string>; control: string; mission: string; stops: number; isStopping: boolean };
export type Piece = { type: string } | { id: number };

const newestOf = (trees: SavedTree[], name: string) => trees.find((tree) => tree.newest && tree.name === name);
const isSame = (one?: SavedTree, other?: SavedTree) =>
  one?.hash.join() === other?.hash.join() && one?.revision === other?.revision;
const isKept = (newest?: SavedTree, known?: SavedTree) =>
  isSame(newest, known) || (newest?.revision === 1 && newest.hash.join() === known?.hash.join());

function readable(name: string, file: string) {
  try {
    return fromFile(file);
  } catch (error) {
    throw new Error(`${name} cannot be shown here, and stays as it is: ${reason(error)}`);
  }
}

export const nodeOf = (refusal: string) => refusal.match(/^node (\d+)/)?.[1];

function refusalsIn({ message }: Refused, file: string) {
  const lines = file.split("\n");
  return message.trimEnd().split("\n").map((line) => {
    const at = Number(line.match(/(?:^| at )line (\d+)/)?.[1] ?? 0);
    const id = lines.slice(0, at).flatMap((text) => text.match(/^(?: {2}| *- )id: (\d+)$/)?.[1] ?? []).at(-1);
    return id ? `node ${id}: ${line}` : line;
  });
}

export class Builder {
  draft = emptyDraft;
  manifests: Manifests = new Map();
  focus = { id: 0 };
  refusals: string[] = [];
  isChecked = false;
  checkTrouble = "";
  busyWith: "" | "list" | "open" | "save" | "start" = "";
  base?: { draft: Draft; tree: SavedTree; canStart: boolean };
  library?: SavedTree[];

  private known = new Map<string, SavedTree | undefined>();
  private unknown?: { newest?: SavedTree };
  private saveWasLost = false;

  private past: Draft[] = [];
  private typedIn?: string;
  private isAsking = false;
  private said = () => "";
  private check?: ReturnType<typeof setTimeout>;

  constructor(
    private readonly robot: string,
    private readonly around: () => Around,
    private readonly drawn: () => void,
  ) {}

  get trouble() {
    return this.said();
  }

  get isSaved() {
    return !!this.base?.canStart && this.base.draft === this.draft;
  }

  get comesFrom() {
    const { base, draft } = this;
    return base?.draft.from === draft.from ? base?.tree : draft.from;
  }

  get isChanged() {
    return this.base?.draft !== this.draft;
  }

  get hasReplaced() {
    const before = this.past.at(-1);
    return !!before?.root && (before.from !== this.draft.from || this.draft === emptyDraft);
  }

  get canSaveAllTheSame() {
    return !!this.unknown && !!this.trouble;
  }

  private newestKnown({ name, from, newestThen }: Draft) {
    return this.known.has(name) ? this.known.get(name) : from?.name === name ? newestThen : undefined;
  }

  get canUndo() {
    return this.past.length > 0;
  }

  get chosen() {
    return this.focus.id;
  }

  get wrongNodes() {
    return new Set(this.refusals.flatMap((line) => nodeOf(line) ?? []));
  }

  get ownKeys() {
    return ownKeys(this.draft, this.manifests, this.around().keys);
  }

  learn(manifests: Manifests) {
    this.manifests = manifests;
    this.checkSoon();
  }

  async askAgain() {
    if (this.checkTrouble) await this.ask();
  }

  restarted() {
    if (this.base) this.base.canStart = false;
  }

  readonly choose = (id: number) => {
    if (find(this.draft.root, id)) this.focus = { id };
    this.drawn();
  };

  readonly startOver = () => this.change(emptyDraft);

  readonly rename = (name: string) => this.change({ ...this.draft, name }, "name");

  readonly place = (piece: Piece, at = this.chosen, where: Where = "inside") => {
    const isNew = "type" in piece;
    const next = isNew
      ? add(this.draft, piece.type, { at, where }, this.manifests)
      : move(this.draft, piece.id, { at, where }, this.manifests);
    if (next === this.draft) return;
    this.focus = { id: isNew ? nextId(this.draft) : piece.id };
    this.change(next);
  };

  readonly remove = (id: number) => this.change(remove(this.draft, id));

  readonly setPort = (id: number, port: string, text: string) =>
    this.change(setPort(this.draft, id, port, text), `${id} ${port}`);

  readonly leaveField = () => {
    this.typedIn = undefined;
  };

  readonly undo = () => {
    const before = this.past.pop();
    this.leaveField();
    if (before) this.show(before);
  };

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
      const { file } = await ask(this.robot, GetSavedTreeRequestSchema, GetSavedTreeReplySchema, { hash });
      const opened = readable(name, file);
      const trees = await this.readLibrary();
      const from = trees.find((tree) => tree.name === name && tree.hash.join() === hash.join());
      if (!from) throw new Error(`${name} was deleted on the robot`);
      const newestThen = newestOf(this.library ?? trees, name);
      if (!isSame(newestThen, this.known.get(name))) this.known.delete(name);
      this.library = undefined;
      const draft = { ...opened, from, newestThen };
      this.focus = { id: opened.root!.id };
      this.change(draft);
      this.base = { draft, tree: from, canStart: from.newest && from.revision === 1 };
    });

  readonly saveAllTheSame = () => {
    if (this.unknown) this.known.set(this.draft.name, this.unknown.newest);
    return this.save();
  };

  readonly save = () => {
    const { draft } = this;
    const file = toFile(draft, this.manifests, this.around().keys);
    return this.during("save", () => [this.draft, this.around().control], async () => {
      const newest = newestOf(await this.readLibrary(), draft.name);
      if (!isKept(newest, this.newestKnown(draft))) {
        this.unknown = { newest };
        throw new Error(`Not saved yet. ${this.whyNotYet(draft, newest)}`);
      }
      try {
        const { tree } = await ask(this.robot, SaveTreeRequestSchema, SaveTreeReplySchema, { file });
        if (tree) this.base = { draft, tree, canStart: tree.revision <= 1 };
        this.known.set(draft.name, tree);
        this.saveWasLost = false;
        if (tree && tree.revision > 1) {
          throw new Error(`${tree.name} is saved, but the robot keeps the edits of it that fly now, and a start would fly them. Stop it and save again to start this draft`);
        }
      } catch (error) {
        const code = error instanceof Refused ? error.code : undefined;
        this.saveWasLost ||= code === undefined || code === ResultCode.NOT_WRITABLE;
        if (!(error instanceof Refused) || code !== ResultCode.VALIDATION_FAILED) throw error;
        if (draft === this.draft) this.refusals = refusalsIn(error, file);
        throw new Error("The robot refuses to save it");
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
    if (this.newestKnown(draft)?.hash.join() === newest.hash.join()) {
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

  private change(next: Draft, field?: string) {
    if (!field || field !== this.typedIn) this.past = [...this.past, this.draft].slice(-draftsKept);
    this.typedIn = field;
    this.show(next);
  }

  private show(draft: Draft) {
    this.draft = draft;
    if (!find(draft.root, this.chosen)) this.focus = { id: 0 };
    this.checkSoon();
    this.drawn();
  }

  private checkSoon() {
    this.isChecked = false;
    this.checkTrouble = "";
    clearTimeout(this.check);
    if (!this.draft.root) this.refusals = [];
    else this.check = setTimeout(() => void this.ask(), checkAfterMs);
  }

  private async ask() {
    if (this.isAsking) return;
    this.isAsking = true;
    const { draft } = this;
    const file = toFile(draft, this.manifests, this.around().keys);
    let refusals = brokenPorts(draft);
    let trouble = "";
    try {
      if (!refusals.length) await ask(this.robot, CheckTreeRequestSchema, CheckTreeReplySchema, { file });
    } catch (error) {
      if (error instanceof Refused && error.code === ResultCode.VALIDATION_FAILED) refusals = refusalsIn(error, file);
      else trouble = reason(error);
    }
    this.isAsking = false;
    if (draft !== this.draft) return this.checkSoon();
    this.checkTrouble = trouble;
    this.isChecked = !trouble;
    if (!trouble) this.refusals = refusals;
    this.drawn();
  }

  private async during(
    what: Exclude<Builder["busyWith"], "">,
    about: () => readonly unknown[],
    work: () => Promise<unknown>,
  ) {
    if (this.busyWith) return false;
    this.busyWith = what;
    this.said = () => "";
    this.unknown = undefined;
    const before = about();
    this.drawn();
    try {
      await work();
      return true;
    } catch (error) {
      this.said = whileSame(reason(error), about, before);
      return false;
    } finally {
      this.busyWith = "";
      this.drawn();
    }
  }
}
