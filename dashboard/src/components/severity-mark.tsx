import { cn } from "@/lib/utils";
import type { Severity } from "@/lib/alerts";

const LABEL: Record<Severity, string> = { warning: "Warning", high: "High", critical: "Critical" };

export function severityLabel(severity: Severity): string {
  return LABEL[severity];
}

/** Colour classes per severity. Colour is never the only signal: every level has its own shape. */
export const SEVERITY_TEXT: Record<Severity, string> = {
  warning: "text-warning",
  high: "text-high",
  critical: "text-critical",
};
export const SEVERITY_BORDER: Record<Severity, string> = {
  warning: "border-warning",
  high: "border-high",
  critical: "border-critical",
};

/** Triangle = warning, diamond = high, square = critical (the ISA-18.2 convention). */
export function SeverityMark({
  severity,
  className,
  decorative = false,
}: {
  severity: Severity;
  className?: string;
  decorative?: boolean;
}) {
  const shape =
    severity === "warning" ? (
      <path d="M8 2 15 14H1z" />
    ) : severity === "high" ? (
      <path d="M8 1 15 8 8 15 1 8z" />
    ) : (
      <rect x="2" y="2" width="12" height="12" rx="1" />
    );
  return (
    <svg
      viewBox="0 0 16 16"
      className={cn("size-3.5 shrink-0 fill-current", SEVERITY_TEXT[severity], className)}
      role={decorative ? undefined : "img"}
      aria-label={decorative ? undefined : severityLabel(severity)}
      aria-hidden={decorative ? true : undefined}
    >
      {shape}
    </svg>
  );
}
