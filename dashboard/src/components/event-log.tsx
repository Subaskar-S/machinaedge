"use client";

import { useState } from "react";

import { Button } from "@/components/ui/button";
import { Badge } from "@/components/ui/badge";
import { Card, CardContent, CardDescription, CardHeader, CardTitle } from "@/components/ui/card";
import { ScrollArea } from "@/components/ui/scroll-area";
import { ToggleGroup, ToggleGroupItem } from "@/components/ui/toggle-group";
import { describeReading, kindLabel, type Severity } from "@/lib/alerts";
import { formatClock, titleCase } from "@/lib/format";
import type { AnomalyEvent, Explanation, FallbackReason } from "@/lib/schemas";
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

export type ExplainFn = (eventId: string) => Promise<Explanation>;

export const FALLBACK_TEXT: Record<FallbackReason, string> = {
  not_configured: "no AI model is configured",
  unreachable: "the AI service could not be reached",
  timeout: "the AI service did not answer in time",
  bad_response: "the AI answer could not be used",
  rate_limited: "the AI request limit was reached",
};

type ExplainState =
  | { kind: "idle" }
  | { kind: "loading" }
  | { kind: "done"; explanation: Explanation }
  | { kind: "error" };

/** Asks the backend for a plain-language explanation. Advisory text only, never an action. */
export function ExplainPanel({ eventId, explain }: { eventId: string; explain: ExplainFn }) {
  const [state, setState] = useState<ExplainState>({ kind: "idle" });
  const request = () => {
    setState({ kind: "loading" });
    explain(eventId).then(
      (explanation) => {
        setState({ kind: "done", explanation });
      },
      () => {
        setState({ kind: "error" });
      },
    );
  };
  return (
    <div className="mt-2" data-explain={state.kind}>
      {state.kind === "idle" || state.kind === "error" ? (
        <Button type="button" variant="outline" size="sm" onClick={request}>
          Explain this event
        </Button>
      ) : null}
      {state.kind === "loading" ? (
        <p className="text-sm text-muted-foreground" role="status">
          Preparing an explanation…
        </p>
      ) : null}
      {state.kind === "error" ? (
        <p className="mt-1 text-sm text-muted-foreground" role="status">
          The explanation could not be loaded. Monitoring is not affected.
        </p>
      ) : null}
      {state.kind === "done" ? <ExplanationView explanation={state.explanation} /> : null}
    </div>
  );
}

/** "Gemini" for a Gemini model id; the exact id stays in the tooltip. */
export function modelLabel(model: string | undefined): string {
  if (model === undefined) return "";
  return model.toLowerCase().startsWith("gemini") ? "Gemini" : model;
}

export function ExplanationView({ explanation }: { explanation: Explanation }) {
  const isAi = explanation.source === "ai";
  return (
    <div
      className="flex flex-col gap-2 rounded-sm border-l-2 border-primary bg-muted/50 p-3 text-sm"
      data-explanation={explanation.source}
    >
      <p>
        <Badge
          variant={isAi ? "default" : "outline"}
          {...(isAi && explanation.model ? { title: `Model: ${explanation.model}` } : {})}
        >
          {isAi
            ? `AI-generated${explanation.model ? ` · ${modelLabel(explanation.model)}` : ""}`
            : "Rule-based"}
        </Badge>
        {!isAi && explanation.fallback_reason ? (
          <span className="ml-2 text-xs text-muted-foreground">
            AI not used: {FALLBACK_TEXT[explanation.fallback_reason]}
          </span>
        ) : null}
      </p>
      <p className="font-medium">{explanation.summary}</p>
      {explanation.checks.length > 0 ? (
        <ul className="list-disc pl-5">
          {explanation.checks.map((check) => (
            <li key={check}>{check}</li>
          ))}
        </ul>
      ) : null}
      <details className="text-xs text-muted-foreground">
        <summary className="cursor-pointer">Evidence used</summary>
        <ul className="readout mt-1 flex flex-col gap-0.5">
          {explanation.evidence.map((line) => (
            <li key={line}>{line}</li>
          ))}
        </ul>
      </details>
      <p className="text-xs text-muted-foreground">{explanation.advisory}</p>
    </div>
  );
}

/** Later events of the same machine and rule repeat the diagnosis: one line instead of the block. */
function DiagnosisRepeat({ diagnosis }: { diagnosis: NonNullable<AnomalyEvent["diagnosis"]> }) {
  return (
    <p className="mt-1 text-xs text-muted-foreground" data-diagnosis-repeat={diagnosis.rule_id}>
      Same diagnosis as the newer event: {diagnosis.likely_cause}
    </p>
  );
}

export function EventRow({
  event,
  explain,
  repeatDiagnosis = false,
}: {
  event: AnomalyEvent;
  explain?: ExplainFn;
  repeatDiagnosis?: boolean;
}) {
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
      {event.diagnosis ? (
        repeatDiagnosis ? (
          <DiagnosisRepeat diagnosis={event.diagnosis} />
        ) : (
          <DiagnosisCallout diagnosis={event.diagnosis} />
        )
      ) : null}
      {explain ? <ExplainPanel eventId={event.event_id} explain={explain} /> : null}
    </li>
  );
}

export function EventLog({
  events,
  className,
  emptyText = "No anomalies. Every monitored value is within its limits.",
  description = "Detected on the gateway, newest first",
  explain,
}: {
  events: readonly AnomalyEvent[];
  className?: string;
  emptyText?: string;
  description?: string;
  /** When given, every event gets an "Explain this event" button. */
  explain?: ExplainFn;
}) {
  const [filter, setFilter] = useState<Filter>("all");
  const shown = filter === "all" ? events : events.filter((event) => event.severity === filter);
  // Events are newest first: the first one of each machine and rule shows the full diagnosis.
  const repeats = new Set<string>();
  const seen = new Set<string>();
  for (const event of shown) {
    if (event.diagnosis === undefined) continue;
    const key = `${event.machine_id}/${event.diagnosis.rule_id}`;
    if (seen.has(key)) repeats.add(event.event_id);
    seen.add(key);
  }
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
                <EventRow
                  key={event.event_id}
                  event={event}
                  repeatDiagnosis={repeats.has(event.event_id)}
                  {...(explain ? { explain } : {})}
                />
              ))}
            </ul>
          </ScrollArea>
        )}
      </CardContent>
    </Card>
  );
}
