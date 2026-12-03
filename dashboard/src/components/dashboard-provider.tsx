"use client";

import {
  createContext,
  useContext,
  useEffect,
  useMemo,
  useReducer,
  useState,
  type ReactNode,
} from "react";

import { useNow } from "@/hooks/use-now";
import { usePolling } from "@/hooks/use-polling";
import { ApiClient } from "@/lib/api";
import { websocketUrl } from "@/lib/config";
import {
  LiveConnection,
  initialLiveState,
  liveReducer,
  type ConnectionState,
  type LiveState,
} from "@/lib/live-feed";
import type { MachineSummary, StatusResponse } from "@/lib/schemas";

const STATUS_INTERVAL_MS = 3000;
const MACHINES_INTERVAL_MS = 5000;
const SEED_ANOMALIES = 50;

export interface DashboardData {
  api: ApiClient;
  live: LiveState;
  connection: ConnectionState;
  /** The backend's view: database, broker and the gateway's own report. Null until the first answer. */
  status: StatusResponse | null;
  /** Set while the backend cannot be reached or sent something that breaks the contract. */
  statusError: unknown;
  machines: readonly MachineSummary[];
  /** Milliseconds since the epoch, 0 before the first client render. */
  now: number;
}

const Context = createContext<DashboardData | null>(null);

export function DashboardProvider({
  children,
  client,
}: {
  children: ReactNode;
  client?: ApiClient;
}) {
  const api = useMemo(() => client ?? new ApiClient(), [client]);
  const [live, dispatch] = useReducer(liveReducer, initialLiveState);
  const [connection, setConnection] = useState<ConnectionState>("connecting");
  const now = useNow();
  const status = usePolling((signal) => api.getStatus(signal), STATUS_INTERVAL_MS);
  const machines = usePolling(
    async (signal) => (await api.getMachines(signal)).items,
    MACHINES_INTERVAL_MS,
  );

  useEffect(() => {
    const connectionManager = new LiveConnection({
      url: websocketUrl(),
      onFrame: (frame) => {
        dispatch({ type: "frame", frame });
      },
      onInvalid: () => {
        dispatch({ type: "invalid" });
      },
      onState: setConnection,
    });
    connectionManager.start();
    return () => {
      connectionManager.stop();
    };
  }, []);

  // After a reload the live feed starts empty; the stored anomalies fill the event log at once.
  useEffect(() => {
    const controller = new AbortController();
    api
      .getAnomalies({ limit: SEED_ANOMALIES }, controller.signal)
      .then((result) => {
        dispatch({ type: "seed", anomalies: result.items });
      })
      .catch(() => undefined); // not fatal: live events still arrive and the status banner explains
    return () => {
      controller.abort();
    };
  }, [api]);

  const value = useMemo<DashboardData>(
    () => ({
      api,
      live,
      connection,
      status: status.data,
      statusError: status.error,
      machines: machines.data ?? [],
      now,
    }),
    [api, live, connection, status.data, status.error, machines.data, now],
  );
  return <Context value={value}>{children}</Context>;
}

export function useDashboard(): DashboardData {
  const value = useContext(Context);
  if (value === null) {
    throw new Error("useDashboard must be used inside <DashboardProvider>");
  }
  return value;
}
