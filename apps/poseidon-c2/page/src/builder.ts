import { add, brokenPorts, type Draft, emptyDraft, find, move, nextId, ownKeys, remove, setPort, toFile, type Where } from "./draft";
import {
  CheckTreeReplySchema,
  CheckTreeRequestSchema,
  GetTreeReplySchema,
  GetTreeRequestSchema,
  ResultCode,
  type SavedTree,
  SaveTreeReplySchema,
  SaveTreeRequestSchema,
  StartMissionReplySchema,
  StartMissionRequestSchema,
} from "./generated/poseidon/triton/v1/triton_pb";
import { ask, inTurn, newId, readWaitsSeconds, reason, Refused, send } from "./triton";
import { whileSame } from "./trouble";
import type { Manifests } from "./value";

const checkAfterMs = 300;
const draftsKept = 100;

export type Around = { keys: ReadonlySet<string>; control: string; mission: string; stops: number; isStopping: boolean };
export type Piece = { type: string } | { id: number };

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
  busyWith: "" | "save" | "start" = "";
  saved?: { draft: Draft; tree: SavedTree };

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
    return this.saved?.draft === this.draft;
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
    this.saved = undefined;
  }

  readonly choose = (id: number) => {
    if (find(this.draft.root, id)) this.focus = { id };
    this.drawn();
  };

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

  readonly save = () => {
    const { draft } = this;
    const file = toFile(draft, this.manifests, this.around().keys);
    return this.during("save", () => [this.draft, this.around().control], async () => {
      try {
        const { tree } = await ask(this.robot, SaveTreeRequestSchema, SaveTreeReplySchema, { file });
        this.saved = tree && { draft, tree };
      } catch (error) {
        if (!(error instanceof Refused && error.code === ResultCode.VALIDATION_FAILED)) throw error;
        if (draft === this.draft) this.refusals = refusalsIn(error, file);
        throw new Error("The robot refuses to save it");
      }
    });
  };

  readonly start = async () => {
    if (!this.saved || !this.isSaved || this.around().isStopping) return false;
    const { tree } = this.saved;
    const { stops } = this.around();
    const about = () => [this.around().control, this.around().mission, this.around().stops];
    return this.during("start", about, async () => {
      if (!(await this.isStill(tree))) {
        this.saved = undefined;
        throw new Error(`${tree.name} is not what was saved here any more. Save it again to start it`);
      }
      await inTurn(() => {
        if (this.around().stops !== stops) throw new Error("Stop was pressed after Start");
        return this.sendStart(tree);
      });
    });
  };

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

  private async during(what: "save" | "start", about: () => readonly unknown[], work: () => Promise<unknown>) {
    if (this.busyWith) return false;
    this.busyWith = what;
    this.said = () => "";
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
