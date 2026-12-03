/**
 * The live feed: a pure reducer that folds WebSocket frames into UI state, and a small connection
 * manager that reconnects with back-off.
 *
 * The backend may deliver a message twice (MQTT QoS 1 redelivery, or a snapshot that overlaps a live
 * frame), so every message is de-duplicated on `message_id` / `event_id`. A frame that fails Zod
 * validation is counted and dropped, never rendered (requirement 9.5).
 */
import type { MetricName } from "./metrics";
import { METRICS } from "./metrics";
import {
  WsFrame,
  type AnomalyEvent,
  type ConnectivityStatus,
  type TelemetryMessage,
} from "./schemas";

export const SERIES_CAPACITY = 300; // five minutes at one sample per second
export const ANOMALY_CAPACITY = 100;
export const SEEN_CAPACITY = 2000;

export interface SeriesPoint {
  /** Sample time, milliseconds since the epoch. */
  readonly t: number;
  readonly values: Readonly<Partial<Record<MetricName, number>>>;
  readonly sequence: number;
}

export interface LiveState {
  readonly latest: Readonly<Record<string, TelemetryMessage>>;
  readonly series: Readonly<Record<string, readonly SeriesPoint[]>>;
  /** Newest first. */
  readonly anomalies: readonly AnomalyEvent[];
  readonly status: ConnectivityStatus | null;
  readonly seen: ReadonlySet<string>;
  readonly seenOrder: readonly string[];
  readonly invalidFrames: number;
}

export const initialLiveState: LiveState = {
  latest: {},
  series: {},
  anomalies: [],
  status: null,
  seen: new Set(),
  seenOrder: [],
  invalidFrames: 0,
};

export type LiveAction =
  | { type: "frame"; frame: WsFrame }
  | { type: "invalid" }
  | { type: "seed"; anomalies: readonly AnomalyEvent[] };

function remember(state: LiveState, id: string): Pick<LiveState, "seen" | "seenOrder"> {
  const order = [...state.seenOrder, id];
  const seen = new Set(state.seen).add(id);
  while (order.length > SEEN_CAPACITY) {
    const oldest = order.shift();
    if (oldest !== undefined) {
      seen.delete(oldest);
    }
  }
  return { seen, seenOrder: order };
}

export function toPoint(sample: TelemetryMessage): SeriesPoint {
  const values: Partial<Record<MetricName, number>> = {};
  for (const { key } of METRICS) {
    const reading = sample.metrics[key];
    if (reading) {
      values[key] = reading.value;
    }
  }
  return { t: Date.parse(sample.timestamp), values, sequence: sample.sequence };
}

/** Insert keeping time order. Samples nearly always arrive in order, so the append path is the norm. */
function insertPoint(points: readonly SeriesPoint[], point: SeriesPoint): readonly SeriesPoint[] {
  const last = points.at(-1);
  let next: SeriesPoint[];
  if (last === undefined || point.t >= last.t) {
    next = [...points, point];
  } else {
    next = [...points, point].sort((a, b) => a.t - b.t || a.sequence - b.sequence);
  }
  return next.length > SERIES_CAPACITY ? next.slice(next.length - SERIES_CAPACITY) : next;
}

function newer(candidate: TelemetryMessage, current: TelemetryMessage | undefined): boolean {
  if (current === undefined) {
    return true;
  }
  const delta = Date.parse(candidate.timestamp) - Date.parse(current.timestamp);
  return delta > 0 || (delta === 0 && candidate.sequence >= current.sequence);
}

function mergeAnomalies(
  existing: readonly AnomalyEvent[],
  incoming: readonly AnomalyEvent[],
): readonly AnomalyEvent[] {
  const byId = new Map(existing.map((event) => [event.event_id, event]));
  for (const event of incoming) {
    byId.set(event.event_id, event);
  }
  return [...byId.values()]
    .sort((a, b) => Date.parse(b.timestamp) - Date.parse(a.timestamp))
    .slice(0, ANOMALY_CAPACITY);
}

export function liveReducer(state: LiveState, action: LiveAction): LiveState {
  switch (action.type) {
    case "invalid":
      return { ...state, invalidFrames: state.invalidFrames + 1 };
    case "seed": {
      const fresh = action.anomalies.filter((event) => !state.seen.has(event.event_id));
      let next = state;
      for (const event of fresh) {
        next = { ...next, ...remember(next, event.event_id) };
      }
      return { ...next, anomalies: mergeAnomalies(state.anomalies, fresh) };
    }
    case "frame": {
      const { frame } = action;
      if (frame.type === "status") {
        return { ...state, status: frame.data };
      }
      if (frame.type === "anomaly") {
        if (state.seen.has(frame.data.event_id)) {
          return state;
        }
        return {
          ...state,
          ...remember(state, frame.data.event_id),
          anomalies: mergeAnomalies(state.anomalies, [frame.data]),
        };
      }
      const sample = frame.data;
      if (state.seen.has(sample.message_id)) {
        return state;
      }
      const machine = sample.machine_id;
      return {
        ...state,
        ...remember(state, sample.message_id),
        latest: newer(sample, state.latest[machine])
          ? { ...state.latest, [machine]: sample }
          : state.latest,
        series: {
          ...state.series,
          [machine]: insertPoint(state.series[machine] ?? [], toPoint(sample)),
        },
      };
    }
  }
}

export type ParsedFrame = { ok: true; frame: WsFrame } | { ok: false };

export function parseFrame(raw: unknown): ParsedFrame {
  if (typeof raw !== "string") {
    return { ok: false };
  }
  let json: unknown;
  try {
    json = JSON.parse(raw);
  } catch {
    return { ok: false };
  }
  const parsed = WsFrame.safeParse(json);
  return parsed.success ? { ok: true, frame: parsed.data } : { ok: false };
}

// ------------------------------------------------------------------ connection

export type ConnectionState = "connecting" | "live" | "reconnecting";

/** The few members of `WebSocket` the manager uses, so tests can supply a fake. */
export interface SocketLike {
  onopen: ((event: unknown) => void) | null;
  onmessage: ((event: { data: unknown }) => void) | null;
  onclose: ((event: unknown) => void) | null;
  onerror: ((event: unknown) => void) | null;
  close(): void;
}

export interface LiveConnectionOptions {
  url: string;
  onFrame: (frame: WsFrame) => void;
  onInvalid: () => void;
  onState: (state: ConnectionState) => void;
  createSocket?: (url: string) => SocketLike;
  random?: () => number;
}

export const BACKOFF_BASE_MS = 1000;
export const BACKOFF_MAX_MS = 15000;

/** 1 s, 2 s, 4 s, ... capped at 15 s, with up to 20 % jitter so clients do not reconnect in step. */
export function backoffDelay(attempt: number, random: () => number = Math.random): number {
  const base = Math.min(BACKOFF_BASE_MS * 2 ** Math.max(0, attempt), BACKOFF_MAX_MS);
  return Math.round(base * (1 + 0.2 * random()));
}

export class LiveConnection {
  private socket: SocketLike | null = null;
  private timer: ReturnType<typeof setTimeout> | null = null;
  private attempt = 0;
  private stopped = true;

  constructor(private readonly options: LiveConnectionOptions) {}

  start(): void {
    if (!this.stopped) {
      return;
    }
    this.stopped = false;
    this.attempt = 0;
    this.options.onState("connecting");
    this.open();
  }

  stop(): void {
    this.stopped = true;
    if (this.timer !== null) {
      clearTimeout(this.timer);
      this.timer = null;
    }
    if (this.socket) {
      this.socket.onclose = null;
      this.socket.close();
      this.socket = null;
    }
  }

  private open(): void {
    const create =
      this.options.createSocket ?? ((url: string) => new WebSocket(url) as unknown as SocketLike);
    const socket = create(this.options.url);
    this.socket = socket;
    socket.onopen = () => {
      this.options.onState("live");
    };
    socket.onmessage = (event) => {
      this.attempt = 0; // a working connection earns a fresh back-off
      const parsed = parseFrame(event.data);
      if (parsed.ok) {
        this.options.onFrame(parsed.frame);
      } else {
        this.options.onInvalid();
      }
    };
    socket.onerror = () => {
      // The close event that follows does the reconnecting.
    };
    socket.onclose = () => {
      if (this.stopped || this.socket !== socket) {
        return;
      }
      this.socket = null;
      this.options.onState("reconnecting");
      const delay = backoffDelay(this.attempt, this.options.random);
      this.attempt += 1;
      this.timer = setTimeout(() => {
        this.timer = null;
        if (!this.stopped) {
          this.open();
        }
      }, delay);
    };
  }
}
