/**
 * Which values are abnormal right now, and how to word an anomaly.
 *
 * The dashboard holds no thresholds of its own (the gateway owns detection). It only reads the
 * limits that arrive inside anomaly events: a metric is "in excursion" while its newest threshold
 * event is still violated by the latest value, and a statistical outlier counts for a short while.
 */
import { metricInfo, formatValue, type MetricName } from "./metrics";
import type { AnomalyEvent, TelemetryMessage } from "./schemas";

export type Severity = AnomalyEvent["severity"];

export const SEVERITY_ORDER: readonly Severity[] = ["warning", "high", "critical"];
export const OUTLIER_ACTIVE_MS = 30_000;

export function severityRank(severity: Severity): number {
  return SEVERITY_ORDER.indexOf(severity);
}

export function worstSeverity(severities: readonly Severity[]): Severity | undefined {
  let worst: Severity | undefined;
  for (const severity of severities) {
    if (worst === undefined || severityRank(severity) > severityRank(worst)) {
      worst = severity;
    }
  }
  return worst;
}

export type Excursions = Readonly<Partial<Record<MetricName, Severity>>>;

/**
 * The metrics of one machine that are abnormal at `now`, with the worst severity that still applies.
 *
 * A threshold event still applies while the latest value violates the limit it carries, so a value
 * that fell back from critical to warning level reports "warning" without any extra event.
 */
export function activeExcursions(
  machineId: string,
  latest: TelemetryMessage | undefined,
  anomalies: readonly AnomalyEvent[],
  now: number,
): Excursions {
  if (latest === undefined) {
    return {};
  }
  const applying = new Map<MetricName, Severity[]>();
  for (const event of anomalies) {
    if (event.machine_id !== machineId || event.metric === undefined) {
      continue;
    }
    const reading = latest.metrics[event.metric]?.value;
    if (reading === undefined) {
      continue;
    }
    let active = false;
    if (event.kind === "threshold_high" && event.threshold !== undefined) {
      active = reading > event.threshold;
    } else if (event.kind === "threshold_low" && event.threshold !== undefined) {
      active = reading < event.threshold;
    } else if (event.kind === "statistical_outlier") {
      active = now - Date.parse(event.timestamp) <= OUTLIER_ACTIVE_MS;
    }
    if (active) {
      applying.set(event.metric, [...(applying.get(event.metric) ?? []), event.severity]);
    }
  }
  const result: Partial<Record<MetricName, Severity>> = {};
  for (const [metric, severities] of applying) {
    const worst = worstSeverity(severities);
    if (worst !== undefined) {
      result[metric] = worst;
    }
  }
  return result;
}

export function machineSeverity(excursions: Excursions): Severity | undefined {
  return worstSeverity(Object.values(excursions));
}

const KIND_LABEL: Record<AnomalyEvent["kind"], string> = {
  threshold_high: "Above limit",
  threshold_low: "Below limit",
  statistical_outlier: "Unusual reading",
  stale_data: "No fresh data",
  communication_loss: "Communication lost",
};

export function kindLabel(kind: AnomalyEvent["kind"]): string {
  return KIND_LABEL[kind];
}

/** "Temperature 90.0 °C, limit 85.0 °C" for the event list. */
export function describeReading(event: AnomalyEvent): string | undefined {
  if (event.metric === undefined || event.value === undefined) {
    return undefined;
  }
  const info = metricInfo(event.metric);
  const value = `${info.label} ${formatValue(event.metric, event.value)} ${info.unit}`;
  if (event.threshold !== undefined) {
    return `${value}, limit ${formatValue(event.metric, event.threshold)} ${info.unit}`;
  }
  if (event.z_score !== undefined) {
    return `${value}, ${Math.abs(event.z_score).toFixed(1)} standard deviations from its baseline`;
  }
  return value;
}
