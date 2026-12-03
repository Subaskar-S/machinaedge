/**
 * Runtime validators for MachinaEdge contracts (schema_version "1.0").
 * The JSON Schemas in contracts/schemas are the source of truth. Tests in tests/ assert that these
 * Zod schemas and the JSON Schemas agree on every example in contracts/examples.
 */
import { z } from "zod";

const SchemaVersion = z.literal("1.0");
const Identifier = z.string().regex(/^[a-z0-9][a-z0-9-]{1,62}$/);
const Uuid = z.string().regex(/^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/);
// z.iso.datetime() accepts only UTC with a trailing "Z".
const TimestampUtc = z.iso.datetime();
const Quality = z.enum(["good", "suspect"]);
export const Severity = z.enum(["warning", "high", "critical"]);
export const MetricName = z.enum([
  "temperature",
  "vibration",
  "pressure",
  "motor_speed",
  "current",
  "voltage",
]);
export const Unit = z.enum(["celsius", "mm/s", "bar", "rpm", "ampere", "volt"]);

const metric = <U extends string>(unit: U) =>
  z.strictObject({ value: z.number(), unit: z.literal(unit), quality: Quality });

export const TelemetryMessage = z.strictObject({
  schema_version: SchemaVersion,
  message_id: Uuid,
  gateway_id: Identifier,
  machine_id: Identifier,
  sequence: z.number().int().nonnegative(),
  timestamp: TimestampUtc,
  metrics: z.strictObject({
    temperature: metric("celsius"),
    vibration: metric("mm/s"),
    pressure: metric("bar"),
    motor_speed: metric("rpm"),
    current: metric("ampere").optional(),
    voltage: metric("volt").optional(),
  }),
});
export type TelemetryMessage = z.infer<typeof TelemetryMessage>;

export const AnomalyEvent = z
  .strictObject({
    schema_version: SchemaVersion,
    event_id: Uuid,
    gateway_id: Identifier,
    machine_id: Identifier,
    timestamp: TimestampUtc,
    kind: z.enum([
      "threshold_high",
      "threshold_low",
      "statistical_outlier",
      "stale_data",
      "communication_loss",
    ]),
    severity: Severity,
    metric: MetricName.optional(),
    value: z.number().optional(),
    unit: Unit.optional(),
    threshold: z.number().optional(),
    baseline_mean: z.number().optional(),
    baseline_stddev: z.number().nonnegative().optional(),
    z_score: z.number().optional(),
    message: z.string().min(1).max(500),
    diagnosis: z
      .strictObject({
        rule_id: z.string().regex(/^[a-z][a-z0-9_]{1,63}$/),
        likely_cause: z.string().min(1).max(200),
        recommended_inspection: z.string().min(1).max(300),
        evidence: z.array(z.string().min(1)).min(1),
      })
      .optional(),
    resolved_at: TimestampUtc.optional(),
  })
  .superRefine((event, ctx) => {
    const needsReading =
      event.kind === "threshold_high" ||
      event.kind === "threshold_low" ||
      event.kind === "statistical_outlier";
    if (needsReading) {
      for (const key of ["metric", "value", "unit"] as const) {
        if (event[key] === undefined) {
          ctx.addIssue({ code: "custom", path: [key], message: `${key} is required` });
        }
      }
    }
    const needsThreshold = event.kind === "threshold_high" || event.kind === "threshold_low";
    if (needsThreshold && event.threshold === undefined) {
      ctx.addIssue({ code: "custom", path: ["threshold"], message: "threshold is required" });
    }
  });
export type AnomalyEvent = z.infer<typeof AnomalyEvent>;

export const ConnectivityStatus = z.strictObject({
  schema_version: SchemaVersion,
  gateway_id: Identifier,
  timestamp: TimestampUtc,
  machine_links: z.array(
    z.strictObject({
      machine_id: Identifier,
      state: z.enum(["connected", "degraded", "disconnected"]),
      last_success_at: TimestampUtc.optional(),
      consecutive_failures: z.number().int().nonnegative(),
    }),
  ),
  mqtt: z.strictObject({
    state: z.enum(["connected", "reconnecting", "disconnected"]),
    outbox_pending: z.number().int().nonnegative(),
    last_connected_at: TimestampUtc.optional(),
  }),
  storage: z.strictObject({
    state: z.enum(["ok", "degraded", "failed"]),
    telemetry_rows: z.number().int().nonnegative().optional(),
  }),
});
export type ConnectivityStatus = z.infer<typeof ConnectivityStatus>;

export const TelemetryHistoryResponse = z.strictObject({
  schema_version: SchemaVersion,
  machine_id: Identifier,
  from: TimestampUtc,
  to: TimestampUtc,
  count: z.number().int().nonnegative(),
  items: z.array(TelemetryMessage),
  next_cursor: z.string().nullable(),
});
export type TelemetryHistoryResponse = z.infer<typeof TelemetryHistoryResponse>;

export const ErrorResponse = z.strictObject({
  schema_version: SchemaVersion,
  error: z.strictObject({
    code: z.string().regex(/^[a-z][a-z0-9_]{1,63}$/),
    message: z.string().min(1),
    request_id: z.string().optional(),
    details: z.array(z.strictObject({ field: z.string(), issue: z.string() })).optional(),
  }),
});
export type ErrorResponse = z.infer<typeof ErrorResponse>;

/** Maps an example-file prefix to its Zod schema. machine-config is validated by JSON Schema only. */
export const zodSchemas = {
  telemetry: TelemetryMessage,
  "anomaly-event": AnomalyEvent,
  "connectivity-status": ConnectivityStatus,
  "telemetry-history": TelemetryHistoryResponse,
  "error-response": ErrorResponse,
} as const;
