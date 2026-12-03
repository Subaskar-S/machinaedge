import type { TelemetryMessage } from "./schemas";

export type MetricName = keyof TelemetryMessage["metrics"];

export interface MetricInfo {
  readonly key: MetricName;
  readonly label: string;
  readonly unit: string;
  readonly decimals: number;
}

/** Display order. The first four are required by the contract, the last two are optional. */
export const METRICS: readonly MetricInfo[] = [
  { key: "temperature", label: "Temperature", unit: "°C", decimals: 1 },
  { key: "vibration", label: "Vibration", unit: "mm/s", decimals: 2 },
  { key: "pressure", label: "Pressure", unit: "bar", decimals: 2 },
  { key: "motor_speed", label: "Motor speed", unit: "rpm", decimals: 0 },
  { key: "current", label: "Current", unit: "A", decimals: 1 },
  { key: "voltage", label: "Voltage", unit: "V", decimals: 0 },
] as const;

const BY_KEY = new Map<string, MetricInfo>(METRICS.map((metric) => [metric.key, metric]));

export function metricInfo(key: string): MetricInfo {
  return BY_KEY.get(key) ?? { key: key as MetricName, label: key, unit: "", decimals: 2 };
}

export function formatValue(key: string, value: number): string {
  return value.toFixed(metricInfo(key).decimals);
}

export function readMetric(sample: TelemetryMessage, key: MetricName): number | undefined {
  return sample.metrics[key]?.value;
}
