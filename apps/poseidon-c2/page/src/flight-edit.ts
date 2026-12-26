import { changesBetween, carryOver, lastIdIn, toDraftNode, toOps } from "./changes";
import { type Draft, type DraftNode, find, renew } from "./draft";
import { type Around, Editor } from "./editor";
import {
  type EditOp,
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

type Heard = { boot: number | undefined; heardAt: Date | undefined };
export type Flight = Around & Heard & { isFlying: boolean; tree?: TreeDefinition; types: Types; running: number };
type Base = { tree: TreeDefinition; root: DraftNode; lastId: number; left?: TreeDefinition };
type Request = { base: Base; draft: Draft; ops: EditOp[]; requestId: Uint8Array; boot?: number };
type Sent = Request & { revision?: number; live?: boolean; at?: Date };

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
    return this.standing === "changed" && !this.mayBeOurs ? changesBetween(this.base!.root, this.rootOf(this.around().tree!)) : [];
  }

  get standing(): "none" | "ended" | "reading" | "other" | "changed" | "flies" {
    const { base } = this;
    const { isFlying, tree } = this.around();
    if (!base) return "none";
    if (!isFlying) return "ended";
    if (!tree || tree === base.left) return "reading";
    if (tree === base.tree || this.busyWith) return "flies";
    return isSame(tree, base.tree) ? "changed" : "other";
  }

  get isUnconfirmed() {
    return this.isLost && this.busyWith !== "send";
  }

  get mayBeOurs() {
    const { base, sent, standing } = this;
    const { tree, boot } = this.around();
    const isKnownThere = this.isLost && sent!.base === base && sent!.boot === boot;
    return isKnownThere && standing === "changed" && tree!.revision > base!.tree.revision;
  }

  get canDrop() {
    return !!this.around().tree && !this.busyWith && this.changes.length > 0;
  }

  get canSend() {
    const { isStopping } = this.around();
    const isAnswered = this.isChecked || !!this.checkTrouble;
    if (this.busyWith || isStopping) return false;
    return this.mayBeOurs || (this.standing === "flies" && isAnswered && !this.refusals.length && this.changes.length > 0);
  }

  override get ownKeys() {
    return this.draft.declared;
  }

  readonly open = () =>
    this.during("open", () => [this.base], async () => {
      const { draft } = this;
      const { tree } = this.around();
      if (!tree) throw new Error("No mission flies now");
      const { trees } = await ask(this.robot, ListSavedTreesRequestSchema, ListSavedTreesReplySchema);
      const saved = trees.find(({ libraryId, name }) => libraryId === tree.libraryId && name === tree.name);
      if (!saved) throw new Error(`The robot does not list ${tree.name}, which flies`);
      const { file } = await ask(this.robot, GetSavedTreeRequestSchema, GetSavedTreeReplySchema, { hash: saved.hash });
      const opened = openFile(tree.name, file);
      if (this.draft !== draft) return;
      const root = this.rootOf(tree);
      const lastId = Math.max(opened.lastId, lastIdIn(root));
      this.base = { tree, root, lastId };
      if (this.isLost) this.sent = undefined;
      this.past = [];
      if (!find(root, this.chosen)) this.focus = { id: this.around().running };
      this.show({ ...opened, root, lastId });
    });

  readonly drop = () => {
    if (this.standing === "flies") this.change({ ...this.draft, root: this.base!.root });
    else void this.open();
  };

  readonly send = async () => {
    const { base, draft, mayBeOurs } = this;
    if (!base || !this.canSend) return false;
    return this.during("send", () => [this.draft, this.base, this.around().control], async () => {
      const isAgain = mayBeOurs || (this.isLost && this.sent!.base === base && this.sent!.draft === draft);
      const { types, boot } = this.around();
      const opsNow = () => toOps(this.changes, { manifests: this.manifests, types });
      const sent = isAgain ? this.sent! : { base, draft, ops: opsNow(), requestId: newId(), boot };
      const { revision, live } = await this.sendUntilAnswered(sent, mayBeOurs);
      this.sent = { ...sent, revision, live, at: new Date() };
      this.base = { ...base, tree: { ...base.tree, revision }, root: sent.draft.root!, left: base.tree };
    }).finally(() => this.follow());
  };

  follow() {
    const { base, changes } = this;
    const { tree } = this.around();
    if (!tree || tree === base?.tree || tree === base?.left || this.busyWith) return;
    if (!base) return void this.open();
    if (base.left && isSame(tree, base.tree) && tree.revision === base.tree.revision && this.carry(base, tree)) return;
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

  private carry(base: Base, tree: TreeDefinition) {
    const root = this.rootOf(tree);
    const over = carryOver(base.root, root, base.lastId);
    if (!over) return false;
    this.base = { tree, root, lastId: over.last };
    this.past = this.past.map(over.carry);
    this.focus = { id: over.newId(this.chosen) };
    this.show(over.carry(this.draft));
    return true;
  }

  private async sendUntilAnswered(sent: Sent, mayBeOurs: boolean): Promise<EditTreeReply> {
    const { stops } = this.around();
    const { libraryId, revision } = sent.base.tree;
    const fields = { libraryId, baseRevision: revision, ops: sent.ops };
    const end = performance.now() + sendForMs;
    let mayFly = this.isLost;
    for (;;) {
      try {
        return await inTurn(() => {
          if (this.around().stops !== stops) throw new Error("Stop was pressed after Send");
          if (this.around().boot !== sent.boot) throw new Error("The robot started again after Send");
          this.sent = sent;
          return send(this.robot, EditTreeRequestSchema, EditTreeReplySchema, fields, sent.requestId, readWaitsSeconds);
        });
      } catch (error) {
        if (error instanceof Refused) {
          const isStale = error.code === ResultCode.STALE_REVISION;
          if (!mayFly || (isStale && mayBeOurs)) this.sent = undefined;
          throw isStale ? new Error("The mission was changed on the robot in the meantime, so it does not take this edit") : error;
        }
        mayFly ||= this.sent === sent;
        const { heardAt } = this.around();
        const mayGoAgain = () => this.around().stops === stops && this.around().boot === sent.boot && performance.now() <= end;
        do {
          if (!mayGoAgain()) throw error;
          await new Promise((resume) => setTimeout(resume, againAfterMs));
        } while (this.around().heardAt === heardAt);
      }
    }
  }
}
