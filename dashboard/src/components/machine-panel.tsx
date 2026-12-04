import { Badge } from "@/components/ui/badge";
import {
  Card,
  CardAction,
  CardContent,
  CardDescription,
  CardHeader,
  CardTitle,
} from "@/components/ui/card";
import { Skeleton } from "@/components/ui/skeleton";
import { machineSeverity, type Excursions } from "@/lib/alerts";
import { formatAge, formatClock, titleCase } from "@/lib/format";
import type { SeriesPoint } from "@/lib/live-feed";
import { METRICS, formatValue } from "@/lib/metrics";
import type { LinkState, TelemetryMessage } from "@/lib/schemas";
import { cn } from "@/lib/utils";

import { SEVERITY_BORDER, SEVERITY_TEXT, SeverityMark, severityLabel } from "./severity-mark";
import { Sparkline } from "./sparkline";

/** A sample older than this is shown as "no fresh data" (the gateway polls once a second). */
export const STALE_AFTER_MS = 5000;

const LINK_LABEL: Record<LinkState, string> = {
  connected: "Connected",
  degraded: "Degraded",
  disconnected: "Disconnected",
  unknown: "Link unknown",
};

function LinkBadge({ state }: { state: LinkState }) {
  const tone =
    state === "disconnected"
      ? "border-critical/60 text-critical"
      : state === "degraded"
        ? "border-warning/60 text-warning"
        : "text-muted-foreground";
  return (
    <Badge variant="outline" className={cn("font-medium", tone)}>
      {LINK_LABEL[state]}
    </Badge>
  );
}

export interface MachinePanelProps {
  machineId: string;
  sample: TelemetryMessage | undefined;
  points: readonly SeriesPoint[];
  excursions: Excursions;
  linkState: LinkState;
  now: number;
  /** Replay: `now` is a past moment, so show the time of the sample instead of its age. */
  historical?: boolean;
}

export function MachinePanel({
  machineId,
  sample,
  points,
  excursions,
  linkState,
  now,
  historical = false,
}: MachinePanelProps) {
  const worst = machineSeverity(excursions);
  const stale =
    sample !== undefined && now > 0 && now - Date.parse(sample.timestamp) > STALE_AFTER_MS;
  const rows = METRICS.filter(
    (metric) => sample === undefined || sample.metrics[metric.key] !== undefined,
  );

  return (
    <Card
      data-machine={machineId}
      data-severity={worst ?? "normal"}
      className={cn("border-l-4 border-l-border", worst && SEVERITY_BORDER[worst])}
    >
      <CardHeader>
        <CardTitle className="text-xl">{titleCase(machineId)}</CardTitle>
        <CardDescription className="flex items-center gap-2">
          <span className="readout text-xs">{machineId}</span>
          {worst ? (
            <span className={cn("flex items-center gap-1 font-medium", SEVERITY_TEXT[worst])}>
              <SeverityMark severity={worst} decorative />
              {severityLabel(worst)}
            </span>
          ) : null}
        </CardDescription>
        <CardAction className="flex flex-col items-end gap-1">
          <LinkBadge state={linkState} />
          <span className={cn("text-xs", stale ? "text-warning" : "text-muted-foreground")}>
            {sample === undefined
              ? historical
                ? "Not reporting yet"
                : "No sample yet"
              : historical
                ? stale
                  ? `Last sample ${formatClock(sample.timestamp)}`
                  : `Sample at ${formatClock(sample.timestamp)}`
                : stale
                  ? `No fresh data · ${formatAge(sample.timestamp, now)}`
                  : formatAge(sample.timestamp, now)}
          </span>
        </CardAction>
      </CardHeader>
      <CardContent>
        {sample === undefined && historical ? (
          <p className="py-6 text-center text-sm text-muted-foreground">
            No sample from this machine up to this moment.
          </p>
        ) : sample === undefined ? (
          <div
            className="flex flex-col gap-3"
            aria-busy="true"
            aria-label="Waiting for the first sample"
          >
            {[0, 1, 2, 3].map((index) => (
              <Skeleton key={index} className="h-9 w-full" />
            ))}
          </div>
        ) : (
          <ul className="flex flex-col divide-y divide-border">
            {rows.map((metric) => {
              const reading = sample.metrics[metric.key];
              if (reading === undefined) {
                return null;
              }
              const severity = excursions[metric.key];
              const series = points
                .map((point) => point.values[metric.key])
                .filter((value): value is number => value !== undefined);
              return (
                <li
                  key={metric.key}
                  data-metric={metric.key}
                  data-severity={severity ?? "normal"}
                  className="grid grid-cols-[minmax(0,1fr)_auto_7rem] items-center gap-3 py-2"
                >
                  <span className="flex items-center gap-1.5 text-sm text-muted-foreground">
                    {severity ? <SeverityMark severity={severity} /> : null}
                    {metric.label}
                    {reading.quality === "suspect" ? (
                      <Badge
                        variant="outline"
                        className="border-warning/60 text-warning"
                        title="Outside the valid range of this sensor"
                      >
                        Suspect
                      </Badge>
                    ) : null}
                  </span>
                  <span
                    className={cn(
                      "text-right",
                      severity ? SEVERITY_TEXT[severity] : "text-foreground",
                    )}
                  >
                    <span className="readout text-2xl leading-none font-medium">
                      {formatValue(metric.key, reading.value)}
                    </span>
                    <span className="ml-1 text-sm text-muted-foreground">{metric.unit}</span>
                  </span>
                  <Sparkline
                    values={series.slice(-60)}
                    className={severity ? SEVERITY_TEXT[severity] : "text-primary/70"}
                  />
                </li>
              );
            })}
          </ul>
        )}
      </CardContent>
    </Card>
  );
}
