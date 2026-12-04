import Link from "next/link";

/**
 * One sentence on what the visitor is looking at, shown while nothing is wrong. When an incident
 * is active the incident banner takes this place, so the fault is the first thing on the page.
 */
export function IntroStrip() {
  return (
    <section
      aria-label="About this demo"
      data-intro
      className="flex flex-wrap items-center gap-x-4 gap-y-2 rounded-lg border border-border bg-card px-4 py-3 text-sm"
    >
      <p className="min-w-0 flex-1 basis-80 text-muted-foreground">
        <span className="font-medium text-foreground">
          Two legacy Modbus machines, brought online.
        </span>{" "}
        A C++ gateway on the edge reads them without writing a single register, detects and
        diagnoses faults with no cloud, and keeps every sample through network outages.
      </p>
      <p className="text-muted-foreground">
        Try it: <span className="font-medium text-foreground">Simulate fault</span> (top right),
        then{" "}
        <Link href="/replay" className="font-medium text-foreground">
          Replay
        </Link>{" "}
        what led to it.
      </p>
    </section>
  );
}
