import { add, brokenPorts, type Draft, emptyDraft, find, move, nextId, ownKeys, remove, setPort, toFile, type Where } from "./draft";
import { CheckTreeReplySchema, CheckTreeRequestSchema, type KeySpec, ResultCode } from "./generated/poseidon/triton/v1/triton_pb";
import { read, reason, Refused } from "./triton";
import type { Manifests } from "./value";

const checkAfterMs = 300;
const draftsKept = 100;

export type Piece = { type: string } | { id: number };

export const nodeOf = (refusal: string) => refusal.match(/^node (\d+)/)?.[1];

function refusalsIn({ message }: Refused, file: string) {
  const lines = file.split("\n");
  return message
    .trimEnd()
    .split("\n")
    .map((line) => {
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

  private past: Draft[] = [];
  private isAsking = false;
  private typedIn?: string;
  private check?: ReturnType<typeof setTimeout>;

  constructor(
    private readonly robot: string,
    private readonly vehicleKeys: () => KeySpec[],
    private readonly drawn: () => void,
  ) {}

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
    return ownKeys(this.draft, this.manifests, this.keysOfVehicle);
  }

  private get keysOfVehicle() {
    return new Set(this.vehicleKeys().map(({ name }) => name));
  }

  learn(manifests: Manifests) {
    this.manifests = manifests;
    this.checkSoon();
  }

  async askAgain() {
    if (this.checkTrouble) await this.ask();
  }

  readonly choose = (id: number) => {
    this.focus = { id };
    this.drawn();
  };

  readonly rename = (name: string) => this.change({ ...this.draft, name }, "name");

  readonly place = (piece: Piece, at = this.chosen || this.draft.root?.id || 0, where: Where = "inside") => {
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

  readonly undo = () => {
    const before = this.past.pop();
    this.typedIn = undefined;
    if (before) this.show(before);
  };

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
    const file = toFile(draft, this.manifests, this.keysOfVehicle);
    let refusals = brokenPorts(draft);
    let trouble = "";
    try {
      if (!refusals.length) await read(this.robot, CheckTreeRequestSchema, CheckTreeReplySchema, { file });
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
