"use client";

import { useSyncExternalStore } from "react";

/**
 * One shared clock for the whole page: a store that ticks once a second, read with
 * `useSyncExternalStore`. On the server (and for the first client render) the value is 0, so
 * server-rendered markup never holds a time the browser would then disagree with.
 */
const TICK_MS = 1000;
let current = 0;
let timer: ReturnType<typeof setInterval> | undefined;
const listeners = new Set<() => void>();

function subscribe(listener: () => void): () => void {
  if (listeners.size === 0) {
    current = Date.now();
    timer = setInterval(() => {
      current = Date.now();
      listeners.forEach((notify) => {
        notify();
      });
    }, TICK_MS);
  }
  listeners.add(listener);
  return () => {
    listeners.delete(listener);
    if (listeners.size === 0 && timer !== undefined) {
      clearInterval(timer);
      timer = undefined;
    }
  };
}

export function useNow(): number {
  return useSyncExternalStore(
    subscribe,
    () => current,
    () => 0,
  );
}
