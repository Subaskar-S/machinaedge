import { describe, expect, it } from "vitest";

import { ApiError, ContractError, NetworkError } from "@/lib/api";
import {
  deriveChain,
  deriveNotices,
  outboxBacklog,
  type ConnectivityInput,
} from "@/lib/connectivity";
import { StatusResponse } from "@/lib/schemas";

import { fixture } from "./support";

// The exported sample has no broker link (the export runs without MQTT); a healthy stack has one.
const online = StatusResponse.parse({
  ...(fixture("status-online") as object),
  mqtt: { state: "connected" },
});
const unknown = StatusResponse.parse(fixture("status-unknown"));

function withGateway(change: (status: StatusResponse) => void): StatusResponse {
  const copy = structuredClone(online);
  change(copy);
  return copy;
}

const base = (overrides: Partial<ConnectivityInput> = {}): ConnectivityInput => ({
  status: online,
  statusError: null,
  connection: "live",
  invalidFrames: 0,
  ...overrides,
});

const nodeOf = (input: ConnectivityInput, id: string) =>
  deriveChain(input).find((node) => node.id === id);

describe("deriveChain", () => {
  it("lists the chain in data-flow order", () => {
    expect(deriveChain(base()).map((node) => node.id)).toEqual([
      "machines",
      "gateway",
      "broker",
      "backend",
    ]);
  });

  it("shows how many machines are connected and warns about a degraded link", () => {
    // The real backend fixture has one connected and one degraded machine.
    expect(nodeOf(base(), "machines")).toMatchObject({ tone: "warn", detail: "1 of 2 connected" });
  });

  it("marks a disconnected machine as bad", () => {
    const status = withGateway((s) => {
      for (const link of s.gateway.status?.machine_links ?? []) link.state = "disconnected";
    });
    expect(nodeOf(base({ status }), "machines")).toMatchObject({
      tone: "bad",
      detail: "0 of 2 connected",
    });
  });

  it("does not claim anything about machines or the broker while the gateway is silent", () => {
    const status = withGateway((s) => {
      s.gateway.state = "offline";
      s.gateway.age_seconds = 42;
      s.database.last_telemetry_at = "2020-01-01T00:00:00.000Z"; // nothing is being stored either
    });
    const input = base({ status });
    expect(nodeOf(input, "machines")?.tone).toBe("unknown");
    expect(nodeOf(input, "broker")?.tone).toBe("unknown");
    expect(nodeOf(input, "gateway")).toMatchObject({ tone: "bad", detail: "Silent for 42 s" });
  });

  it("waits quietly before the gateway has reported", () => {
    expect(nodeOf(base({ status: unknown }), "gateway")).toMatchObject({ tone: "unknown" });
  });

  it("shows the outbox backlog on the broker node while delivering", () => {
    const status = withGateway((s) => {
      if (s.gateway.status) s.gateway.status.mqtt.outbox_pending = 312;
    });
    expect(nodeOf(base({ status }), "broker")).toMatchObject({
      tone: "ok",
      detail: "Catching up · 312 records to send",
    });
    expect(outboxBacklog(status)).toBe(312);
  });

  it("flags a broker the gateway cannot reach", () => {
    const status = withGateway((s) => {
      if (s.gateway.status) {
        s.gateway.status.mqtt.state = "reconnecting";
        s.gateway.status.mqtt.outbox_pending = 30;
      }
    });
    expect(nodeOf(base({ status }), "broker")).toMatchObject({
      tone: "warn",
      detail: "Reconnecting · 30 records queued",
    });
  });

  it("reports the backend by the way it fails", () => {
    const detail = (error: unknown) => nodeOf(base({ statusError: error }), "backend")?.detail;
    expect(detail(new NetworkError("x"))).toBe("Cannot be reached");
    expect(detail(new ContractError("/api/status", []))).toBe("Invalid data");
    expect(detail(new ApiError(500, "internal_error", "x", undefined))).toBe("Error response");
  });

  it("is only fully live when the database, the broker link and the socket are all up", () => {
    // The sample from the real backend was taken without a broker, so connect it explicitly.
    const allUp = withGateway((s) => (s.mqtt.state = "connected"));
    expect(nodeOf(base({ status: allUp }), "backend")).toMatchObject({
      tone: "ok",
      detail: "Live",
    });
    expect(nodeOf(base({ status: allUp, connection: "reconnecting" }), "backend")?.tone).toBe(
      "warn",
    );
    const linkDown = withGateway((s) => (s.mqtt.state = "disconnected"));
    expect(nodeOf(base({ status: linkDown }), "backend")?.detail).toBe("Live feed link down");
    const noDb = withGateway((s) => (s.database.state = "unavailable"));
    expect(nodeOf(base({ status: noDb }), "backend")).toMatchObject({
      tone: "warn",
      detail: "Database unavailable",
    });
    const noBroker = withGateway((s) => (s.mqtt.state = "reconnecting"));
    expect(nodeOf(base({ status: noBroker }), "backend")?.detail).toBe("Live feed link down");
  });

  it("flags degraded and failed gateway storage", () => {
    const degraded = withGateway((s) => {
      if (s.gateway.status) s.gateway.status.storage.state = "degraded";
    });
    expect(nodeOf(base({ status: degraded }), "gateway")).toMatchObject({
      tone: "warn",
      detail: "Storage degraded",
    });
  });
});

describe("deriveNotices", () => {
  it("is silent when everything is well", () => {
    expect(deriveNotices(base())).toEqual([]);
  });

  it("tells the offline-first story with the number of records kept safe", () => {
    const status = withGateway((s) => {
      if (s.gateway.status) {
        s.gateway.status.mqtt.state = "disconnected";
        s.gateway.status.mqtt.outbox_pending = 312;
      }
    });
    const [notice] = deriveNotices(base({ status }));
    expect(notice).toMatchObject({ id: "offline-first", tone: "warn", title: "Running offline" });
    expect(notice?.text).toContain("312 records are stored safely on the gateway");
  });

  it("separates an unreachable backend from data that breaks the contract", () => {
    expect(deriveNotices(base({ statusError: new NetworkError("x") }))[0]?.id).toBe("backend");
    expect(deriveNotices(base({ statusError: new ContractError("/api/status", []) }))[0]?.id).toBe(
      "contract",
    );
  });

  it("reports a silent gateway, an interrupted feed and discarded messages", () => {
    const status = withGateway((s) => {
      s.gateway.state = "offline";
      s.gateway.age_seconds = 30;
      s.database.last_telemetry_at = "2020-01-01T00:00:00.000Z"; // nothing is being stored either
    });
    const ids = deriveNotices(base({ status, connection: "reconnecting", invalidFrames: 2 })).map(
      (n) => n.id,
    );
    expect(ids).toEqual(["gateway", "live", "invalid-frames"]);
  });

  it("warns about failed storage because samples can be lost", () => {
    const status = withGateway((s) => {
      if (s.gateway.status) s.gateway.status.storage.state = "failed";
    });
    expect(deriveNotices(base({ status })).map((n) => n.id)).toContain("storage");
  });

  it("pluralises correctly", () => {
    expect(deriveNotices(base({ invalidFrames: 1 }))[0]?.text).toBe(
      "1 live message did not match the data contract and was discarded.",
    );
  });
});

describe("the gateway is silent but still storing", () => {
  const base = StatusResponse.parse(fixture("status-online"));
  const status = (overrides: Record<string, unknown>) =>
    StatusResponse.parse({
      ...base,
      database: { state: "ok", telemetry_rows: 10, ...(overrides["database"] as object) },
      mqtt: { state: "reconnecting" },
      gateway: { state: "offline", age_seconds: 40 },
    });

  it("shows the stored backlog from the database and says the gateway is not lost", () => {
    const input = status({
      database: { outbox_pending: 42, last_telemetry_at: base.timestamp },
    });
    expect(outboxBacklog(input)).toBe(42);
    const notices = deriveNotices({
      status: input,
      statusError: null,
      connection: "live",
      invalidFrames: 0,
    });
    expect(notices.map((notice) => notice.id)).toEqual(["offline-first"]);
    expect(notices[0]?.text).toContain("42 records");
  });

  it("still reports a silent gateway when the database is not receiving samples either", () => {
    const input = status({
      database: { outbox_pending: 0, last_telemetry_at: "2020-01-01T00:00:00.000Z" },
    });
    const notices = deriveNotices({
      status: input,
      statusError: null,
      connection: "live",
      invalidFrames: 0,
    });
    expect(notices.map((notice) => notice.id)).toEqual(["gateway"]);
  });
});

describe("chain while only the broker is out", () => {
  const base2 = StatusResponse.parse(fixture("status-online"));
  const outage = StatusResponse.parse({
    ...base2,
    database: {
      state: "ok",
      telemetry_rows: 10,
      outbox_pending: 90,
      last_telemetry_at: base2.timestamp,
    },
    mqtt: { state: "reconnecting" },
    gateway: { state: "offline", age_seconds: 70 },
  });
  const input = {
    status: outage,
    statusError: null,
    connection: "live",
    invalidFrames: 0,
  } as const;

  it("blames the broker, not the gateway or the machines", () => {
    const nodes = Object.fromEntries(deriveChain(input).map((node) => [node.id, node]));
    expect(nodes["machines"]).toMatchObject({ tone: "ok", detail: "Samples arriving" });
    expect(nodes["gateway"]).toMatchObject({ tone: "ok", detail: "Storing locally" });
    expect(nodes["broker"]).toMatchObject({
      tone: "bad",
      detail: "Unreachable · 90 records queued",
    });
    expect(nodes["backend"]).toMatchObject({ detail: "Live feed paused" });
  });

  it("says it is catching up once the broker is back but the status is still old", () => {
    const back = StatusResponse.parse({ ...outage, mqtt: { state: "connected" } });
    const [notice] = deriveNotices({ ...input, status: back });
    expect(notice).toMatchObject({ id: "offline-first", title: "Catching up" });
    expect(deriveChain({ ...input, status: back }).find((n) => n.id === "broker")?.tone).toBe(
      "warn",
    );
  });
});

describe("a few records in flight are not a backlog", () => {
  it("keeps saying Delivering and hides the stored-locally chip", () => {
    const status = structuredClone(online);
    if (status.gateway.status) status.gateway.status.mqtt.outbox_pending = 4;
    status.database.outbox_pending = 4;
    expect(outboxBacklog(status)).toBe(0);
    const input = { status, statusError: null, connection: "live", invalidFrames: 0 } as const;
    expect(deriveChain(input).find((node) => node.id === "broker")?.detail).toBe("Delivering");
  });
});

describe("an old gateway report must not hide that the broker link is down", () => {
  it("says Unreachable in the first seconds, while the last report still says connected", () => {
    const status = StatusResponse.parse({
      ...structuredClone(StatusResponse.parse(fixture("status-online"))),
      mqtt: { state: "reconnecting" },
    });
    if (status.gateway.status) status.gateway.status.mqtt.outbox_pending = 16;
    status.database.outbox_pending = 16;
    const input = { status, statusError: null, connection: "live", invalidFrames: 0 } as const;
    expect(deriveChain(input).find((node) => node.id === "broker")).toMatchObject({
      tone: "bad",
      detail: "Unreachable · 16 records queued",
    });
  });
});
