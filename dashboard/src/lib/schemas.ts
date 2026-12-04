/**
 * Zod schemas for everything the dashboard receives from the backend.
 *
 * The contract messages (telemetry, anomaly event, connectivity status, history page, error body)
 * come from `@machinaedge/contracts`, which is checked against the JSON Schemas. The remaining
 * response shapes belong to the backend API; `tests/fixtures/api` holds responses produced by the
 * real backend (see `tools/export_api_samples.py`), and a test parses every one of them here.
 */
import {
  AnomalyEvent,
  ConnectivityStatus,
  ErrorResponse,
  TelemetryHistoryResponse,
  TelemetryMessage,
} from "@machinaedge/contracts";
import { z } from "zod";

export {
  AnomalyEvent,
  ConnectivityStatus,
  ErrorResponse,
  TelemetryHistoryResponse,
  TelemetryMessage,
};

const SchemaVersion = z.literal("1.0");
const Identifier = z.string().regex(/^[a-z0-9][a-z0-9-]{1,62}$/);
const TimestampUtc = z.iso.datetime();

export const LinkState = z.enum(["connected", "degraded", "disconnected", "unknown"]);
export type LinkState = z.infer<typeof LinkState>;

export const MachineSummary = z.strictObject({
  machine_id: Identifier,
  gateway_id: Identifier.optional(),
  last_seen: TimestampUtc.optional(),
  sample_count: z.number().int().nonnegative(),
  link_state: LinkState,
});
export type MachineSummary = z.infer<typeof MachineSummary>;

export const MachinesResponse = z.strictObject({
  schema_version: SchemaVersion,
  items: z.array(MachineSummary),
});

export const LatestResponse = z.strictObject({
  schema_version: SchemaVersion,
  items: z.array(TelemetryMessage),
});

export const AnomaliesResponse = z.strictObject({
  schema_version: SchemaVersion,
  count: z.number().int().nonnegative(),
  items: z.array(AnomalyEvent),
});

export const GatewayPresence = z.enum(["online", "offline", "unknown"]);
export type GatewayPresence = z.infer<typeof GatewayPresence>;

export const StatusResponse = z.strictObject({
  schema_version: SchemaVersion,
  timestamp: TimestampUtc,
  backend: z.literal("ok"),
  database: z.strictObject({
    state: z.enum(["ok", "unavailable"]),
    telemetry_rows: z.number().int().nonnegative().optional(),
    outbox_pending: z.number().int().nonnegative().optional(),
    last_telemetry_at: TimestampUtc.optional(),
  }),
  mqtt: z.strictObject({
    state: z.enum(["connected", "reconnecting", "disconnected"]),
    last_message_at: TimestampUtc.optional(),
  }),
  gateway: z.strictObject({
    state: GatewayPresence,
    age_seconds: z.number().nonnegative().optional(),
    status: ConnectivityStatus.optional(),
  }),
});
export type StatusResponse = z.infer<typeof StatusResponse>;

export const SimulatorMachine = z.strictObject({
  machine_id: Identifier,
  name: z.string(),
  mode: z.string(),
  available_faults: z.array(z.string()),
});
export type SimulatorMachine = z.infer<typeof SimulatorMachine>;

export const SimulatorMachinesResponse = z.strictObject({
  schema_version: SchemaVersion,
  items: z.array(SimulatorMachine),
});

export const FallbackReason = z.enum([
  "not_configured",
  "unreachable",
  "timeout",
  "bad_response",
  "rate_limited",
]);
export type FallbackReason = z.infer<typeof FallbackReason>;

/** `POST /api/ai/explain`: advisory text, labelled with where it came from. */
export const Explanation = z.strictObject({
  event_id: z.uuid(),
  source: z.enum(["ai", "rule_based"]),
  model: z.string().optional(),
  fallback_reason: FallbackReason.optional(),
  summary: z.string().min(1),
  checks: z.array(z.string()),
  evidence: z.array(z.string()),
  advisory: z.string(),
});
export type Explanation = z.infer<typeof Explanation>;

/** One frame on `/ws/telemetry`: `{schema_version, type, data}`. */
export const WsFrame = z.discriminatedUnion("type", [
  z.strictObject({
    schema_version: SchemaVersion,
    type: z.literal("telemetry"),
    data: TelemetryMessage,
  }),
  z.strictObject({ schema_version: SchemaVersion, type: z.literal("anomaly"), data: AnomalyEvent }),
  z.strictObject({
    schema_version: SchemaVersion,
    type: z.literal("status"),
    data: ConnectivityStatus,
  }),
]);
export type WsFrame = z.infer<typeof WsFrame>;
