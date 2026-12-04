"use client";

import { ChevronLeft, ChevronRight, Pause, Play, RotateCcw } from "lucide-react";
import { useEffect, useMemo, useRef, useState } from "react";
import { useReplayData, type ReplayData } from "@/hooks/use-replay-data";
import { Alert, AlertDescription, AlertTitle } from "@/components/ui/alert";
import { Button } from "@/components/ui/button";
import { Card, CardContent, CardDescription, CardHeader, CardTitle } from "@/components/ui/card";
import { Skeleton } from "@/components/ui/skeleton";
import { Slider } from "@/components/ui/slider";
import { Tabs, TabsList, TabsTrigger } from "@/components/ui/tabs";
import { ToggleGroup, ToggleGroupItem } from "@/components/ui/toggle-group";
import { activeExcursions } from "@/lib/alerts";
import { describeFailure } from "@/lib/api";
import { formatClock, titleCase } from "@/lib/format";
import { toPoint } from "@/lib/live-feed";
import { knownMachineIds } from "@/lib/machines";
import { METRICS, metricInfo, type MetricName } from "@/lib/metrics";
import {
  PRESET_LABEL,
  SPEEDS,
  TICK_MS,
  adjacentEvent,
  advance,
  clusterFlags,
  clamp,
  countUpTo,
  downsample,
  eventsUpTo,
  flagsFor,
  formatRemaining,
  sampleAt,
  sampleInterval,
  startPosition,
  timeOf,
  CHART_POINT_LIMIT,
  type RangePreset,
  type Speed,
} from "@/lib/replay";
import type { AnomalyEvent, LinkState, TelemetryMessage } from "@/lib/schemas";
import { cn } from "@/lib/utils";
import { useDashboard } from "./dashboard-provider";
import { EventLog } from "./event-log";
import { MachinePanel } from "./machine-panel";
import { SEVERITY_TEXT, SeverityMark } from "./severity-mark";
import { TrendChart, type Marker, type Threshold } from "./trend-chart";
import { thresholdsFor } from "./trend-panel";

const PRESETS: readonly RangePreset[] = ["event", "5m", "15m", "1h", "6h"];
/** A machine that has not reported for this many sample intervals counts as disconnected. */
const GAP_INTERVALS = 3;
const SPARKLINE_POINTS = 60;
/** Flags closer than this many pixels are merged into one button, so none overlap. */
const FLAG_PIXELS = 44;
const FALLBACK_WIDTH = 1000;

type Ready = Extract<ReplayData, { status: "ready" }>;

function linkAt(sample: TelemetryMessage | undefined, position: number, interval: number) {
  if (sample === undefined) return "unknown" satisfies LinkState;
  return position - timeOf(sample) > interval * GAP_INTERVALS
    ? ("disconnected" satisfies LinkState)
    : ("connected" satisfies LinkState);
}

/** Flags above the slider: one per event, click to jump. */
function Scrubber({
  data,
  position,
  step,
  onSeek,
}: {
  data: Ready;
  position: number;
  step: number;
  onSeek: (t: number) => void;
}) {
  const { from, to } = data.range;
  const flags = useMemo(() => flagsFor(data.events, from, to), [data.events, from, to]);
  const ref = useRef<HTMLDivElement>(null);
  const [width, setWidth] = useState(FALLBACK_WIDTH);
  useEffect(() => {
    const element = ref.current;
    if (element === null || typeof ResizeObserver === "undefined") return;
    const observer = new ResizeObserver(() => {
      setWidth(element.clientWidth || FALLBACK_WIDTH);
    });
    observer.observe(element);
    return () => {
      observer.disconnect();
    };
  }, []);
  const clusters = useMemo(
    () => clusterFlags(flags, (FLAG_PIXELS / Math.max(width, 1)) * 100),
    [flags, width],
  );
  return (
    <div role="group" aria-label="Replay position" className="flex flex-col gap-1">
      <div ref={ref} className="relative h-7 pointer-coarse:h-11" data-flags={flags.length}>
        {clusters.map((cluster) => (
          <button
            key={cluster.id}
            type="button"
            title={`${formatClock(cluster.t)} ${cluster.label}`}
            aria-label={
              cluster.count > 1
                ? `Jump to the first of ${cluster.count} events at ${formatClock(cluster.t)}, worst ${cluster.severity}`
                : `Jump to ${cluster.severity} event at ${formatClock(cluster.t)}`
            }
            onClick={() => {
              onSeek(cluster.t);
            }}
            style={{ left: `${cluster.percent}%` }}
            className={cn(
              "absolute top-0 flex h-7 min-w-7 pointer-coarse:h-11 pointer-coarse:min-w-11 -translate-x-1/2 items-center justify-center gap-1 rounded-sm border border-border bg-card px-1 hover:bg-accent focus-visible:ring-2 focus-visible:ring-ring",
              SEVERITY_TEXT[cluster.severity],
            )}
          >
            <SeverityMark severity={cluster.severity} decorative />
            {cluster.count > 1 ? <span className="readout text-xs">{cluster.count}</span> : null}
          </button>
        ))}
      </div>
      <Slider
        thumbLabel="Replay position"
        valueText={(value) => `${formatClock(value)}, ${formatRemaining(value, to)} from the end`}
        min={from}
        max={to}
        step={step}
        value={[clamp(position, from, to)]}
        onValueChange={(value) => {
          const next = value[0];
          if (next !== undefined) onSeek(next);
        }}
      />
      <div className="readout flex justify-between text-xs text-muted-foreground">
        <span>{formatClock(from)}</span>
        <span>{formatClock(position)}</span>
        <span>{formatClock(to)}</span>
      </div>
    </div>
  );
}

function TrendAtPosition({
  data,
  machineIds,
  position,
  events,
}: {
  data: Ready;
  machineIds: readonly string[];
  position: number;
  events: readonly AnomalyEvent[];
}) {
  const lastWithMetric = [...data.events].reverse().find((event) => event.metric !== undefined);
  const [machine, setMachine] = useState<string | undefined>(undefined);
  const [chosen, setChosen] = useState<MetricName | undefined>(undefined);
  const machineId = machine ?? lastWithMetric?.machine_id ?? machineIds[0];
  const metric: MetricName = chosen ?? lastWithMetric?.metric ?? "temperature";
  const info = metricInfo(metric);
  const { from, to } = data.range;

  const points = useMemo(() => {
    if (machineId === undefined) return [];
    const raw = (data.samples[machineId] ?? [])
      .map(toPoint)
      .map((point) => ({ t: point.t, v: point.values[metric] }))
      .filter((point): point is { t: number; v: number } => point.v !== undefined);
    return downsample(raw, CHART_POINT_LIMIT);
  }, [data.samples, machineId, metric]);

  const thresholds: Threshold[] =
    machineId === undefined ? [] : thresholdsFor(machineId, metric, data.events);
  const markers: Marker[] = events
    .filter((event) => event.machine_id === machineId && event.metric === metric)
    .map((event) => ({ t: Date.parse(event.timestamp), severity: event.severity }));

  return (
    <Card>
      <CardHeader>
        <CardTitle className="text-xl">Trend</CardTitle>
        <CardDescription>
          The whole range. The white line is the replay position; dashed lines are the limits the
          gateway reported.
        </CardDescription>
        <div className="flex flex-wrap items-center gap-3 pt-2">
          {machineId === undefined ? null : (
            <Tabs value={machineId} onValueChange={setMachine}>
              <TabsList aria-label="Machine" className="h-auto max-w-full flex-wrap">
                {machineIds.map((id) => (
                  <TabsTrigger key={id} value={id}>
                    {titleCase(id)}
                  </TabsTrigger>
                ))}
              </TabsList>
            </Tabs>
          )}
          <ToggleGroup
            type="single"
            variant="outline"
            size="sm"
            className="max-w-full flex-wrap"
            value={metric}
            onValueChange={(value) => {
              if (value !== "") setChosen(value as MetricName);
            }}
            aria-label="Metric"
          >
            {METRICS.slice(0, 4).map((entry) => (
              <ToggleGroupItem key={entry.key} value={entry.key}>
                {entry.label}
              </ToggleGroupItem>
            ))}
          </ToggleGroup>
        </div>
      </CardHeader>
      <CardContent>
        {points.length < 2 || machineId === undefined ? (
          <p className="flex h-[260px] items-center justify-center text-sm text-muted-foreground">
            No samples of this metric in the range.
          </p>
        ) : (
          <TrendChart
            points={points}
            unit={info.unit}
            decimals={info.decimals}
            label={`${titleCase(machineId)} ${info.label.toLowerCase()}`}
            thresholds={thresholds}
            markers={markers}
            cursor={position}
            domain={[from, to]}
          />
        )}
      </CardContent>
    </Card>
  );
}

/** The player. Mounted again (key) for every loaded range, so its position starts fresh. */
function ReplayStage({ data, machineIds }: { data: Ready; machineIds: readonly string[] }) {
  const { api } = useDashboard();
  const { from, to } = data.range;
  const [position, setPosition] = useState(() => {
    const wanted = startPosition(data.range, data.events);
    const firsts = Object.values(data.samples).map((list) => list[0]);
    const earliest = Math.min(...firsts.filter((s) => s !== undefined).map(timeOf));
    // Never open on a moment before anything was recorded: that view would be empty.
    return Number.isFinite(earliest)
      ? clamp(Math.max(wanted, earliest), data.range.from, data.range.to)
      : wanted;
  });
  const [playing, setPlaying] = useState(false);
  const [speed, setSpeed] = useState<Speed>(5);

  const interval = useMemo(
    () => sampleInterval(Object.values(data.samples).flat()),
    [data.samples],
  );

  useEffect(() => {
    if (!playing) return;
    const timer = setInterval(() => {
      setPosition((current) => {
        const next = advance(current, TICK_MS, speed, to);
        if (next.finished) setPlaying(false);
        return next.position;
      });
    }, TICK_MS);
    return () => {
      clearInterval(timer);
    };
  }, [playing, speed, to]);

  const seek = (t: number) => {
    setPlaying(false);
    setPosition(clamp(t, from, to));
  };
  const atEnd = position >= to;
  const previous = adjacentEvent(data.events, position, -1);
  const next = adjacentEvent(data.events, position, 1);
  const happened = useMemo(() => eventsUpTo(data.events, position), [data.events, position]);

  const total = Object.values(data.samples).reduce((sum, list) => sum + list.length, 0);
  if (total === 0) {
    return (
      <p
        className="rounded-lg border border-dashed border-border p-10 text-center text-muted-foreground"
        data-empty="replay"
      >
        No stored samples between {formatClock(from)} and {formatClock(to)}. Choose another range.
      </p>
    );
  }

  return (
    <div className="flex flex-col gap-6">
      {data.truncated ? (
        <Alert>
          <AlertTitle>Range is too long to load completely</AlertTitle>
          <AlertDescription>
            Only the first part of the stored samples is shown. Choose a shorter range for the whole
            picture.
          </AlertDescription>
        </Alert>
      ) : null}
      <Card>
        <CardContent className="flex flex-col gap-4 pt-6">
          <div className="flex flex-wrap items-center gap-3">
            <Button
              type="button"
              size="sm"
              onClick={() => {
                if (atEnd) setPosition(from);
                setPlaying((value) => !value);
              }}
            >
              {playing ? (
                <Pause aria-hidden />
              ) : atEnd ? (
                <RotateCcw aria-hidden />
              ) : (
                <Play aria-hidden />
              )}
              {playing ? "Pause" : atEnd ? "Replay" : "Play"}
            </Button>
            <Button
              type="button"
              size="sm"
              variant="outline"
              disabled={previous === undefined}
              onClick={() => {
                if (previous !== undefined) seek(previous);
              }}
            >
              <ChevronLeft aria-hidden />
              Previous event
            </Button>
            <Button
              type="button"
              size="sm"
              variant="outline"
              disabled={next === undefined}
              onClick={() => {
                if (next !== undefined) seek(next);
              }}
            >
              Next event
              <ChevronRight aria-hidden />
            </Button>
            <ToggleGroup
              type="single"
              variant="outline"
              size="sm"
              value={String(speed)}
              onValueChange={(value) => {
                const next = SPEEDS.find((option) => String(option) === value);
                if (next !== undefined) setSpeed(next);
              }}
              aria-label="Playback speed"
            >
              {SPEEDS.map((option) => (
                <ToggleGroupItem key={option} value={String(option)}>
                  {option}×
                </ToggleGroupItem>
              ))}
            </ToggleGroup>
            <span className="readout ml-auto text-lg font-medium text-foreground" data-replay-clock>
              {formatClock(position)} · {formatRemaining(position, to)}
            </span>
          </div>
          <Scrubber data={data} position={position} step={interval} onSeek={seek} />
        </CardContent>
      </Card>
      <div className="grid gap-6 xl:grid-cols-[minmax(0,1fr)_26rem]">
        <div className="flex min-w-0 flex-col gap-6">
          <div className="grid gap-6 md:grid-cols-2">
            {machineIds.map((id) => {
              const samples = data.samples[id] ?? [];
              const current = sampleAt(samples, position);
              const upTo = countUpTo(samples, position);
              const recent = samples.slice(Math.max(0, upTo - SPARKLINE_POINTS), upTo);
              return (
                <MachinePanel
                  key={id}
                  machineId={id}
                  sample={current}
                  points={recent.map(toPoint)}
                  excursions={activeExcursions(id, current, happened, position)}
                  linkState={linkAt(current, position, interval)}
                  now={position}
                />
              );
            })}
          </div>
          <TrendAtPosition
            data={data}
            machineIds={machineIds}
            position={position}
            events={happened}
          />
        </div>
        <EventLog
          events={happened}
          className="xl:sticky xl:top-20 xl:self-start"
          description="Recorded up to the replay position, newest first"
          emptyText="Nothing was recorded up to this moment."
          explain={(eventId) => api.explainEvent(eventId)}
        />
      </div>
    </div>
  );
}

export function ReplayView() {
  const { api, live, machines, status } = useDashboard();
  const ids = useMemo(
    () => knownMachineIds(live.latest, machines, status),
    [live.latest, machines, status],
  );
  const [preset, setPreset] = useState<RangePreset>("event");
  const [reload, setReload] = useState(0);
  const data = useReplayData({ api, machineIds: ids, preset, reload });

  return (
    <div className="mx-auto flex max-w-[1500px] flex-col gap-5 px-4 py-6 lg:px-6">
      <div className="flex flex-wrap items-center gap-3">
        <h1 className="text-2xl font-semibold">Replay</h1>
        <ToggleGroup
          type="single"
          variant="outline"
          size="sm"
          value={preset}
          onValueChange={(value) => {
            if (value !== "") setPreset(value as RangePreset);
          }}
          aria-label="Time range"
          className="max-w-full flex-wrap sm:ml-auto"
        >
          {PRESETS.map((option) => (
            <ToggleGroupItem key={option} value={option}>
              {PRESET_LABEL[option]}
            </ToggleGroupItem>
          ))}
        </ToggleGroup>
      </div>
      <p className="text-sm text-muted-foreground">
        Stored on the gateway, read back from its database. Scrub to see what each machine looked
        like before a fault.
      </p>
      {ids.length === 0 ? (
        <p
          className="rounded-lg border border-dashed border-border p-10 text-center text-muted-foreground"
          data-empty="machines"
        >
          No machines known yet. Start the gateway and the simulator first.
        </p>
      ) : data.status === "loading" ? (
        <div className="flex flex-col gap-3" aria-busy="true" aria-label="Loading history">
          <Skeleton className="h-28 w-full" />
          <Skeleton className="h-64 w-full" />
        </div>
      ) : data.status === "error" ? (
        <Alert variant="destructive" data-error="replay">
          <AlertTitle>History could not be loaded</AlertTitle>
          <AlertDescription className="flex flex-col items-start gap-2">
            {describeFailure(data.error)}
            <Button
              type="button"
              size="sm"
              variant="outline"
              onClick={() => {
                setReload((value) => value + 1);
              }}
            >
              Try again
            </Button>
          </AlertDescription>
        </Alert>
      ) : (
        <ReplayStage key={`${data.range.from}-${data.range.to}`} data={data} machineIds={ids} />
      )}
    </div>
  );
}
