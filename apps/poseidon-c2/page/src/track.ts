export type Place = [longitude: number, latitude: number];

const pointsKept = 7200;
const pointsAfterThinning = 5400;
export const oldAfterMs = 3000;
const breaksAfterMs = 10_000;
const motionOverMs = 5000;
const motionNeedsMs = 1000;
const slowest = 0.2;
const metresPerDegree = 111_195;
const mapEndsAtLatitude = 85.05;

export const isOnMap = ([, latitude]: Place) => Math.abs(latitude) <= mapEndsAtLatitude;

export const nextTo = (last: Place | undefined, [longitude, latitude]: Place): Place =>
  last ? [longitude + 360 * Math.round((last[0] - longitude) / 360), latitude] : [longitude, latitude];

const eastPerDegree = (latitude: number) => metresPerDegree * Math.cos((latitude * Math.PI) / 180);

type Fix = { place: Place; at: number };

export class Track {
  place?: Place;
  placedAt = 0;
  legs: Fix[][] = [];
  points = 0;
  changes = 0;

  private recent: Fix[] = [];
  private lost = true;
  private keepsEvery = 1;
  private heardInLeg = 0;

  isOld(now: number) {
    return now - this.placedAt > oldAfterMs;
  }

  get motion() {
    const [first, last] = [this.recent[0], this.recent.at(-1)];
    if (!first || !last || last.at - first.at < motionNeedsMs) return undefined;
    const seconds = (last.at - first.at) / 1000;
    const north = ((last.place[1] - first.place[1]) * metresPerDegree) / seconds;
    const east = ((last.place[0] - first.place[0]) * eastPerDegree(last.place[1])) / seconds;
    const speed = Math.hypot(north, east);
    return speed < slowest ? undefined : { north, east, speed, course: Math.atan2(east, north) };
  }

  ahead(ms: number): Place[] {
    const { place, motion } = this;
    if (!place || !motion) return [];
    const [longitude, latitude] = place;
    const seconds = ms / 1000;
    const then: Place = [
      longitude + (motion.east * seconds) / eastPerDegree(latitude),
      latitude + (motion.north * seconds) / metresPerDegree,
    ];
    return isOnMap(then) ? [place, then] : [];
  }

  history(ms: number): Place[][] {
    const from = this.placedAt - ms;
    return this.legs.map((leg) => leg.filter(({ at }) => at >= from).map(({ place }) => place)).filter((leg) => leg.length > 0);
  }

  cut() {
    this.lost = true;
    this.recent = [];
  }

  add(place: Place, writtenAt: number, now: number) {
    this.place = place;
    this.placedAt = writtenAt;
    if (now - writtenAt > breaksAfterMs || !isOnMap(place)) return this.cut();
    this.remember(place, writtenAt);
    if (this.lost) {
      this.legs.push([]);
      this.heardInLeg = 0;
    }
    this.lost = false;
    const leg = this.legs.at(-1)!;
    const last = leg.at(-1)?.place;
    const next = nextTo(last, place);
    if (last?.[0] === next[0] && last[1] === next[1]) return;
    const lastIsKept = this.heardInLeg === 0 || (this.heardInLeg - 1) % this.keepsEvery === 0;
    if (!lastIsKept) {
      leg.pop();
      --this.points;
    }
    leg.push({ place: next, at: writtenAt });
    ++this.heardInLeg;
    ++this.changes;
    if (++this.points > pointsKept) this.thin();
  }

  private remember(place: Place, at: number) {
    const last = this.recent.at(-1);
    this.recent.push({ place: nextTo(last?.place, place), at });
    while (this.recent[1] && at - this.recent[1].at >= motionOverMs) this.recent.shift();
  }

  private thin() {
    this.keepsEvery *= 2;
    this.legs = this.legs.map((leg) => leg.filter((_, i) => i % 2 === 0 || i === leg.length - 1));
    this.points = this.legs.reduce((sum, leg) => sum + leg.length, 0);
    while (this.points > pointsAfterThinning) this.points -= this.legs.shift()!.length;
  }
}
