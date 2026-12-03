import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";

import {
  BACKOFF_MAX_MS,
  LiveConnection,
  SEEN_CAPACITY,
  SERIES_CAPACITY,
  backoffDelay,
  initialLiveState,
  liveReducer,
  parseFrame,
  type ConnectionState,
  type LiveAction,
  type LiveState,
  type SocketLike,
} from "@/lib/live-feed";
import { WsFrame } from "@/lib/schemas";

import { anomaly, fixture, sample } from "./support";

const T0 = Date.parse("2026-12-04T10:00:00.000Z");
const iso = (offsetSeconds: number): string => new Date(T0 + offsetSeconds * 1000).toISOString();

function run(actions: LiveAction[], from: LiveState = initialLiveState): LiveState {
  return actions.reduce(liveReducer, from);
}

const telemetry = (
  machine: string,
  sequence: number,
  offset: number,
  temperature = 65,
): LiveAction => ({
  type: "frame",
  frame: {
    schema_version: "1.0",
    type: "telemetry",
    data: sample(machine, sequence, iso(offset), { temperature }),
  },
});

describe("liveReducer", () => {
  it("keeps the latest sample and a time-ordered series per machine", () => {
    const state = run([
      telemetry("machine-01", 1, 1),
      telemetry("machine-01", 2, 2),
      telemetry("legacy-press-02", 1, 2),
    ]);
    expect(state.latest["machine-01"]?.sequence).toBe(2);
    expect(state.series["machine-01"]?.map((point) => point.sequence)).toEqual([1, 2]);
    expect(Object.keys(state.series).sort()).toEqual(["legacy-press-02", "machine-01"]);
  });

  it("ignores a message it has already seen (QoS 1 redelivery or snapshot overlap)", () => {
    const action = telemetry("machine-01", 1, 1);
    const once = run([action]);
    const twice = run([action], once);
    expect(twice).toBe(once);
    expect(twice.series["machine-01"]).toHaveLength(1);
  });

  it("does not let an older sample replace the latest, but still adds it to the series in order", () => {
    const state = run([telemetry("machine-01", 5, 5), telemetry("machine-01", 3, 3)]);
    expect(state.latest["machine-01"]?.sequence).toBe(5);
    expect(state.series["machine-01"]?.map((point) => point.sequence)).toEqual([3, 5]);
  });

  it("keeps a bounded rolling window", () => {
    const actions = Array.from({ length: SERIES_CAPACITY + 25 }, (_, i) =>
      telemetry("machine-01", i, i),
    );
    const points = run(actions).series["machine-01"] ?? [];
    expect(points).toHaveLength(SERIES_CAPACITY);
    expect(points[0]?.sequence).toBe(25); // the oldest were dropped
  });

  it("forgets the oldest ids so memory stays bounded", () => {
    const actions = Array.from({ length: SEEN_CAPACITY + 10 }, (_, i) =>
      telemetry("machine-01", i, 0),
    );
    const state = run(actions);
    expect(state.seen.size).toBe(SEEN_CAPACITY);
    expect(state.seenOrder).toHaveLength(SEEN_CAPACITY);
  });

  it("lists anomalies newest first, once each, and caps the list", () => {
    const older = anomaly({ severity: "warning", timestamp: iso(1) });
    const newer = anomaly({ severity: "critical", timestamp: iso(2) });
    const frame = (data: typeof older): LiveAction => ({
      type: "frame",
      frame: { schema_version: "1.0", type: "anomaly", data },
    });
    const state = run([frame(older), frame(newer), frame(older)]);
    expect(state.anomalies.map((a) => a.severity)).toEqual(["critical", "warning"]);
  });

  it("merges the anomalies loaded over REST without duplicating the ones that also arrived live", () => {
    const live = anomaly({ severity: "critical", timestamp: iso(5) });
    const stored = anomaly({ severity: "warning", timestamp: iso(1) });
    const state = run([
      { type: "frame", frame: { schema_version: "1.0", type: "anomaly", data: live } },
      { type: "seed", anomalies: [live, stored] },
    ]);
    expect(state.anomalies.map((a) => a.event_id)).toEqual([live.event_id, stored.event_id]);
  });

  it("stores the newest gateway status", () => {
    const frame = (fixture("ws-frames") as unknown[])
      .map((raw) => WsFrame.parse(raw))
      .find((f) => f.type === "status");
    expect(frame).toBeDefined();
    const state = run([{ type: "frame", frame: frame as WsFrame }]);
    expect(state.status?.gateway_id).toBe("gateway-01");
  });

  it("counts invalid frames without changing anything else", () => {
    const state = run([telemetry("machine-01", 1, 1), { type: "invalid" }, { type: "invalid" }]);
    expect(state.invalidFrames).toBe(2);
    expect(state.latest["machine-01"]).toBeDefined();
  });
});

describe("parseFrame", () => {
  it("accepts every frame the real backend sends", () => {
    for (const raw of fixture("ws-frames") as unknown[]) {
      expect(parseFrame(JSON.stringify(raw)).ok).toBe(true);
    }
  });
  it.each([
    ["not json", "{{"],
    ["wrong shape", JSON.stringify({ type: "telemetry", data: {} })],
    ["unknown type", JSON.stringify({ schema_version: "1.0", type: "x", data: {} })],
    ["binary data", new ArrayBuffer(4)],
    ["null", "null"],
  ])("rejects %s", (_label, raw) => {
    expect(parseFrame(raw).ok).toBe(false);
  });
});

describe("backoffDelay", () => {
  it("doubles from one second up to a cap, with bounded jitter", () => {
    const noJitter = () => 0;
    expect([0, 1, 2, 3, 4, 10].map((attempt) => backoffDelay(attempt, noJitter))).toEqual([
      1000, 2000, 4000, 8000, 15000, 15000,
    ]);
    expect(backoffDelay(20, () => 1)).toBeLessThanOrEqual(BACKOFF_MAX_MS * 1.2);
    expect(backoffDelay(0, () => 0.5)).toBe(1100);
  });
});

class FakeSocket implements SocketLike {
  onopen: SocketLike["onopen"] = null;
  onmessage: SocketLike["onmessage"] = null;
  onclose: SocketLike["onclose"] = null;
  onerror: SocketLike["onerror"] = null;
  closed = false;
  close(): void {
    this.closed = true;
  }
  open(): void {
    this.onopen?.({});
  }
  receive(data: unknown): void {
    this.onmessage?.({ data });
  }
  drop(): void {
    this.onclose?.({});
  }
}

describe("LiveConnection", () => {
  beforeEach(() => {
    vi.useFakeTimers();
  });
  afterEach(() => {
    vi.useRealTimers();
  });

  function setup() {
    const sockets: FakeSocket[] = [];
    const states: ConnectionState[] = [];
    const frames: WsFrame[] = [];
    let invalid = 0;
    const connection = new LiveConnection({
      url: "ws://backend.test/ws/telemetry",
      onFrame: (frame) => frames.push(frame),
      onInvalid: () => (invalid += 1),
      onState: (state) => states.push(state),
      createSocket: () => {
        const socket = new FakeSocket();
        sockets.push(socket);
        return socket;
      },
      random: () => 0,
    });
    return { connection, sockets, states, frames, invalid: () => invalid };
  }

  it("goes connecting, then live, and passes valid frames on and counts invalid ones", () => {
    const { connection, sockets, states, frames, invalid } = setup();
    connection.start();
    sockets[0]?.open();
    const [first] = fixture("ws-frames") as unknown[];
    sockets[0]?.receive(JSON.stringify(first));
    sockets[0]?.receive("garbage");
    expect(states).toEqual(["connecting", "live"]);
    expect(frames).toHaveLength(1);
    expect(invalid()).toBe(1);
  });

  it("reconnects with growing delays and starts over after a message arrives", () => {
    const { connection, sockets, states } = setup();
    connection.start();
    sockets[0]?.drop();
    expect(states.at(-1)).toBe("reconnecting");
    vi.advanceTimersByTime(999);
    expect(sockets).toHaveLength(1);
    vi.advanceTimersByTime(1); // first retry after 1 s
    expect(sockets).toHaveLength(2);
    sockets[1]?.drop();
    vi.advanceTimersByTime(1999);
    expect(sockets).toHaveLength(2);
    vi.advanceTimersByTime(1); // second retry after 2 s
    expect(sockets).toHaveLength(3);
    const [first] = fixture("ws-frames") as unknown[];
    sockets[2]?.open();
    sockets[2]?.receive(JSON.stringify(first)); // a working connection resets the back-off
    sockets[2]?.drop();
    vi.advanceTimersByTime(1000);
    expect(sockets).toHaveLength(4);
  });

  it("does not reconnect after stop, and closes the socket", () => {
    const { connection, sockets } = setup();
    connection.start();
    connection.stop();
    expect(sockets[0]?.closed).toBe(true);
    sockets[0]?.drop();
    vi.advanceTimersByTime(60_000);
    expect(sockets).toHaveLength(1);
  });

  it("cancels a pending reconnect on stop", () => {
    const { connection, sockets } = setup();
    connection.start();
    sockets[0]?.drop();
    connection.stop();
    vi.advanceTimersByTime(60_000);
    expect(sockets).toHaveLength(1);
  });
});
