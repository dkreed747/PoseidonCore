import type { MissionState, Summary, TreeDefinition } from "./generated/poseidon/triton/v1/triton_pb";
import { Live } from "./live";
import type { Manifests } from "./value";

type Fault = { at: Date; node: string; description: string };
type Mission = { libraryId: number; state: MissionState; role: string; restartNote: string };

export class Boot {
  summary?: Summary;
  mission?: Mission;
  missionTree?: TreeDefinition;
  fallbackTree?: TreeDefinition;
  treeRead = "";
  manifests: Manifests = new Map();
  faults: Fault[] = [];
  readonly live = new Live();

  constructor(readonly number?: number) {}

  get tree() {
    if (this.live.isFallback) return this.fallbackTree;
    return this.missionTree?.libraryId === this.live.libraryId ? this.missionTree : undefined;
  }

  get hasMissionTree() {
    const { libraryId, revision } = this.live;
    return this.missionTree?.libraryId === libraryId && this.missionTree.revision === revision;
  }

  get treeWanted() {
    const { libraryId, revision, isFallback } = this.live;
    return libraryId || isFallback ? `${libraryId} ${revision} ${isFallback}` : "";
  }

  get treeIsGone() {
    return !this.tree && !!this.treeRead && this.treeRead === this.treeWanted;
  }

  get treeId() {
    return `${this.number} ${this.live.isFallback ? "fallback" : this.live.libraryId}`;
  }

  get treeIsAsFlown() {
    return this.live.isFallback || this.hasMissionTree;
  }
}
