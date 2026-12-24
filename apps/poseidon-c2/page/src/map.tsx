import { type GeoJSONSource, Map as Chart, Marker, NavigationControl, ScaleControl, setWorkerUrl } from "maplibre-gl";
import "maplibre-gl/dist/maplibre-gl.css";
import workerUrl from "maplibre-gl/dist/maplibre-gl-worker.mjs?worker&url";
import { useEffect, useRef, useState } from "react";
import { loadCoast } from "./coast";
import "./map.css";
import { age } from "./panel";
import type { Robot } from "./robot";
import type { Place } from "./track";

export type Choice = { id?: string; showOnMap: boolean };

setWorkerUrl(workerUrl);

const nearZoom = 16;
const flightMs = 2500;
const oldAfterMs = 3000;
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
  private readonly marker = new Marker({ element: this.button, anchor: "left", offset: [-12, 0] });
  private drawn = 0;

  constructor(
    private readonly chart: Chart,
    private readonly robot: Robot,
    place: Place,
    choose: () => void,
  ) {
    this.button.classList.add("mark");
    this.button.onclick = choose;
    chart.addSource(robot.id, { type: "geojson", data: lines([]) });
    chart.addLayer({ id: robot.id, type: "line", source: robot.id, paint: { "line-color": trackColor(), "line-width": 2.5 } });
    this.marker.setLngLat(place).addTo(chart);
  }

  recolor() {
    this.chart.setPaintProperty(this.robot.id, "line-color", trackColor());
  }

  show(place: Place, chosen: boolean) {
    const { id, name, track } = this.robot;
    const ageMs = performance.now() - track.placedAt;
    const old = ageMs > oldAfterMs;
    this.marker.setLngLat(place);
    this.button.textContent = (name || id.slice(0, 8)) + (old ? `, ${age(ageMs)} ago` : "");
    this.button.ariaPressed = String(chosen);
    this.button.classList.toggle("old", old);
    if (this.drawn === track.changes) return;
    this.drawn = track.changes;
    this.chart.getSource<GeoJSONSource>(id)?.setData(lines(track.legs));
  }
}

export function MapView(props: { robots: Robot[]; choice: Choice; choose: (choice: Choice) => void }) {
  const { robots, choice, choose } = props;
  const container = useRef<HTMLDivElement>(null);
  const [chart, setChart] = useState<Chart>();
  const [marks] = useState(() => new Map<string, Mark>());
  const shown = useRef<Choice>(undefined);
  const [hasCoast, setHasCoast] = useState(true);

  useEffect(() => {
    const opened = open(container.current!);
    opened.once("load", () => {
      setChart(opened);
      drawCoast(opened).catch(() => setHasCoast(false));
    });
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
      if (choice.showOnMap) {
        chart.flyTo({ center: place, zoom: Math.max(nearZoom, chart.getZoom()), duration: flightMs });
      }
    }
  });

  const chosen = robots.find(({ id }) => id === choice.id);
  return (
    <section className="map" aria-label="Map">
      <div ref={container} />
      <p>
        {chosen?.summary && !chosen.track.place && <strong>{chosen.name || chosen.id} has given no position. </strong>}
        {hasCoast ? (
          "The coast is rough, and small islands are missing (Natural Earth, 1:10 million). Not for navigation."
        ) : (
          <strong>The coast could not be loaded: no land is shown.</strong>
        )}
      </p>
    </section>
  );
}
