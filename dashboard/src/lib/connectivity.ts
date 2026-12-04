/**
 * Turns what the backend reports into the connectivity chain and the notices above the dashboard.
 * Pure functions: the wording and the rules live here, the components only draw them.
 */
import { ApiError, ContractError, NetworkError } from "./api";
import type { ConnectionState } from "./live-feed";
import type { StatusResponse } from "./schemas";

export type NodeTone = "ok" | "warn" | "bad" | "unknown";

export interface ChainNode {
  readonly id: "machines" | "gateway" | "broker" | "backend";
  readonly label: string;
  readonly tone: NodeTone;
  readonly detail: string;
}

export interface Notice {
  readonly id: string;
  readonly tone: "warn" | "bad";
  readonly title: string;
  readonly text: string;
}

export interface ConnectivityInput {
  status: StatusResponse | null;
  statusError: unknown;
  connection: ConnectionState;
  invalidFrames: number;
}

/** A few records are always on their way to the broker; only more than this counts as a backlog. */
export const IN_FLIGHT_RECORDS = 10;
function plural(count: number, word: string): string {
  return `${count} ${word}${count === 1 ? "" : "s"}`;
}

function seconds(value: number | undefined): string {
  if (value === undefined) return "";
  return value < 90 ? `${Math.round(value)} s` : `${Math.round(value / 60)} min`;
}

export function deriveChain({ status, statusError, connection }: ConnectivityInput): ChainNode[] {
  const gateway = status?.gateway;
  const report = gateway?.state === "online" ? gateway.status : undefined;

  // Machines: only the gateway can see them, so they are unknown while it is not reporting.
  const storing = gatewayStoringSilently(status);
  const queued = outboxBacklog(status);
  const queuedText = queued > 0 ? ` · ${plural(queued, "record")} queued` : "";
  let machines: ChainNode;
  if (report === undefined && storing) {
    machines = { id: "machines", label: "Machines", tone: "ok", detail: "Samples arriving" };
  } else if (report === undefined) {
    machines = { id: "machines", label: "Machines", tone: "unknown", detail: "Not reported" };
  } else {
    const links = report.machine_links;
    const connected = links.filter((link) => link.state === "connected").length;
    const down = links.filter((link) => link.state === "disconnected").length;
    machines = {
      id: "machines",
      label: "Machines",
      tone: down > 0 ? "bad" : connected < links.length ? "warn" : "ok",
      detail: links.length === 0 ? "None configured" : `${connected} of ${links.length} connected`,
    };
  }

  let gatewayNode: ChainNode;
  if (gateway === undefined || gateway.state === "unknown") {
    gatewayNode = {
      id: "gateway",
      label: "Gateway",
      tone: "unknown",
      detail: "Waiting for its status",
    };
  } else if (storing) {
    gatewayNode = { id: "gateway", label: "Gateway", tone: "ok", detail: "Storing locally" };
  } else if (gateway.state === "offline") {
    gatewayNode = {
      id: "gateway",
      label: "Gateway",
      tone: "bad",
      detail: `Silent for ${seconds(gateway.age_seconds)}`,
    };
  } else {
    const storage = report?.storage.state ?? "ok";
    gatewayNode = {
      id: "gateway",
      label: "Gateway",
      tone: storage === "failed" ? "bad" : storage === "degraded" ? "warn" : "ok",
      detail:
        storage === "ok"
          ? "Reporting"
          : storage === "degraded"
            ? "Storage degraded"
            : "Storage failed",
    };
  }

  let broker: ChainNode;
  // The gateway's last report cannot be newer than the backend's link to the broker: while that
  // link is down, "connected" in an old report is stale.
  const brokerLinkDown = status !== null && status.mqtt.state !== "connected";
  if (
    status !== null &&
    ((report === undefined && storing) || (report !== undefined && brokerLinkDown))
  ) {
    const back = status.mqtt.state === "connected";
    broker = {
      id: "broker",
      label: "MQTT broker",
      tone: back ? "warn" : "bad",
      detail: back
        ? `Catching up${queued > 0 ? ` · ${plural(queued, "record")} to send` : ""}`
        : `Unreachable${queuedText}`,
    };
  } else if (report === undefined) {
    broker = { id: "broker", label: "MQTT broker", tone: "unknown", detail: "Not reported" };
  } else {
    const connected = report.mqtt.state === "connected";
    broker = {
      id: "broker",
      label: "MQTT broker",
      tone:
        report.mqtt.state === "connected"
          ? "ok"
          : report.mqtt.state === "reconnecting"
            ? "warn"
            : "bad",
      detail: connected
        ? queued > 0
          ? `Catching up · ${plural(queued, "record")} to send`
          : "Delivering"
        : `${report.mqtt.state === "reconnecting" ? "Reconnecting" : "Disconnected"}${queuedText}`,
    };
  }

  let backend: ChainNode;
  if (statusError !== null && statusError !== undefined) {
    const detail =
      statusError instanceof ContractError
        ? "Invalid data"
        : statusError instanceof ApiError
          ? "Error response"
          : statusError instanceof NetworkError
            ? "Cannot be reached"
            : "Not answering";
    backend = { id: "backend", label: "Backend", tone: "bad", detail };
  } else if (status === null) {
    backend = { id: "backend", label: "Backend", tone: "unknown", detail: "Connecting" };
  } else if (status.database.state !== "ok") {
    backend = { id: "backend", label: "Backend", tone: "warn", detail: "Database unavailable" };
  } else if (status.mqtt.state !== "connected") {
    backend = {
      id: "backend",
      label: "Backend",
      tone: "warn",
      detail: storing ? "Live feed paused" : "Live feed link down",
    };
  } else if (connection !== "live") {
    backend = { id: "backend", label: "Backend", tone: "warn", detail: "Reconnecting live feed" };
  } else {
    backend = { id: "backend", label: "Backend", tone: "ok", detail: "Live" };
  }

  return [machines, gatewayNode, broker, backend];
}

/** Records that are stored on the gateway but not yet acknowledged by the broker, if it reports them. */
export function outboxBacklog(status: StatusResponse | null): number {
  // The database is read directly, so its count is true even while the broker is down and the
  // gateway cannot publish its own report.
  const fromDatabase = status?.database.outbox_pending ?? 0;
  const gateway = status?.gateway;
  const reported = gateway?.state === "online" ? (gateway.status?.mqtt.outbox_pending ?? 0) : 0;
  const total = Math.max(fromDatabase, reported);
  return total > IN_FLIGHT_RECORDS ? total : 0;
}

/**
 * The gateway sends its status over MQTT, so it falls silent whenever the broker is out. Its
 * database is read directly: while that still receives samples, the gateway and the machines are
 * fine and only the way to the backend is cut.
 */
export const DATABASE_FRESH_MS = 15_000;
export function gatewayStoringSilently(status: StatusResponse | null): boolean {
  if (status === null || status.gateway.state !== "offline" || status.database.state !== "ok") {
    return false;
  }
  const last = status.database.last_telemetry_at;
  return last !== undefined && Date.parse(status.timestamp) - Date.parse(last) <= DATABASE_FRESH_MS;
}

export function deriveNotices(input: ConnectivityInput): Notice[] {
  const { status, statusError, connection, invalidFrames } = input;
  const notices: Notice[] = [];

  if (statusError instanceof ContractError) {
    notices.push({
      id: "contract",
      tone: "bad",
      title: "Data not shown",
      text: "The backend sent a response that does not match the data contract, so it was not displayed.",
    });
  } else if (statusError !== null && statusError !== undefined) {
    notices.push({
      id: "backend",
      tone: "bad",
      title: "Backend unreachable",
      text: "The dashboard cannot reach the backend. The values below are the last ones received and are retried automatically.",
    });
  }

  const gateway = status?.gateway;
  if (gatewayStoringSilently(status) && status !== null) {
    const pending = outboxBacklog(status);
    const stored = pending > 0 ? ` ${plural(pending, "record")} stored safely on the gateway.` : "";
    notices.push({
      id: "offline-first",
      tone: "warn",
      title: status.mqtt.state === "connected" ? "Catching up" : "Running offline",
      text:
        status.mqtt.state === "connected"
          ? `The broker is back and the gateway is storing normally.${stored} Waiting for its next status.`
          : `The broker is unreachable. The gateway keeps collecting.${stored} The live view is paused until the broker returns.`,
    });
  } else if (gateway?.state === "offline") {
    notices.push({
      id: "gateway",
      tone: "bad",
      title: "Gateway not reporting",
      text: `No status for ${seconds(gateway.age_seconds)}. Machine values may be out of date.`,
    });
  }

  const report = gateway?.state === "online" ? gateway.status : undefined;
  if (report !== undefined && report.mqtt.state !== "connected") {
    const pending = report.mqtt.outbox_pending;
    notices.push({
      id: "offline-first",
      tone: "warn",
      title: "Running offline",
      text:
        pending > 0
          ? `The broker is unreachable. ${plural(pending, "record")} are stored safely on the gateway and will be delivered when it returns.`
          : "The broker is unreachable. The gateway keeps collecting and storing data locally.",
    });
  }
  if (report?.storage.state === "failed") {
    notices.push({
      id: "storage",
      tone: "bad",
      title: "Gateway storage failed",
      text: "The gateway cannot write to its database. It keeps polling, but new samples may be lost.",
    });
  }

  if (connection === "reconnecting") {
    notices.push({
      id: "live",
      tone: "warn",
      title: "Live feed interrupted",
      text: "Reconnecting. Values update again as soon as the connection returns.",
    });
  }

  if (invalidFrames > 0) {
    notices.push({
      id: "invalid-frames",
      tone: "warn",
      title: "Messages discarded",
      text: `${plural(invalidFrames, "live message")} did not match the data contract and ${invalidFrames === 1 ? "was" : "were"} discarded.`,
    });
  }
  return notices;
}
