"use client";

import {
  CartesianGrid,
  Line,
  LineChart,
  ReferenceLine,
  ResponsiveContainer,
  Tooltip,
  XAxis,
  YAxis,
} from "recharts";

import type { Severity } from "@/lib/alerts";
import { formatClock } from "@/lib/format";

export interface TrendPoint {
  /** Milliseconds since the epoch. */
  readonly t: number;
  readonly v: number;
}

export interface Threshold {
  readonly value: number;
  readonly severity: Severity;
}

export interface Marker {
  readonly t: number;
  readonly severity: Severity;
}

const SEVERITY_COLOR: Record<Severity, string> = {
  warning: "var(--warning)",
  high: "var(--high)",
  critical: "var(--critical)",
};

/** The Y axis always covers at least this fraction of the value, so normal noise looks small. */
export const MIN_RELATIVE_SPAN = 0.1;

const clock = (t: number): string => formatClock(t).replace(" UTC", "");

/** Y range that always shows the limits too, so a crossing is visible as a crossing. */
export function yDomain(
  values: readonly number[],
  thresholds: readonly Threshold[],
): [number, number] {
  const all = [...values, ...thresholds.map((threshold) => threshold.value)];
  if (all.length === 0) {
    return [0, 1];
  }
  let low = Math.min(...all);
  let high = Math.max(...all);
  // Never zoom into noise: a value that wobbles by 0.3 % must look like it wobbles by 0.3 %.
  const centre = (low + high) / 2;
  const minSpan = Math.abs(centre) * MIN_RELATIVE_SPAN || 1;
  if (high - low < minSpan) {
    low = centre - minSpan / 2;
    high = centre + minSpan / 2;
  }
  const pad = (high - low) * 0.08;
  return [low - pad, high + pad];
}

export interface TrendChartProps {
  points: readonly TrendPoint[];
  unit: string;
  decimals: number;
  label: string;
  thresholds?: readonly Threshold[];
  markers?: readonly Marker[];
  /** A vertical line at this time (the replay position). */
  cursor?: number | undefined;
  /** Fixes the time axis, for example to the replay range. */
  domain?: readonly [number, number] | undefined;
  height?: number;
}

export function TrendChart({
  points,
  unit,
  decimals,
  label,
  thresholds = [],
  markers = [],
  cursor,
  domain,
  height = 260,
}: TrendChartProps) {
  const [low, high] = yDomain(
    points.map((point) => point.v),
    thresholds,
  );
  const times = points.map((point) => point.t);
  const xDomain: [number, number] = domain
    ? [domain[0], domain[1]]
    : [times.length > 0 ? Math.min(...times) : 0, times.length > 0 ? Math.max(...times) : 1];
  return (
    <div
      role="img"
      aria-label={`${label} trend, ${points.length} samples`}
      style={{ height }}
      className="w-full"
    >
      <ResponsiveContainer
        width="100%"
        height="100%"
        minWidth={0}
        initialDimension={{ width: 640, height }}
      >
        <LineChart data={[...points]} margin={{ top: 8, right: 16, bottom: 0, left: 0 }}>
          <CartesianGrid stroke="var(--border)" strokeDasharray="2 4" vertical={false} />
          <XAxis
            dataKey="t"
            type="number"
            scale="time"
            domain={xDomain}
            tickFormatter={clock}
            stroke="var(--muted-foreground)"
            tickLine={false}
            axisLine={{ stroke: "var(--border)" }}
            fontSize={12}
            minTickGap={48}
          />
          <YAxis
            domain={[low, high]}
            tickFormatter={(value: number) => value.toFixed(decimals)}
            stroke="var(--muted-foreground)"
            tickLine={false}
            axisLine={false}
            fontSize={12}
            width={56}
            unit={` ${unit}`}
          />
          <Tooltip
            isAnimationActive={false}
            contentStyle={{
              background: "var(--popover)",
              border: "1px solid var(--border)",
              borderRadius: 4,
              fontSize: 13,
            }}
            labelFormatter={(value) => formatClock(Number(value))}
            formatter={(value) => [`${Number(value).toFixed(decimals)} ${unit}`, label]}
          />
          {thresholds.map((threshold) => (
            <ReferenceLine
              key={`${threshold.severity}-${threshold.value}`}
              y={threshold.value}
              stroke={SEVERITY_COLOR[threshold.severity]}
              strokeDasharray="6 4"
              strokeOpacity={0.8}
              label={{
                value: `${threshold.severity} limit`,
                position: "insideTopRight",
                fill: SEVERITY_COLOR[threshold.severity],
                fontSize: 11,
              }}
            />
          ))}
          {markers.map((marker) => (
            <ReferenceLine
              key={`${marker.t}-${marker.severity}`}
              x={marker.t}
              stroke={SEVERITY_COLOR[marker.severity]}
              strokeOpacity={0.9}
              strokeWidth={2}
            />
          ))}
          {cursor === undefined ? null : (
            <ReferenceLine x={cursor} stroke="var(--foreground)" strokeWidth={1.5} />
          )}
          <Line
            type="monotone"
            dataKey="v"
            stroke="var(--chart-1)"
            strokeWidth={2}
            dot={false}
            isAnimationActive={false}
            activeDot={{ r: 3 }}
          />
        </LineChart>
      </ResponsiveContainer>
    </div>
  );
}
