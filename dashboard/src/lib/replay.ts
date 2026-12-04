/**
 * Pure logic of the replay ("digital twin") view: which sample was current at a moment, how the
 * playback clock advances, which range to load. No React and no clock: everything is a function of
 * its arguments, so it can be tested exhaustively.
 */
import type { AnomalyEvent, TelemetryMessage } from "./schemas";

export const SPEEDS = [1, 2, 5, 10, 30] as const;
export type Speed = (typeof SPEEDS)[number];

/** Playback ticks this often; the position moves by `tick * speed` each time. */
export const TICK_MS = 100;
export const CHART_POINT_LIMIT = 1200;

/** Milliseconds since the epoch of a sample. */
export const timeOf = (sample: TelemetryMessage): number => Date.parse(sample.timestamp);

/**
 * The sample that was current at `position`: the newest one at or before it. Before the first
 * sample there is none (the machine had not reported yet). `samples` must be sorted by time.
 */
export function sampleAt(
  samples: readonly TelemetryMessage[],
  position: number,
): TelemetryMessage | undefined {
  let low = 0;
  let high = samples.length - 1;
  let found = -1;
  while (low <= high) {
    const middle = (low + high) >> 1;
    const candidate = samples[middle];
    if (candidate !== undefined && timeOf(candidate) <= position) {
      found = middle;
      low = middle + 1;
    } else {
      high = middle - 1;
    }
  }
  return found === -1 ? undefined : samples[found];
}

/** Index of the first sample after `position` (the number of samples at or before it). */
export function countUpTo(samples: readonly TelemetryMessage[], position: number): number {
  let low = 0;
  let high = samples.length;
  while (low < high) {
    const middle = (low + high) >> 1;
    const candidate = samples[middle];
    if (candidate !== undefined && timeOf(candidate) <= position) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  return low;
}

/** Events that had happened by `position`, newest first. `events` may be in any order. */
export function eventsUpTo(events: readonly AnomalyEvent[], position: number): AnomalyEvent[] {
  return events
    .filter((event) => Date.parse(event.timestamp) <= position)
    .sort((a, b) => Date.parse(b.timestamp) - Date.parse(a.timestamp));
}

export interface Playback {
  readonly position: number;
  readonly finished: boolean;
}

/** Moves the position forward by `deltaMs` of wall time at `speed`, and stops at `end`. */
export function advance(position: number, deltaMs: number, speed: number, end: number): Playback {
  const next = position + deltaMs * speed;
  return next >= end ? { position: end, finished: true } : { position: next, finished: false };
}

export function clamp(value: number, low: number, high: number): number {
  return Math.min(Math.max(value, low), high);
}

/** 0 to 100, where `t` lies in `[start, end]`. A zero-length range maps everything to 0. */
export function percentOf(t: number, start: number, end: number): number {
  return end <= start ? 0 : clamp(((t - start) / (end - start)) * 100, 0, 100);
}

/**
 * The median gap between samples: the natural step of the scrubber. Falls back to one second when
 * there are fewer than two samples.
 */
export function sampleInterval(samples: readonly TelemetryMessage[]): number {
  const gaps: number[] = [];
  for (let index = 1; index < samples.length; index += 1) {
    const previous = samples[index - 1];
    const current = samples[index];
    if (previous !== undefined && current !== undefined) {
      const gap = timeOf(current) - timeOf(previous);
      if (gap > 0) gaps.push(gap);
    }
  }
  if (gaps.length === 0) return 1000;
  gaps.sort((a, b) => a - b);
  return gaps[gaps.length >> 1] ?? 1000;
}

export interface Point {
  readonly t: number;
  readonly v: number;
}

/**
 * Reduces a series to about `limit` points for drawing, without losing the peaks: each bucket keeps
 * its lowest and highest point, in time order, and the first and last points are always kept.
 */
export function downsample(points: readonly Point[], limit: number): Point[] {
  if (points.length <= limit || limit < 4) {
    return [...points];
  }
  const buckets = Math.floor((limit - 2) / 2);
  const size = (points.length - 2) / buckets;
  const first = points[0];
  const last = points.at(-1);
  if (first === undefined || last === undefined) return [];
  const result: Point[] = [first];
  for (let bucket = 0; bucket < buckets; bucket += 1) {
    const from = 1 + Math.floor(bucket * size);
    const to = Math.min(1 + Math.floor((bucket + 1) * size), points.length - 1);
    let low: Point | undefined;
    let high: Point | undefined;
    for (let index = from; index < to; index += 1) {
      const point = points[index];
      if (point === undefined) continue;
      if (low === undefined || point.v < low.v) low = point;
      if (high === undefined || point.v > high.v) high = point;
    }
    if (low !== undefined && high !== undefined) {
      const [earlier, later]: [Point, Point] = low.t <= high.t ? [low, high] : [high, low];
      result.push(earlier);
      if (later !== earlier) result.push(later);
    }
  }
  result.push(last);
  return result;
}

export type RangePreset = "5m" | "15m" | "1h" | "6h" | "event";

export const PRESET_LABEL: Record<RangePreset, string> = {
  "5m": "Last 5 min",
  "15m": "Last 15 min",
  "1h": "Last hour",
  "6h": "Last 6 hours",
  event: "Around last event",
};

const MINUTE = 60_000;
const AROUND_EVENT_BEFORE = 3 * MINUTE;
const AROUND_EVENT_AFTER = 1 * MINUTE;

export interface TimeRange {
  readonly from: number;
  readonly to: number;
}

/**
 * The range a preset stands for. "Around last event" shows the build-up to the newest anomaly and
 * a little after it; without any event it falls back to the last 15 minutes.
 */
export function rangeFor(
  preset: RangePreset,
  now: number,
  lastEvent: number | undefined,
): TimeRange {
  switch (preset) {
    case "5m":
      return { from: now - 5 * MINUTE, to: now };
    case "15m":
      return { from: now - 15 * MINUTE, to: now };
    case "1h":
      return { from: now - 60 * MINUTE, to: now };
    case "6h":
      return { from: now - 360 * MINUTE, to: now };
    case "event":
      return lastEvent === undefined
        ? { from: now - 15 * MINUTE, to: now }
        : {
            from: lastEvent - AROUND_EVENT_BEFORE,
            to: Math.min(now, lastEvent + AROUND_EVENT_AFTER),
          };
  }
}

/** The API wants UTC with a trailing Z. */
export function toApiTime(ms: number): string {
  return new Date(ms).toISOString();
}

/** "0:42 left" style distance of the position from the end of the range. */
export function formatRemaining(position: number, end: number): string {
  const seconds = Math.max(0, Math.round((end - position) / 1000));
  const minutes = Math.floor(seconds / 60);
  return `${minutes}:${String(seconds % 60).padStart(2, "0")} left`;
}

/** Where an event sits on the scrubber, 0 to 100, for the flags above the slider. */
export interface Flag {
  readonly id: string;
  readonly t: number;
  readonly percent: number;
  readonly severity: AnomalyEvent["severity"];
  readonly label: string;
}

/** Flags for the events inside `[start, end]`, in time order. */
export function flagsFor(events: readonly AnomalyEvent[], start: number, end: number): Flag[] {
  return events
    .map((event) => ({ event, t: Date.parse(event.timestamp) }))
    .filter(({ t }) => t >= start && t <= end)
    .sort((a, b) => a.t - b.t)
    .map(({ event, t }) => ({
      id: event.event_id,
      t,
      percent: percentOf(t, start, end),
      severity: event.severity,
      label: `${event.machine_id}: ${event.message}`,
    }));
}

/**
 * Where to start playback: a little before the newest event of the range so the build-up is seen,
 * otherwise the beginning of the range.
 */
export function startPosition(range: TimeRange, events: readonly AnomalyEvent[]): number {
  const times = events
    .map((event) => Date.parse(event.timestamp))
    .filter((t) => t >= range.from && t <= range.to);
  const last = times.length > 0 ? Math.max(...times) : undefined;
  return last === undefined ? range.from : clamp(last - AROUND_EVENT_BEFORE, range.from, range.to);
}

/** Time of the closest event before (`-1`) or after (`1`) `position`, if there is one. */
export function adjacentEvent(
  events: readonly AnomalyEvent[],
  position: number,
  direction: -1 | 1,
): number | undefined {
  const times = events.map((event) => Date.parse(event.timestamp));
  const candidates = times.filter((t) => (direction === 1 ? t > position : t < position));
  if (candidates.length === 0) return undefined;
  return direction === 1 ? Math.min(...candidates) : Math.max(...candidates);
}

export interface FlagCluster {
  readonly id: string;
  /** Time of the first event of the cluster: where a click jumps to. */
  readonly t: number;
  readonly percent: number;
  readonly severity: AnomalyEvent["severity"];
  readonly count: number;
  readonly label: string;
}

const SEVERITY_RANK: Record<AnomalyEvent["severity"], number> = {
  warning: 0,
  high: 1,
  critical: 2,
};

/**
 * Merges flags that are closer than `minGapPercent` of the range into one, so that buttons never
 * overlap. The cluster takes the worst severity and the position of its first flag.
 */
export function clusterFlags(flags: readonly Flag[], minGapPercent: number): FlagCluster[] {
  const clusters: FlagCluster[] = [];
  for (const flag of flags) {
    const last = clusters.at(-1);
    if (last !== undefined && flag.percent - last.percent < minGapPercent) {
      clusters[clusters.length - 1] = {
        ...last,
        count: last.count + 1,
        severity:
          SEVERITY_RANK[flag.severity] > SEVERITY_RANK[last.severity]
            ? flag.severity
            : last.severity,
        label: `${last.count + 1} events, first: ${last.label.replace(/^\d+ events, first: /, "")}`,
      };
    } else {
      clusters.push({ ...flag, count: 1 });
    }
  }
  return clusters;
}
