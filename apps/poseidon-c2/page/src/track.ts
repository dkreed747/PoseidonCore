export type Place = [longitude: number, latitude: number];

const pointsKept = 7200;
const pointsAfterThinning = 5400;
const oldAfterMs = 3000;
const breaksAfterMs = 10_000;
const mapEndsAtLatitude = 85.05;

export const isOnMap = ([, latitude]: Place) => Math.abs(latitude) <= mapEndsAtLatitude;

export const nextTo = (last: Place | undefined, [longitude, latitude]: Place): Place =>
  last ? [longitude + 360 * Math.round((last[0] - longitude) / 360), latitude] : [longitude, latitude];

export class Track {
  place?: Place;
  placedAt = 0;
  legs: Place[][] = [];
  points = 0;
  changes = 0;

  private lost = true;
  private keepsEvery = 1;
  private heardInLeg = 0;

  isOld(now: number) {
    return now - this.placedAt > oldAfterMs;
  }

  cut() {
    this.lost = true;
  }

  add(place: Place, writtenAt: number, now: number) {
    this.place = place;
    this.placedAt = writtenAt;
    if (now - writtenAt > breaksAfterMs || !isOnMap(place)) return this.cut();
    if (this.lost) {
      this.legs.push([]);
      this.heardInLeg = 0;
    }
    this.lost = false;
    const leg = this.legs.at(-1)!;
    const last = leg.at(-1);
    const next = nextTo(last, place);
    if (last?.[0] === next[0] && last[1] === next[1]) return;
    const lastIsKept = this.heardInLeg === 0 || (this.heardInLeg - 1) % this.keepsEvery === 0;
    if (!lastIsKept) {
      leg.pop();
      --this.points;
    }
    leg.push(next);
    ++this.heardInLeg;
    ++this.changes;
    if (++this.points > pointsKept) this.thin();
  }

  private thin() {
    this.keepsEvery *= 2;
    this.legs = this.legs.map((leg) => leg.filter((_, i) => i % 2 === 0 || i === leg.length - 1));
    this.points = this.legs.reduce((sum, leg) => sum + leg.length, 0);
    while (this.points > pointsAfterThinning) this.points -= this.legs.shift()!.length;
  }
}
