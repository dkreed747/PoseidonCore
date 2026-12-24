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

  get treeId() {
    return `${this.number} ${this.live.isFallback ? "fallback" : this.live.libraryId}`;
  }

  get treeIsAsFlown() {
    return this.live.isFallback || this.missionTree?.revision === this.live.revision;
  }
}
