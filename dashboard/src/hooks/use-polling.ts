"use client";

import { useCallback, useEffect, useRef, useState } from "react";

export interface Polled<T> {
  /** The last successful result. It is kept while a later request fails, so the screen does not blank. */
  data: T | null;
  /** The failure of the most recent request, or null once a request succeeded again. */
  error: unknown;
  /** True until the first request has finished. */
  loading: boolean;
  refresh: () => void;
}

/** Calls `load` now and then every `intervalMs`, ignoring results that arrive after unmount. */
export function usePolling<T>(
  load: (signal: AbortSignal) => Promise<T>,
  intervalMs: number,
): Polled<T> {
  const [data, setData] = useState<T | null>(null);
  const [error, setError] = useState<unknown>(null);
  const [loading, setLoading] = useState(true);
  const loader = useRef(load);
  const [tick, setTick] = useState(0);

  useEffect(() => {
    loader.current = load; // the newest callback is used by the next request, without restarting the timer
  });

  useEffect(() => {
    const controller = new AbortController();
    let timer: ReturnType<typeof setTimeout> | undefined;
    const run = async () => {
      try {
        const result = await loader.current(controller.signal);
        if (!controller.signal.aborted) {
          setData(result);
          setError(null);
        }
      } catch (failure) {
        if (!controller.signal.aborted) {
          setError(failure);
        }
      } finally {
        if (!controller.signal.aborted) {
          setLoading(false);
          timer = setTimeout(() => void run(), intervalMs);
        }
      }
    };
    void run();
    return () => {
      controller.abort();
      if (timer !== undefined) clearTimeout(timer);
    };
  }, [intervalMs, tick]);

  const refresh = useCallback(() => {
    setTick((value) => value + 1);
  }, []);
  return { data, error, loading, refresh };
}
