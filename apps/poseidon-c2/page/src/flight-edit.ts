import { changesBetween, carryOver, lastIdIn, toDraftNode, toOps } from "./changes";
import { type Draft, type DraftNode, find, renew } from "./draft";
import { type Around, Editor } from "./editor";
import {
  type EditTreeReply,
  EditTreeReplySchema,
  EditTreeRequestSchema,
  GetSavedTreeReplySchema,
  GetSavedTreeRequestSchema,
  ListSavedTreesReplySchema,
  ListSavedTreesRequestSchema,
  ResultCode,
  type TreeDefinition,
} from "./generated/poseidon/triton/v1/triton_pb";
import { openFile } from "./mission-file";
import { ask, inTurn, newId, readWaitsSeconds, Refused, send } from "./triton";
import type { Types } from "./value";

const sendForMs = 30_000;
const againAfterMs = 1000;

export type Flight = Around & { isFlying: boolean; tree?: TreeDefinition; types: Types; running: number };
type Base = { tree: TreeDefinition; root: DraftNode; lastId: number };
type Sent = { base: Base; draft: Draft; requestId: Uint8Array; revision?: number; live?: boolean; at?: Date };

const shape = (node?: DraftNode): string => (node ? `${node.id}(${node.children.map(shape).join()})` : "");
const isEqual = (one: DraftNode, other: DraftNode) => JSON.stringify(one) === JSON.stringify(other);
const isSame = (one: TreeDefinition, other: TreeDefinition) =>
  one.libraryId === other.libraryId && one.name === other.name;

export class FlightEdit extends Editor<Flight> {
  base?: Base;
  sent?: Sent;

  get changes() {
    const { base, draft } = this;
    return base && draft.root ? changesBetween(base.root, draft.root) : [];
  }

  get changesOfOthers() {
    return this.standing === "changed" ? changesBetween(this.base!.root, this.rootOf(this.around().tree!)) : [];
  }

  get standing(): "none" | "ended" | "reading" | "other" | "changed" | "flies" {
    const { base, sent } = this;
    const { isFlying, tree } = this.around();
    if (!base) return "none";
    if (!isFlying) return "ended";
    if (!tree || (sent?.revision && sent.base === base && sent.live && tree === base.tree)) return "reading";
    if (tree === base.tree || this.busyWith) return "flies";
    return isSame(tree, base.tree) ? "changed" : "other";
  }

  get isUnconfirmed() {
    return this.isLost && this.busyWith !== "send";
  }

  get canDrop() {
    return !!this.around().tree && !this.busyWith && this.changes.length > 0;
  }

  get canSend() {
    const { isStopping } = this.around();
    const isAnswered = this.isChecked || !!this.checkTrouble;
    const isReady = this.standing === "flies" && isAnswered && !this.busyWith && !isStopping;
    return isReady && !this.refusals.length && this.changes.length > 0;
  }

  override get ownKeys() {
    return this.draft.declared;
  }

  readonly open = () =>
    this.during("open", () => [this.base], async () => {
      const { tree } = this.around();
      if (!tree) throw new Error("No mission flies now");
      const { trees } = await ask(this.robot, ListSavedTreesRequestSchema, ListSavedTreesReplySchema);
      const saved = trees.find(({ libraryId, name }) => libraryId === tree.libraryId && name === tree.name);
      if (!saved) throw new Error(`The robot does not list ${tree.name}, which flies`);
      const { file } = await ask(this.robot, GetSavedTreeRequestSchema, GetSavedTreeReplySchema, { hash: saved.hash });
      const opened = openFile(tree.name, file);
      const root = this.rootOf(tree);
      const lastId = Math.max(opened.lastId, lastIdIn(root));
      this.base = { tree, root, lastId };
      this.sent = undefined;
      this.past = [];
      if (!find(root, this.chosen)) this.focus = { id: this.around().running };
      this.show({ ...opened, root, lastId });
    });

  readonly drop = () => {
    if (this.standing === "flies") this.change({ ...this.draft, root: this.base!.root });
    else void this.open();
  };

  readonly send = async () => {
    const { base, draft } = this;
    if (!base || !this.canSend) return false;
    return this.during("send", () => [this.draft, this.base, this.around().control], async () => {
      const ops = toOps(this.changes, { manifests: this.manifests, types: this.around().types });
      const isAgain = this.isSentAs(base, draft);
      const sent = isAgain ? this.sent! : { base, draft, requestId: newId() };
      const { libraryId, revision } = base.tree;
      const reply = await this.sendUntilAnswered(sent, { libraryId, baseRevision: revision, ops });
      this.sent = { ...sent, revision: reply.revision, live: reply.live, at: new Date() };
    }).finally(() => this.follow());
  };

  follow() {
    const { base, sent, changes } = this;
    const { tree } = this.around();
    if (!tree || tree === base?.tree || this.busyWith) return;
    if (!base) return void this.open();
    if (sent?.base === base && isSame(tree, base.tree) && tree.revision === sent.revision && this.carry(sent, tree)) return;
    if (tree.name === base.tree.name && isEqual(base.root, this.rootOf(tree))) this.base = { ...base, tree };
    else if (!changes.length) void this.open();
  }

  protected override change(next: Draft, field?: string) {
    if (next.root?.id === this.base?.root.id) return super.change(next, field);
    this.say("A mission that flies keeps its first node, with all else below it", () => [this.draft]);
    this.drawn();
  }

  protected override moved(id: number, next: Draft) {
    if (shape(next.root) === shape(this.draft.root)) return this.draft;
    return find(this.base?.root, id) ? renew(next, id) : next;
  }

  private get isLost() {
    return !!this.sent && !this.sent.revision;
  }

  private rootOf({ root }: TreeDefinition) {
    return toDraftNode(root!, { manifests: this.manifests, types: this.around().types });
  }

  private isSentAs(base: Base, draft: Draft) {
    return this.isLost && this.sent?.base === base && this.sent.draft === draft;
  }

  private carry({ base, draft }: Sent, tree: TreeDefinition) {
    const root = this.rootOf(tree);
    const over = carryOver(draft.root!, root, base.lastId);
    if (!over) return false;
    this.base = { tree, root, lastId: over.last };
    this.past = this.past.map(over.carry);
    this.focus = { id: over.newId(this.chosen) };
    this.show(over.carry(this.draft));
    return true;
  }

  private async sendUntilAnswered(
    sent: Sent,
    fields: { libraryId: number; baseRevision: number; ops: ReturnType<typeof toOps> },
  ): Promise<EditTreeReply> {
    const { stops } = this.around();
    const end = performance.now() + sendForMs;
    let mayFly = this.isLost;
    for (;;) {
      try {
        return await inTurn(() => {
          if (this.around().stops !== stops) throw new Error("Stop was pressed after Send");
          this.sent = sent;
          return send(this.robot, EditTreeRequestSchema, EditTreeReplySchema, fields, sent.requestId, readWaitsSeconds);
        });
      } catch (error) {
        if (error instanceof Refused) {
          if (!mayFly) this.sent = undefined;
          if (error.code !== ResultCode.STALE_REVISION) throw error;
          throw new Error("The robot did not take this: the mission was changed there in the meantime");
        }
        mayFly ||= this.sent === sent;
        if (this.around().stops !== stops || performance.now() > end) throw error;
      }
      await new Promise((resume) => setTimeout(resume, againAfterMs));
    }
  }
}
