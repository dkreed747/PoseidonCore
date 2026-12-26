import {
  add,
  brokenPorts,
  type Draft,
  find,
  move,
  newDraft,
  nextId,
  ownKeys,
  remove,
  setPort,
  toFile,
  type Where,
} from "./draft";
import { CheckTreeReplySchema, CheckTreeRequestSchema, ResultCode } from "./generated/poseidon/triton/v1/triton_pb";
import { ask, reason, Refused } from "./triton";
import { whileSame } from "./trouble";
import type { Manifests } from "./value";

const checkAfterMs = 300;
const draftsKept = 100;

export type Around = { keys: ReadonlySet<string>; control: string; mission: string; stops: number; isStopping: boolean };
export type Piece = { type: string } | { id: number };

export const nodeOf = (refusal: string) => refusal.match(/^node (\d+)/)?.[1];

export function refusalsIn({ message }: Refused, file: string) {
  const lines = file.split("\n");
  return message.trimEnd().split("\n").map((line) => {
    const at = Number(line.match(/(?:^| at )line (\d+)/)?.[1] ?? 0);
    const id = lines.slice(0, at).flatMap((text) => text.match(/^(?: {2}| *- )id: (\d+)$/)?.[1] ?? []).at(-1);
    return id ? `node ${id}: ${line}` : line;
  });
}

export class Editor<Near extends Around = Around> {
  draft = newDraft();
  manifests: Manifests = new Map();
  focus = { id: 0 };
  refusals: string[] = [];
  isChecked = false;
  checkTrouble = "";
  busyWith: "" | "list" | "open" | "save" | "start" | "send" = "";

  protected past: Draft[] = [];
  private typedIn?: string;
  private isAsking = false;
  private said = () => "";
  private check?: ReturnType<typeof setTimeout>;

  constructor(
    protected readonly robot: string,
    protected readonly around: () => Near,
    protected readonly drawn: () => void,
  ) {}

  get trouble() {
    return this.said();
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

  get ownKeys(): ReadonlyMap<string, string> {
    return ownKeys(this.draft, this.manifests, this.around().keys);
  }

  learn(manifests: Manifests) {
    this.manifests = manifests;
    this.checkSoon();
  }

  async askAgain() {
    if (this.checkTrouble) await this.ask();
  }

  readonly choose = (id: number) => {
    if (find(this.draft.root, id)) this.focus = { id };
    this.drawn();
  };

  readonly place = (piece: Piece, at = this.chosen, where: Where = "inside") => {
    const isNew = "type" in piece;
    const next = isNew
      ? add(this.draft, piece.type, { at, where }, this.manifests)
      : this.moved(piece.id, move(this.draft, piece.id, { at, where }, this.manifests));
    if (next === this.draft) return;
    this.focus = { id: isNew || !find(next.root, piece.id) ? nextId(this.draft) : piece.id };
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

  protected get file() {
    return toFile(this.draft, this.ownKeys);
  }

  protected moved(_id: number, next: Draft) {
    return next;
  }

  protected change(next: Draft, field?: string) {
    if (!field || field !== this.typedIn) this.past = [...this.past, this.draft].slice(-draftsKept);
    this.typedIn = field;
    this.show(next);
  }

  protected show(draft: Draft) {
    this.draft = draft;
    if (!find(draft.root, this.chosen)) this.focus = { id: 0 };
    this.checkSoon();
    this.drawn();
  }

  protected async during(
    what: Exclude<Editor["busyWith"], "">,
    about: () => readonly unknown[],
    work: () => Promise<unknown>,
  ) {
    if (this.busyWith) return false;
    this.busyWith = what;
    this.said = () => "";
    this.begins();
    const before = about();
    this.drawn();
    try {
      await work();
      return true;
    } catch (error) {
      this.say(reason(error), about, before);
      return false;
    } finally {
      this.busyWith = "";
      this.drawn();
    }
  }

  protected begins() {}

  protected say(words: string, about: () => readonly unknown[], then = about()) {
    this.said = whileSame(words, about, then);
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
    const { draft, file } = this;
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
}
