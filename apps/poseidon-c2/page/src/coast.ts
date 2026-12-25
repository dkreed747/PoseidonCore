import type { MultiLineString, MultiPolygon, Polygon } from "geojson";
import { feature } from "topojson-client";
import type { GeometryCollection, Topology } from "topojson-specification";
import landUrl from "world-atlas/land-10m.json?url";
import { nextTo, type Place } from "./track";

const toPole = -90;

export function unrolled(ring: Place[]) {
  const line: Place[] = [];
  for (const place of ring) line.push(nextTo(line.at(-1), place));
  const longitudes = line.map(([longitude]) => longitude);
  const middle = longitudes.reduce((sum, longitude) => sum + longitude / line.length, 0);
  const shift = 360 * Math.round(middle / 360);
  return line.map(([longitude, latitude]): Place => [longitude - shift, latitude]);
}

export function filled(line: Place[]): Place[] {
  const start = line[0]!;
  const end = line.at(-1)!;
  const goesRoundThePole = Math.abs(end[0] - start[0]) > 180;
  return goesRoundThePole ? [...line, [end[0], toPole], [start[0], toPole], start] : line;
}

export async function loadCoast() {
  const response = await fetch(landUrl);
  if (!response.ok) throw new Error("the coast could not be loaded");
  const atlas = (await response.json()) as Topology<{ land: GeometryCollection }>;
  const islands = feature(atlas, atlas.objects.land)
    .features.flatMap(({ geometry }) => (geometry as MultiPolygon).coordinates)
    .map((rings) => rings.map((ring) => unrolled(ring as Place[])));
  const shore: MultiLineString = { type: "MultiLineString", coordinates: islands.flat() };
  const land = {
    type: "FeatureCollection" as const,
    features: islands.map((rings) => ({
      type: "Feature" as const,
      properties: {},
      geometry: { type: "Polygon", coordinates: rings.map(filled) } satisfies Polygon,
    })),
  };
  return { land, shore };
}
