"use client";

import { useState } from "react";

import { Badge } from "@/components/ui/badge";
import { Card, CardContent, CardDescription, CardHeader, CardTitle } from "@/components/ui/card";
import { ScrollArea } from "@/components/ui/scroll-area";
import { ToggleGroup, ToggleGroupItem } from "@/components/ui/toggle-group";
import { describeReading, kindLabel, type Severity } from "@/lib/alerts";
import { formatClock, titleCase } from "@/lib/format";
import type { AnomalyEvent } from "@/lib/schemas";
import { cn } from "@/lib/utils";

import { SEVERITY_BORDER, SEVERITY_TEXT, SeverityMark, severityLabel } from "./severity-mark";

type Filter = "all" | Severity;
const FILTERS: readonly Filter[] = ["all", "warning", "high", "critical"];

/** The advisory text the edge rule engine attached. It never triggers an action. */
export function DiagnosisCallout({
  diagnosis,
}: {
  diagnosis: NonNullable<AnomalyEvent["diagnosis"]>;
}) {
  return (
    <div
      className="mt-2 flex flex-col gap-1 rounded-sm border-l-2 border-primary bg-muted/50 p-3 text-sm"
      data-diagnosis={diagnosis.rule_id}
    >
      <p>
        <span className="text-muted-foreground">Likely cause </span>
        <span className="font-medium">{diagnosis.likely_cause}</span>
      </p>
      <p>
        <span className="text-muted-foreground">Next step </span>
        {diagnosis.recommended_inspection}
      </p>
      <ul className="readout flex flex-col gap-0.5 text-xs text-muted-foreground">
        {diagnosis.evidence.map((line) => (
          <li key={line}>{line}</li>
        ))}
      </ul>
      <p className="text-xs text-muted-foreground">
        Advisory only. Worked out on the gateway from configured rules, no cloud involved.
      </p>
    </div>
  );
}

export function EventRow({ event }: { event: AnomalyEvent }) {
  const reading = describeReading(event);
  return (
    <li
      className={cn("border-l-2 py-3 pl-3", SEVERITY_BORDER[event.severity])}
      data-event={event.kind}
      data-severity={event.severity}
    >
      <div className="flex flex-wrap items-center gap-x-2 gap-y-1 text-sm">
        <span
          className={cn("flex items-center gap-1 font-semibold", SEVERITY_TEXT[event.severity])}
        >
          <SeverityMark severity={event.severity} />
          {severityLabel(event.severity)}
        </span>
        <span className="text-foreground">{kindLabel(event.kind)}</span>
        <Badge variant="outline">{titleCase(event.machine_id)}</Badge>
        <time dateTime={event.timestamp} className="readout ml-auto text-xs text-muted-foreground">
          {formatClock(event.timestamp)}
        </time>
      </div>
      <p className="mt-1 text-sm text-muted-foreground">{reading ?? event.message}</p>
      {event.diagnosis ? <DiagnosisCallout diagnosis={event.diagnosis} /> : null}
    </li>
  );
}

export function EventLog({
  events,
  className,
  emptyText = "No anomalies. Every monitored value is within its limits.",
  description = "Detected on the gateway, newest first",
}: {
  events: readonly AnomalyEvent[];
  className?: string;
  emptyText?: string;
  description?: string;
}) {
  const [filter, setFilter] = useState<Filter>("all");
  const shown = filter === "all" ? events : events.filter((event) => event.severity === filter);
  return (
    <Card className={cn("flex min-h-0 flex-col", className)}>
      <CardHeader>
        <CardTitle className="text-xl">Events</CardTitle>
        <CardDescription>{description}</CardDescription>
        <div className="pt-2">
          <ToggleGroup
            type="single"
            variant="outline"
            size="sm"
            value={filter}
            onValueChange={(value) => {
              setFilter(value === "" ? "all" : (value as Filter));
            }}
            aria-label="Filter events by severity"
          >
            {FILTERS.map((option) => (
              <ToggleGroupItem key={option} value={option}>
                {option === "all" ? "All" : severityLabel(option)}
              </ToggleGroupItem>
            ))}
          </ToggleGroup>
        </div>
      </CardHeader>
      <CardContent className="min-h-0 flex-1">
        {shown.length === 0 ? (
          <p className="py-8 text-center text-sm text-muted-foreground" data-empty="events">
            {events.length === 0 ? emptyText : "No events at this severity."}
          </p>
        ) : (
          <ScrollArea className="h-[min(34rem,60vh)] pr-3">
            <ul
              className="flex flex-col divide-y divide-border"
              role="log"
              aria-live="polite"
              aria-label="Anomaly events"
            >
              {shown.map((event) => (
                <EventRow key={event.event_id} event={event} />
              ))}
            </ul>
          </ScrollArea>
        )}
      </CardContent>
    </Card>
  );
}
