import Link from "next/link";
import { machineSeverity, type Excursions, type Severity } from "@/lib/alerts";
import { titleCase } from "@/lib/format";
import { metricInfo, type MetricName } from "@/lib/metrics";
import type { AnomalyEvent } from "@/lib/schemas";
import { cn } from "@/lib/utils";
import { SEVERITY_BORDER, SEVERITY_TEXT, SeverityMark, severityLabel } from "./severity-mark";

export interface Incident {
  readonly machineId: string;
  readonly severity: Severity;
  readonly metrics: readonly MetricName[];
  /** The newest advisory the gateway attached to an event of this machine, if any. */
  readonly diagnosis: NonNullable<AnomalyEvent["diagnosis"]> | undefined;
}

/**
 * One incident per machine that is abnormal right now. The text comes from the gateway's own
 * events; this component adds no rule of its own.
 */
export function deriveIncidents(
  excursionsByMachine: Readonly<Record<string, Excursions>>,
  anomalies: readonly AnomalyEvent[],
): Incident[] {
  const incidents: Incident[] = [];
  for (const [machineId, excursions] of Object.entries(excursionsByMachine)) {
    const severity = machineSeverity(excursions);
    if (severity === undefined) continue;
    const diagnosis = anomalies
      .filter((event) => event.machine_id === machineId && event.diagnosis !== undefined)
      .sort((a, b) => Date.parse(b.timestamp) - Date.parse(a.timestamp))[0]?.diagnosis;
    incidents.push({
      machineId,
      severity,
      metrics: Object.keys(excursions) as MetricName[],
      diagnosis,
    });
  }
  return incidents.sort((a, b) => a.machineId.localeCompare(b.machineId));
}

export function IncidentBanner({ incidents }: { incidents: readonly Incident[] }) {
  if (incidents.length === 0) {
    return null;
  }
  return (
    <section aria-label="Active incidents" className="flex flex-col gap-3">
      {incidents.map((incident) => (
        <div
          key={incident.machineId}
          data-incident={incident.machineId}
          data-severity={incident.severity}
          className={cn(
            "flex flex-wrap items-center gap-x-4 gap-y-2 rounded-lg border border-l-4 border-border bg-card px-4 py-3",
            SEVERITY_BORDER[incident.severity],
          )}
        >
          <span
            className={cn(
              "flex items-center gap-2 text-base font-semibold",
              SEVERITY_TEXT[incident.severity],
            )}
          >
            <SeverityMark severity={incident.severity} decorative />
            {severityLabel(incident.severity)}: {titleCase(incident.machineId)}
          </span>
          <span className="text-sm text-muted-foreground">
            {incident.metrics.map((metric) => metricInfo(metric).label.toLowerCase()).join(", ")}{" "}
            outside the limits
          </span>
          {incident.diagnosis ? (
            <span className="text-sm">
              <span className="text-muted-foreground">Likely cause </span>
              <span className="font-medium">{incident.diagnosis.likely_cause}</span>
            </span>
          ) : null}
          <Link
            href="/replay"
            className="ml-auto rounded-md border border-border px-3 py-1.5 text-sm font-medium text-foreground no-underline hover:bg-accent"
          >
            Replay what led to it
          </Link>
        </div>
      ))}
    </section>
  );
}
