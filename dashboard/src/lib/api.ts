/**
 * The only module that talks HTTP to the backend.
 *
 * Every response is parsed with Zod before anything else sees it (requirement 9.5). A response that
 * does not match its schema is never rendered: it becomes a `ContractError`, which the UI shows as
 * an error state. Failures are one of three classes the UI treats differently:
 *   - `NetworkError`    the backend could not be reached
 *   - `ApiError`        the backend answered with an error-response (stable `code`)
 *   - `ContractError`   the backend answered, but the payload broke the contract
 */
import type { z } from "zod";

import { apiBaseUrl } from "./config";
import {
  AnomaliesResponse,
  ErrorResponse,
  Explanation,
  LatestResponse,
  MachinesResponse,
  SimulatorMachine,
  SimulatorMachinesResponse,
  StatusResponse,
  TelemetryHistoryResponse,
  type AnomalyEvent,
  type TelemetryMessage,
} from "./schemas";

export const REQUEST_TIMEOUT_MS = 8000;
export const MAX_HISTORY_PAGES = 40;
/** The backend waits up to 20 s for the model (and may retry once), so this must be longer. */
export const EXPLAIN_TIMEOUT_MS = 45_000;
const HISTORY_PAGE_SIZE = 1000;

export class NetworkError extends Error {
  override readonly name = "NetworkError";
}

export class ApiError extends Error {
  override readonly name = "ApiError";
  constructor(
    readonly status: number,
    readonly code: string,
    message: string,
    readonly requestId: string | undefined,
  ) {
    super(message);
  }
}

export class ContractError extends Error {
  override readonly name = "ContractError";
  constructor(
    readonly path: string,
    readonly issues: string[],
  ) {
    super(`The response from ${path} does not match the data contract`);
  }
}

export type Fetcher = typeof fetch;

export interface ApiClientOptions {
  baseUrl?: string;
  fetcher?: Fetcher;
  timeoutMs?: number;
}

function describeIssues(error: z.ZodError): string[] {
  return error.issues
    .slice(0, 5)
    .map((issue) => `${issue.path.join(".") || "(root)"}: ${issue.message}`);
}

export class ApiClient {
  private readonly baseUrl: string;
  private readonly fetcher: Fetcher;
  private readonly timeoutMs: number;

  constructor(options: ApiClientOptions = {}) {
    this.baseUrl = options.baseUrl ?? apiBaseUrl();
    this.fetcher = options.fetcher ?? ((input, init) => fetch(input, init));
    this.timeoutMs = options.timeoutMs ?? REQUEST_TIMEOUT_MS;
  }

  private async request<S extends z.ZodType>(
    path: string,
    schema: S,
    init: RequestInit = {},
    signal?: AbortSignal,
    timeoutMs: number = this.timeoutMs,
  ): Promise<z.infer<S>> {
    const timeout = AbortSignal.timeout(timeoutMs);
    const combined = signal ? AbortSignal.any([signal, timeout]) : timeout;
    let response: Response;
    try {
      response = await this.fetcher(`${this.baseUrl}${path}`, { ...init, signal: combined });
    } catch (cause) {
      if (signal?.aborted) {
        throw cause; // the caller cancelled: not a network failure
      }
      throw new NetworkError(`Cannot reach the backend at ${this.baseUrl}`, { cause });
    }

    let body: unknown;
    try {
      body = await response.json();
    } catch {
      body = undefined;
    }

    if (!response.ok) {
      const parsed = ErrorResponse.safeParse(body);
      if (parsed.success) {
        const { code, message, request_id } = parsed.data.error;
        throw new ApiError(response.status, code, message, request_id);
      }
      throw new ApiError(
        response.status,
        "http_error",
        `Request failed with status ${response.status}`,
        undefined,
      );
    }

    const parsed = schema.safeParse(body);
    if (!parsed.success) {
      throw new ContractError(path, describeIssues(parsed.error));
    }
    return parsed.data;
  }

  getStatus(signal?: AbortSignal) {
    return this.request("/api/status", StatusResponse, {}, signal);
  }

  getMachines(signal?: AbortSignal) {
    return this.request("/api/machines", MachinesResponse, {}, signal);
  }

  getLatest(signal?: AbortSignal) {
    return this.request("/api/telemetry/latest", LatestResponse, {}, signal);
  }

  getAnomalies(
    params: {
      machineId?: string;
      from?: string;
      to?: string;
      limit?: number;
      order?: "asc" | "desc";
    } = {},
    signal?: AbortSignal,
  ) {
    const query = new URLSearchParams();
    if (params.machineId) query.set("machine_id", params.machineId);
    if (params.from) query.set("from", params.from);
    if (params.to) query.set("to", params.to);
    if (params.limit) query.set("limit", String(params.limit));
    if (params.order) query.set("order", params.order);
    const text = query.toString();
    return this.request(`/api/anomalies${text ? `?${text}` : ""}`, AnomaliesResponse, {}, signal);
  }

  getHistoryPage(
    params: { machineId: string; from: string; to: string; cursor?: string; limit?: number },
    signal?: AbortSignal,
  ) {
    const query = new URLSearchParams({
      machine_id: params.machineId,
      from: params.from,
      to: params.to,
      limit: String(params.limit ?? HISTORY_PAGE_SIZE),
    });
    if (params.cursor) query.set("cursor", params.cursor);
    return this.request(
      `/api/telemetry/history?${query.toString()}`,
      TelemetryHistoryResponse,
      {},
      signal,
    );
  }

  /** Follows the cursor until the range is exhausted (or the page cap is hit). */
  async getHistory(
    params: { machineId: string; from: string; to: string },
    signal?: AbortSignal,
  ): Promise<{ items: TelemetryMessage[]; truncated: boolean }> {
    const items: TelemetryMessage[] = [];
    let cursor: string | undefined;
    for (let page = 0; page < MAX_HISTORY_PAGES; page += 1) {
      const result = await this.getHistoryPage(
        { ...params, ...(cursor ? { cursor } : {}) },
        signal,
      );
      items.push(...result.items);
      if (result.next_cursor === null) {
        return { items, truncated: false };
      }
      cursor = result.next_cursor;
    }
    return { items, truncated: true };
  }

  /** Advisory explanation of one stored anomaly. Falls back to rule-based text on the backend. */
  explainEvent(eventId: string, signal?: AbortSignal) {
    return this.request(
      "/api/ai/explain",
      Explanation,
      {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ event_id: eventId }),
      },
      signal,
      Math.max(this.timeoutMs, EXPLAIN_TIMEOUT_MS),
    );
  }

  async getSimulatorMachines(signal?: AbortSignal) {
    return this.request("/api/simulator/machines", SimulatorMachinesResponse, {}, signal);
  }

  injectFault(machineId: string, fault: string, rampSeconds?: number) {
    return this.request("/api/simulator/fault", SimulatorMachine, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({
        machine_id: machineId,
        fault,
        ...(rampSeconds === undefined ? {} : { ramp_seconds: rampSeconds }),
      }),
    });
  }

  clearFault(machineId: string) {
    return this.request(
      `/api/simulator/fault?${new URLSearchParams({ machine_id: machineId }).toString()}`,
      SimulatorMachine,
      { method: "DELETE" },
    );
  }
}

/** A short sentence for the UI. Never shows raw payloads or stack traces. */
export function describeFailure(error: unknown): string {
  if (error instanceof ContractError) {
    return "The backend sent data that does not match the contract, so it was not shown.";
  }
  if (error instanceof ApiError) {
    return error.message;
  }
  if (error instanceof NetworkError) {
    return "Cannot reach the backend.";
  }
  return "Something went wrong.";
}

export type { AnomalyEvent };
