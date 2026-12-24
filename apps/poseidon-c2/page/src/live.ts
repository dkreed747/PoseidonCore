import {
  type ChangeEvent,
  type ChangeEventBatch,
  type GetMissionStateReply,
  MissionCause,
  MissionState,
  type NodeStatus,
} from "./generated/poseidon/triton/v1/triton_pb";

const batchesKept = 200;

export class Live {
  statuses: ReadonlyMap<string, NodeStatus> = new Map();
  libraryId = 0;
  revision = 0;
  isFallback = false;

  private sequence = 0n;
  private waiting: ChangeEventBatch[] = [];

  isBehind(latestSequence: bigint) {
    return this.waiting.length > 0 || latestSequence > this.sequence;
  }

  hear(batch: ChangeEventBatch) {
    this.waiting = [...this.waiting, batch].slice(-batchesKept);
    this.goOn();
  }

  catchUp({ summary, nodes, nodesOfFallback }: GetMissionStateReply) {
    if (!summary || summary.latestSequence < this.sequence) return;
    this.sequence = summary.latestSequence;
    this.statuses = new Map(nodes.map(({ node, status }) => [node, status]));
    this.libraryId = summary.libraryId;
    this.revision = summary.revision;
    this.isFallback = nodesOfFallback;
    this.goOn();
  }

  private goOn() {
    const statuses = new Map(this.statuses);
    let batch = this.waiting[0];
    while (batch && batch.firstSequence <= this.sequence + 1n) {
      for (const event of batch.events.slice(Number(this.sequence + 1n - batch.firstSequence))) {
        this.take(event, statuses);
        ++this.sequence;
      }
      this.waiting.shift();
      batch = this.waiting[0];
    }
    this.statuses = statuses;
  }

  private take({ event }: ChangeEvent, statuses: Map<string, NodeStatus>) {
    if (event.case === "nodeStatus") statuses.set(event.value.node, event.value.status);
    if (event.case !== "mission") return;
    const { cause, state, libraryId, revision } = event.value;
    this.libraryId = libraryId;
    this.revision = revision;
    const isFallback = cause === MissionCause.FALLBACK;
    const isStart =
      cause === MissionCause.RESTART || (cause === MissionCause.COMMAND && state === MissionState.RUNNING);
    if (!isFallback && !isStart) return;
    this.isFallback = isFallback;
    statuses.clear();
  }
}
