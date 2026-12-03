"use client";

import { useMemo, useState } from "react";

import { Card, CardContent, CardDescription, CardHeader, CardTitle } from "@/components/ui/card";
import { Tabs, TabsList, TabsTrigger } from "@/components/ui/tabs";
import { ToggleGroup, ToggleGroupItem } from "@/components/ui/toggle-group";
import { titleCase } from "@/lib/format";
import type { SeriesPoint } from "@/lib/live-feed";
import { METRICS, metricInfo, type MetricName } from "@/lib/metrics";
import type { AnomalyEvent } from "@/lib/schemas";

import { TrendChart, type Marker, type Threshold, type TrendPoint } from "./trend-chart";

/** Limits that the gateway reported for this metric, one line per distinct limit and severity. */
export function thresholdsFor(
  machineId: string,
  metric: MetricName,
  events: readonly AnomalyEvent[],
): Threshold[] {
  const seen = new Map<string, Threshold>();
  for (const event of events) {
    if (
      event.machine_id === machineId &&
      event.metric === metric &&
      event.threshold !== undefined
    ) {
      seen.set(`${event.severity}:${event.threshold}`, {
        value: event.threshold,
        severity: event.severity,
      });
    }
  }
  return [...seen.values()];
}

export function markersFor(
  machineId: string,
  metric: MetricName,
  events: readonly AnomalyEvent[],
  from: number,
): Marker[] {
  return events
    .filter(
      (event) =>
        event.machine_id === machineId &&
        event.metric === metric &&
        Date.parse(event.timestamp) >= from,
    )
    .map((event) => ({ t: Date.parse(event.timestamp), severity: event.severity }));
}

export interface TrendFocus {
  readonly machineId: string;
  readonly metric: MetricName;
}

export function TrendPanel({
  machineIds,
  series,
  anomalies,
  focus,
}: {
  machineIds: readonly string[];
  series: Readonly<Record<string, readonly SeriesPoint[]>>;
  anomalies: readonly AnomalyEvent[];
  /** The metric that is abnormal right now. The chart shows it until the user chooses otherwise. */
  focus?: TrendFocus | undefined;
}) {
  const [selected, setSelected] = useState<string | undefined>(undefined);
  const [chosenMetric, setMetric] = useState<MetricName | undefined>(undefined);
  const userChose = selected !== undefined || chosenMetric !== undefined;
  const preferred =
    !userChose && focus !== undefined && machineIds.includes(focus.machineId) ? focus : undefined;
  const machineId =
    selected !== undefined && machineIds.includes(selected)
      ? selected
      : (preferred?.machineId ?? machineIds[0]);
  const metric: MetricName = chosenMetric ?? preferred?.metric ?? "temperature";
  const info = metricInfo(metric);

  const points = useMemo<TrendPoint[]>(() => {
    if (machineId === undefined) return [];
    return (series[machineId] ?? [])
      .map((point) => ({ t: point.t, v: point.values[metric] }))
      .filter((point): point is TrendPoint => point.v !== undefined);
  }, [machineId, series, metric]);

  const first = points[0]?.t ?? 0;
  const available = METRICS.filter(
    (entry) =>
      machineId !== undefined &&
      (series[machineId] ?? []).some((point) => point.values[entry.key] !== undefined),
  );

  return (
    <Card>
      <CardHeader>
        <CardTitle className="text-xl">Trend</CardTitle>
        <CardDescription>
          Last five minutes. Dashed lines are the limits the gateway reported.
        </CardDescription>
        <div className="flex flex-wrap items-center gap-3 pt-2">
          {machineIds.length > 0 && machineId !== undefined ? (
            <Tabs value={machineId} onValueChange={setSelected}>
              <TabsList aria-label="Machine" className="max-w-full flex-wrap h-auto">
                {machineIds.map((id) => (
                  <TabsTrigger key={id} value={id}>
                    {titleCase(id)}
                  </TabsTrigger>
                ))}
              </TabsList>
            </Tabs>
          ) : null}
          <ToggleGroup
            type="single"
            variant="outline"
            size="sm"
            className="max-w-full flex-wrap"
            value={metric}
            onValueChange={(value) => {
              if (value !== "") setMetric(value as MetricName);
            }}
            aria-label="Metric"
          >
            {(available.length > 0 ? available : METRICS.slice(0, 4)).map((entry) => (
              <ToggleGroupItem key={entry.key} value={entry.key}>
                {entry.label}
              </ToggleGroupItem>
            ))}
          </ToggleGroup>
        </div>
      </CardHeader>
      <CardContent>
        {points.length < 2 || machineId === undefined ? (
          <p
            className="flex h-[260px] items-center justify-center text-sm text-muted-foreground"
            data-empty="trend"
          >
            Waiting for samples. The trend appears after a few seconds of data.
          </p>
        ) : (
          <TrendChart
            points={points}
            unit={info.unit}
            decimals={info.decimals}
            label={`${titleCase(machineId)} ${info.label.toLowerCase()}`}
            thresholds={thresholdsFor(machineId, metric, anomalies)}
            markers={markersFor(machineId, metric, anomalies, first)}
          />
        )}
      </CardContent>
    </Card>
  );
}
