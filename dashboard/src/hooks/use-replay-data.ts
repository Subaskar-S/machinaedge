"use client";

import { useEffect, useState } from "react";
import type { ApiClient } from "@/lib/api";
import { rangeFor, toApiTime, type RangePreset, type TimeRange } from "@/lib/replay";
import type { AnomalyEvent, TelemetryMessage } from "@/lib/schemas";

/** The most events a replay range shows. The API caps one page at 1000. */
export const REPLAY_EVENT_LIMIT = 1000;

export type ReplayData =
  | { status: "loading" }
  | { status: "error"; error: unknown }
  | {
      status: "ready";
      range: TimeRange;
      /** Samples per machine, ascending by time. */
      samples: Readonly<Record<string, readonly TelemetryMessage[]>>;
      events: readonly AnomalyEvent[];
      /** True when a range held more samples than the page cap allows. */
      truncated: boolean;
    };

export interface ReplayRequest {
  readonly api: ApiClient;
  readonly machineIds: readonly string[];
  readonly preset: RangePreset;
  /** Bumped by the caller to load the same range again. */
  readonly reload: number;
}

/**
 * Loads the stored history for a preset: the newest event first (it anchors "Around last event"),
 * then the samples of every machine and the events of the range. The range is fixed when the
 * request starts, so the live clock never makes the data reload by itself.
 */
export function useReplayData({ api, machineIds, preset, reload }: ReplayRequest): ReplayData {
  const idsKey = machineIds.join("|");
  const requestKey = `${idsKey}#${preset}#${reload}`;
  // The result is stored with the request it answers: a stale answer reads as "loading".
  const [result, setResult] = useState<{ key: string; data: ReplayData } | null>(null);

  useEffect(() => {
    if (idsKey === "") {
      return;
    }
    const ids = idsKey.split("|");
    const controller = new AbortController();
    const { signal } = controller;
    void (async () => {
      try {
        const now = Date.now();
        const newest = await api.getAnomalies({ limit: 1, order: "desc" }, signal);
        const lastEvent = newest.items[0] ? Date.parse(newest.items[0].timestamp) : undefined;
        const range = rangeFor(preset, now, lastEvent);
        const from = toApiTime(range.from);
        const to = toApiTime(range.to);
        const [histories, events] = await Promise.all([
          Promise.all(ids.map((machineId) => api.getHistory({ machineId, from, to }, signal))),
          api.getAnomalies({ from, to, limit: REPLAY_EVENT_LIMIT, order: "asc" }, signal),
        ]);
        if (signal.aborted) return;
        const samples: Record<string, readonly TelemetryMessage[]> = {};
        let truncated = false;
        ids.forEach((machineId, index) => {
          const history = histories[index];
          samples[machineId] = history?.items ?? [];
          truncated ||= history?.truncated ?? false;
        });
        setResult({
          key: requestKey,
          data: { status: "ready", range, samples, events: events.items, truncated },
        });
      } catch (error) {
        if (!signal.aborted) {
          setResult({ key: requestKey, data: { status: "error", error } });
        }
      }
    })();
    return () => {
      controller.abort();
    };
  }, [api, idsKey, preset, reload, requestKey]);

  return idsKey !== "" && result?.key === requestKey ? result.data : { status: "loading" };
}
