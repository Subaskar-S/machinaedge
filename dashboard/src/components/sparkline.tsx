import { cn } from "@/lib/utils";

const PAD = 2;
/** The box always covers at least this fraction of the value. */
export const MIN_RELATIVE_SPAN = 0.06;

/** Turns values into SVG polyline points scaled to the box. Exported for tests. */
export function sparklinePoints(values: readonly number[], width: number, height: number): string {
  if (values.length < 2) {
    return "";
  }
  const low = Math.min(...values);
  const high = Math.max(...values);
  const middle = (low + high) / 2;
  // A floor on the span keeps sensor noise from filling the whole box: a flat series stays flat.
  const span = Math.max(high - low, Math.abs(middle) * MIN_RELATIVE_SPAN, 1e-9);
  const step = (width - PAD * 2) / (values.length - 1);
  return values
    .map((value, index) => {
      const ratio = 0.5 + (value - middle) / span;
      const x = PAD + index * step;
      const y = PAD + (1 - ratio) * (height - PAD * 2);
      return `${x.toFixed(1)},${y.toFixed(1)}`;
    })
    .join(" ");
}

/** A tiny trend line. Decorative: the value next to it carries the information. */
export function Sparkline({
  values,
  width = 112,
  height = 28,
  className,
}: {
  values: readonly number[];
  width?: number;
  height?: number;
  className?: string;
}) {
  const points = sparklinePoints(values, width, height);
  return (
    <svg
      viewBox={`0 0 ${width} ${height}`}
      className={cn("h-7 w-28 shrink-0 overflow-visible", className)}
      aria-hidden="true"
      focusable="false"
    >
      {points === "" ? (
        <line
          x1={PAD}
          x2={width - PAD}
          y1={height / 2}
          y2={height / 2}
          stroke="currentColor"
          strokeOpacity={0.3}
          strokeDasharray="2 3"
        />
      ) : (
        <polyline
          points={points}
          fill="none"
          stroke="currentColor"
          strokeWidth={1.5}
          strokeLinejoin="round"
          strokeLinecap="round"
        />
      )}
    </svg>
  );
}
