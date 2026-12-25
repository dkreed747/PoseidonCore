import { type GeoJSONSource, Map as Chart, Marker, NavigationControl, ScaleControl, setWorkerUrl } from "maplibre-gl";
import "maplibre-gl/dist/maplibre-gl.css";
import workerUrl from "maplibre-gl/dist/maplibre-gl-worker.mjs?worker&url";
import { useEffect, useRef, useState } from "react";
import { loadCoast } from "./coast";
import { dotSize, lineUp } from "./labels";
import "./map.css";
import { age } from "./value";
import type { Robot } from "./robot";
import { isOnMap, type Place } from "./track";

export type Choice = { id?: string; showOnMap: boolean };

setWorkerUrl(workerUrl);

const nearZoom = 16;
const flightMs = 2500;
const shoreTolerancePx = 1;
const night = matchMedia("(prefers-color-scheme: dark)");
const colors = () =>
  night.matches ? { sea: "#17333f", land: "#4a4024", shore: "#a9b1ae" } : { sea: "#cfe5ef", land: "#f2dda4", shore: "#4d575c" };
const trackColor = () => (night.matches ? "#ef7fc0" : "#a81f74");

const nothing = { type: "FeatureCollection" as const, features: [] };
const lines = (legs: Place[][]) => ({
  type: "Feature" as const,
  properties: {},
  geometry: { type: "MultiLineString" as const, coordinates: legs.filter((leg) => leg.length > 1) },
});

function open(container: HTMLElement) {
  const { sea, land, shore } = colors();
  const chart = new Chart({
    container,
    center: [-40, 30],
    zoom: 1,
    maxZoom: 20,
    attributionControl: false,
    style: {
      version: 8,
      projection: { type: "globe" },
      sources: { land: { type: "geojson", data: nothing }, shore: { type: "geojson", data: nothing, tolerance: shoreTolerancePx } },
      layers: [
        { id: "sea", type: "background", paint: { "background-color": sea } },
        { id: "land", type: "fill", source: "land", paint: { "fill-color": land } },
        { id: "shore", type: "line", source: "shore", paint: { "line-color": shore } },
      ],
    },
  });
  chart.addControl(new NavigationControl());
  chart.addControl(new ScaleControl());
  return chart;
}

async function drawCoast(chart: Chart) {
  const { land, shore } = await loadCoast();
  chart.getSource<GeoJSONSource>("land")?.setData(land);
  chart.getSource<GeoJSONSource>("shore")?.setData(shore);
}

class Mark {
  private readonly button = document.createElement("button");
  private readonly label = document.createElement("span");
  private readonly marker = new Marker({ element: this.button, anchor: "left", offset: [-dotSize / 2, 0] });
  private drawn = 0;

  constructor(
    private readonly chart: Chart,
    private readonly robot: Robot,
    place: Place,
    choose: () => void,
  ) {
    this.button.classList.add("mark");
    this.button.append(this.label);
    this.button.onclick = choose;
    chart.addSource(robot.id, { type: "geojson", data: lines([]) });
    chart.addLayer({ id: robot.id, type: "line", source: robot.id, paint: { "line-color": trackColor(), "line-width": 2.5 } });
    this.marker.setLngLat(place).addTo(chart);
  }

  get spot() {
    const { x, y } = this.chart.project(this.marker.getLngLat());
    return { x, y, labelWidth: this.label.offsetWidth };
  }

  moveLabel(down: number) {
    this.label.style.translate = `0 ${down}px`;
  }

  recolor() {
    this.chart.setPaintProperty(this.robot.id, "line-color", trackColor());
  }

  show(place: Place, chosen: boolean) {
    const { id, name, track } = this.robot;
    const now = performance.now();
    const old = track.isOld(now);
    this.marker.setLngLat(place);
    this.label.textContent = (name || id.slice(0, 8)) + (old ? `, ${age(now - track.placedAt)} ago` : "");
    this.button.ariaPressed = String(chosen);
    this.button.classList.toggle("old", old);
    if (this.drawn === track.changes) return;
    this.drawn = track.changes;
    this.chart.getSource<GeoJSONSource>(id)?.setData(lines(track.legs));
  }
}

function placeLabels(marks: Map<string, Mark>) {
  const all = [...marks.values()];
  const shifts = lineUp(all.map(({ spot }) => spot));
  all.forEach((mark, i) => mark.moveLabel(shifts[i]!));
}

const coastNotes = {
  loading: "The coast is being loaded.",
  drawn:
    "The coast is rough (Natural Earth, 1:10 million): small islands are missing, and a robot near the shore can appear on land. Not for navigation.",
  missing: "The coast could not be loaded: no land is shown.",
};

export function MapView(props: { robots: Robot[]; choice: Choice; choose: (choice: Choice) => void }) {
  const { robots, choice, choose } = props;
  const container = useRef<HTMLDivElement>(null);
  const [chart, setChart] = useState<Chart>();
  const [marks] = useState(() => new Map<string, Mark>());
  const shown = useRef<Choice>(undefined);
  const [coast, setCoast] = useState<keyof typeof coastNotes>("loading");

  useEffect(() => {
    const opened = open(container.current!);
    opened.once("load", () => {
      setChart(opened);
      drawCoast(opened).then(
        () => setCoast("drawn"),
        () => setCoast("missing"),
      );
    });
    opened.on("moveend", () => placeLabels(marks));
    const recolor = () => {
      const { sea, land, shore } = colors();
      opened.setPaintProperty("sea", "background-color", sea);
      opened.setPaintProperty("land", "fill-color", land);
      opened.setPaintProperty("shore", "line-color", shore);
      for (const mark of marks.values()) mark.recolor();
    };
    night.addEventListener("change", recolor);
    return () => {
      night.removeEventListener("change", recolor);
      opened.remove();
      marks.clear();
    };
  }, [marks]);

  useEffect(() => {
    if (!chart) return;
    for (const robot of robots) {
      const { id } = robot;
      const { place } = robot.track;
      if (!place) continue;
      let mark = marks.get(id);
      if (!mark) {
        mark = new Mark(chart, robot, place, () => choose({ id, showOnMap: false }));
        marks.set(id, mark);
      }
      mark.show(place, id === choice.id);
      if (id !== choice.id || choice === shown.current) continue;
      shown.current = choice;
      if (choice.showOnMap && isOnMap(place)) {
        chart.flyTo({ center: place, zoom: Math.max(nearZoom, chart.getZoom()), duration: flightMs });
      }
    }
    placeLabels(marks);
  });

  const chosen = robots.find(({ id }) => id === choice.id);
  const place = chosen?.track.place;
  return (
    <section className="map" aria-label="Map">
      <div ref={container} />
      <p>
        {chosen?.summary && !place && <strong>{chosen.name || chosen.id} has given no position. </strong>}
        {place && !isOnMap(place) && <strong>{chosen.name || chosen.id} is nearer to the pole than this map goes. </strong>}
        {coastNotes[coast]}
      </p>
    </section>
  );
}
