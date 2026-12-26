import { type GeoJSONSource, Map as Chart, Marker, NavigationControl, ScaleControl, setWorkerUrl } from "maplibre-gl";
import "maplibre-gl/dist/maplibre-gl.css";
import workerUrl from "maplibre-gl/dist/maplibre-gl-worker.mjs?worker&url";
import { useEffect, useRef, useState } from "react";
import { loadCoast } from "./coast";
import { dotSize, lineUp, type Side, sideFor } from "./labels";
import "./map.css";
import { courseLine, courseMs, headingLine, historyLine, historyMs, linesOff } from "./map-settings";
import { useSetting } from "./setting";
import { theme } from "./theme";
import { age, inDegrees } from "./value";
import type { Robot } from "./robot";
import { isOnMap, type Place } from "./track";

export type Choice = { id?: string; showOnMap: boolean };

setWorkerUrl(workerUrl);

const nearZoom = 16;
const flightMs = 2500;
const dotsBelowZoom = 14;
const shoreTolerancePx = 1;
const colors = () =>
  theme.get() === "dark"
    ? { sea: "#10222c", land: "#26313a", shore: "#4b5b66" }
    : { sea: "#d3e6ee", land: "#f4f2ec", shore: "#a9b4ba" };
const courseColor = () => (theme.get() === "dark" ? "#ffcb3d" : "#b45f06");
const trackColor = () => (theme.get() === "dark" ? "#5cc8e8" : "#0b7394");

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

function drawPointer() {
  const pointer = document.createElement("div");
  pointer.className = "pointer";
  pointer.innerHTML = `<svg viewBox="-60 -60 120 120" aria-hidden="true"><path class="heading" d="M0-12V-34"/><path class="hull" d="M0-14C6-7 7-1 7 11H-7C-7-1-6-7 0-14z"/></svg>`;
  return pointer;
}

class Mark {
  private readonly button = document.createElement("button");
  private readonly label = document.createElement("span");
  private readonly marker = new Marker({ element: this.button, anchor: "left", offset: [-dotSize / 2, 0] });
  private readonly pointer = drawPointer();
  private readonly pointerMarker = new Marker({
    element: this.pointer,
    rotationAlignment: "map",
    pitchAlignment: "map",
  });
  private readonly courseId: string;
  private side: Side = "beside";
  private drawn = "";

  constructor(
    private readonly chart: Chart,
    private readonly robot: Robot,
    place: Place,
    choose: () => void,
  ) {
    this.button.classList.add("mark");
    this.button.append(this.label);
    this.button.onclick = choose;
    this.courseId = `${robot.id} course`;
    chart.addSource(robot.id, { type: "geojson", data: lines([]) });
    chart.addLayer({ id: robot.id, type: "line", source: robot.id, paint: { "line-color": trackColor(), "line-width": 2.5 } });
    chart.addSource(this.courseId, { type: "geojson", data: lines([]) });
    chart.addLayer({
      id: this.courseId,
      type: "line",
      source: this.courseId,
      minzoom: dotsBelowZoom,
      paint: { "line-color": courseColor(), "line-width": 4.5, "line-dasharray": [1.6, 1] },
    });
    this.pointerMarker.setLngLat(place).addTo(chart);
    this.marker.setLngLat(place).addTo(chart);
  }

  get spot() {
    const { x, y } = this.chart.project(this.marker.getLngLat());
    const { heading, track } = this.robot;
    const isDot = this.chart.getZoom() < dotsBelowZoom;
    const { motion } = track;
    const ways = motion ? [motion.course, motion.course + Math.PI] : [];
    if (heading !== undefined) ways.push(heading);
    const bearing = (this.chart.getBearing() * Math.PI) / 180;
    this.side = sideFor(isDot || track.isOld(performance.now()) ? [] : ways.map((way) => way - bearing), this.side);
    return { x, y, labelWidth: this.label.offsetWidth, side: this.side };
  }

  moveLabel({ right, down }: { right: number; down: number }) {
    this.label.style.translate = `${right}px ${down}px`;
  }

  recolor() {
    this.chart.setPaintProperty(this.robot.id, "line-color", trackColor());
    this.chart.setPaintProperty(this.courseId, "line-color", courseColor());
  }

  show(place: Place, chosen: boolean) {
    const { id, name, track } = this.robot;
    const now = performance.now();
    const old = track.isOld(now);
    this.marker.setLngLat(place);
    this.label.textContent = (name || id.slice(0, 8)) + (old ? `, ${age(now - track.placedAt)} ago` : "");
    this.button.ariaPressed = String(chosen);
    this.button.classList.toggle("old", old);
    const heading = old ? undefined : this.robot.heading;
    const motion = old ? undefined : track.motion;
    this.button.title = [
      heading !== undefined && `heading ${inDegrees(heading)}`,
      motion && `course ${inDegrees(motion.course)} at ${motion.speed.toFixed(1)} m/s`,
    ]
      .filter(Boolean)
      .join(", ");
    this.button.classList.toggle("pointed", heading !== undefined);
    this.pointer.classList.toggle("chosen", chosen);
    this.pointer.classList.toggle("bare", headingLine.get() === "off");
    this.pointer.hidden = heading === undefined;
    this.pointerMarker.setLngLat(place).setRotation(((heading ?? 0) * 180) / Math.PI);
    this.chart.getSource<GeoJSONSource>(this.courseId)?.setData(lines(motion ? [track.ahead(courseMs())] : []));
    const history = track.history(historyMs());
    const version = `${track.changes} ${history.flat().length}`;
    if (this.drawn === version) return;
    this.drawn = version;
    this.chart.getSource<GeoJSONSource>(id)?.setData(lines(history));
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
  useSetting(historyLine);
  useSetting(headingLine);
  useSetting(courseLine);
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
    const chooseDots = () => container.current?.classList.toggle("dots", opened.getZoom() < dotsBelowZoom);
    chooseDots();
    opened.on("zoom", chooseDots);
    opened.on("moveend", () => placeLabels(marks));
    const recolor = () => {
      const { sea, land, shore } = colors();
      opened.setPaintProperty("sea", "background-color", sea);
      opened.setPaintProperty("land", "fill-color", land);
      opened.setPaintProperty("shore", "line-color", shore);
      for (const mark of marks.values()) mark.recolor();
    };
    const forget = theme.follow(recolor);
    return () => {
      forget();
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
        {linesOff()}
        {coastNotes[coast]}
      </p>
    </section>
  );
}
