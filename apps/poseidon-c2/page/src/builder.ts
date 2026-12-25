import { add, brokenPorts, type Draft, emptyDraft, find, move, nextId, ownKeys, remove, setPort, toFile, type Where } from "./draft";
import {
  CheckTreeReplySchema,
  CheckTreeRequestSchema,
  ResultCode,
  type SavedTree,
  SaveTreeReplySchema,
  SaveTreeRequestSchema,
  StartMissionReplySchema,
  StartMissionRequestSchema,
} from "./generated/poseidon/triton/v1/triton_pb";
import { newId, read, readWaitsSeconds, reason, Refused, send } from "./triton";
import type { Manifests } from "./value";

const checkAfterMs = 300;
const draftsKept = 100;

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
  trouble = "";
  isBusy = false;
  saved?: { draft: Draft; tree: SavedTree };

  private past: Draft[] = [];
  private typedIn?: string;
  private isAsking = false;
  private startId?: Uint8Array;
  private check?: ReturnType<typeof setTimeout>;

  constructor(
    private readonly robot: string,
    private readonly vehicleKeys: () => ReadonlySet<string>,
    private readonly drawn: () => void,
  ) {}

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
    return ownKeys(this.draft, this.manifests, this.vehicleKeys());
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
    this.startId = undefined;
    this.trouble = "";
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

  readonly save = () =>
    this.during(async () => {
      const { draft } = this;
      const file = toFile(draft, this.manifests, this.vehicleKeys());
      try {
        const { tree } = await send(
          this.robot,
          SaveTreeRequestSchema,
          SaveTreeReplySchema,
          { file },
          newId(),
          readWaitsSeconds,
        );
        this.saved = tree && { draft, tree };
        this.startId = undefined;
      } catch (error) {
        if (!(error instanceof Refused && error.code === ResultCode.VALIDATION_FAILED)) throw error;
        if (draft === this.draft) this.refusals = refusalsIn(error, file);
        throw new Error("The robot refuses to save it");
      }
    });

  readonly start = () =>
    this.during(async () => {
      if (!this.saved) return;
      this.startId ??= newId();
      const { libraryId } = this.saved.tree;
      try {
        await send(
          this.robot,
          StartMissionRequestSchema,
          StartMissionReplySchema,
          { libraryId },
          this.startId,
          readWaitsSeconds,
        );
        this.startId = undefined;
      } catch (error) {
        if (error instanceof Refused) this.startId = undefined;
        throw error;
      }
    });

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
    const file = toFile(draft, this.manifests, this.vehicleKeys());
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

  private async during(work: () => Promise<void>) {
    if (this.isBusy) return false;
    this.isBusy = true;
    this.trouble = "";
    this.drawn();
    try {
      await work();
      return true;
    } catch (error) {
      this.trouble = reason(error);
      return false;
    } finally {
      this.isBusy = false;
      this.drawn();
    }
  }
}
