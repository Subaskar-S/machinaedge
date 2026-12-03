import { readFileSync } from "node:fs";
import { join } from "node:path";

import type { AnomalyEvent, TelemetryMessage } from "@/lib/schemas";

// Vitest runs from the package root (jsdom gives `import.meta.url` a non-file scheme).
const FIXTURES = join(process.cwd(), "tests", "fixtures", "api");

/** A response the real backend produced (see tools/export_api_samples.py). */
export function fixture(name: string): unknown {
  return JSON.parse(readFileSync(join(FIXTURES, `${name}.json`), "utf-8")) as unknown;
}

let counter = 0;
function uuid(): string {
  counter += 1;
  return `00000000-0000-4000-8000-${counter.toString(16).padStart(12, "0")}`;
}

export function sample(
  machineId: string,
  sequence: number,
  isoTime: string,
  overrides: Partial<Record<"temperature" | "vibration" | "pressure" | "motor_speed", number>> = {},
): TelemetryMessage {
  return {
    schema_version: "1.0",
    message_id: uuid(),
    gateway_id: "gateway-01",
    machine_id: machineId,
    sequence,
    timestamp: isoTime,
    metrics: {
      temperature: { value: overrides.temperature ?? 65, unit: "celsius", quality: "good" },
      vibration: { value: overrides.vibration ?? 2, unit: "mm/s", quality: "good" },
      pressure: { value: overrides.pressure ?? 4.5, unit: "bar", quality: "good" },
      motor_speed: { value: overrides.motor_speed ?? 1450, unit: "rpm", quality: "good" },
    },
  };
}

export function anomaly(
  overrides: Partial<AnomalyEvent> & Pick<AnomalyEvent, "severity">,
): AnomalyEvent {
  return {
    schema_version: "1.0",
    event_id: uuid(),
    gateway_id: "gateway-01",
    machine_id: "machine-01",
    timestamp: "2026-12-04T10:00:05.000Z",
    kind: "threshold_high",
    metric: "temperature",
    value: 90,
    unit: "celsius",
    threshold: 85,
    message: "temperature 90.00 celsius is above the critical limit 85.00",
    ...overrides,
  };
}
