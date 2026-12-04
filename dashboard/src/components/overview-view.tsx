"use client";

import { useMemo } from "react";

import { activeExcursions, severityRank, type Severity } from "@/lib/alerts";
import { deriveNotices } from "@/lib/connectivity";
import { knownMachineIds, linkStateOf } from "@/lib/machines";
import type { MetricName } from "@/lib/metrics";

import { useDashboard } from "./dashboard-provider";
import { EventLog } from "./event-log";
import { IncidentBanner, deriveIncidents, type Incident } from "./incident-banner";
import { IntroStrip } from "./intro-strip";
import { MachinePanel } from "./machine-panel";
import { NoticeBar } from "./notice-bar";
import { Skeleton } from "./ui/skeleton";
import { TrendPanel } from "./trend-panel";

export function OverviewView() {
  const { api, live, status, statusError, connection, machines, now } = useDashboard();
  const ids = useMemo(
    () => knownMachineIds(live.latest, machines, status),
    [live.latest, machines, status],
  );
  // The trend follows the worst abnormal metric, so the chart shows the fault without a click.
  const focus = useMemo(() => {
    let found: { machineId: string; metric: MetricName; severity: Severity } | undefined;
    for (const id of ids) {
      const excursions = activeExcursions(id, live.latest[id], live.anomalies, now);
      for (const [metric, severity] of Object.entries(excursions)) {
        if (found === undefined || severityRank(severity) > severityRank(found.severity)) {
          found = { machineId: id, metric: metric as MetricName, severity };
        }
      }
    }
    return found;
  }, [ids, live.latest, live.anomalies, now]);
  const incidents = useMemo<Incident[]>(() => {
    const byMachine: Record<string, ReturnType<typeof activeExcursions>> = {};
    for (const id of ids) {
      byMachine[id] = activeExcursions(id, live.latest[id], live.anomalies, now);
    }
    return deriveIncidents(byMachine, live.anomalies);
  }, [ids, live.latest, live.anomalies, now]);
  const notices = deriveNotices({
    status,
    statusError,
    connection,
    invalidFrames: live.invalidFrames,
  });

  return (
    <div className="mx-auto flex max-w-[1500px] flex-col gap-5 px-4 py-6 lg:px-6">
      <h1 className="sr-only">Live overview</h1>
      <NoticeBar notices={notices} />
      {incidents.length === 0 ? <IntroStrip /> : <IncidentBanner incidents={incidents} />}
      <div className="grid gap-6 xl:grid-cols-[minmax(0,1fr)_26rem]">
        <div className="flex min-w-0 flex-col gap-6">
          {ids.length === 0 && status === null && statusError == null ? (
            <div
              className="grid gap-6 md:grid-cols-2"
              aria-busy="true"
              aria-label="Connecting to the gateway…"
              data-loading="machines"
            >
              <Skeleton className="h-64 rounded-lg" />
              <Skeleton className="h-64 rounded-lg" />
            </div>
          ) : ids.length === 0 ? (
            <p
              className="rounded-lg border border-dashed border-border p-10 text-center text-muted-foreground"
              data-empty="machines"
            >
              No machines yet. Start the gateway and the simulator, and the first machine appears
              within a second.
            </p>
          ) : (
            <div className="grid gap-6 md:grid-cols-2">
              {ids.map((id) => (
                <MachinePanel
                  key={id}
                  machineId={id}
                  sample={live.latest[id]}
                  points={live.series[id] ?? []}
                  excursions={activeExcursions(id, live.latest[id], live.anomalies, now)}
                  linkState={linkStateOf(id, machines)}
                  now={now}
                />
              ))}
            </div>
          )}
          <TrendPanel
            machineIds={ids}
            series={live.series}
            anomalies={live.anomalies}
            focus={focus}
          />
        </div>
        <EventLog
          events={live.anomalies}
          className="xl:sticky xl:top-20 xl:self-start"
          explain={(eventId) => api.explainEvent(eventId)}
        />
      </div>
    </div>
  );
}
