export type Place = [longitude: number, latitude: number];

const pointsKept = 7200;
const pointsAfterThinning = 5400;

export const nextTo = (last: Place | undefined, [longitude, latitude]: Place): Place =>
  last ? [longitude + 360 * Math.round((last[0] - longitude) / 360), latitude] : [longitude, latitude];

export class Track {
  place?: Place;
  placedAt = 0;
  lost = true;
  legs: Place[][] = [];
  points = 0;
  changes = 0;

  cut() {
    this.lost = true;
  }

  add(place: Place, writtenAt: number) {
    if (this.lost) this.legs.push([]);
    this.lost = false;
    this.place = place;
    this.placedAt = writtenAt;
    const leg = this.legs.at(-1)!;
    const last = leg.at(-1);
    const next = nextTo(last, place);
    if (last?.[0] === next[0] && last[1] === next[1]) return;
    leg.push(next);
    ++this.changes;
    if (++this.points > pointsKept) this.thin();
  }

  private thin() {
    this.legs = this.legs.map((leg) => leg.filter((_, i) => i % 2 === 0 || i === leg.length - 1));
    this.points = this.legs.reduce((sum, leg) => sum + leg.length, 0);
    while (this.points > pointsAfterThinning) this.points -= this.legs.shift()!.length;
  }
}
