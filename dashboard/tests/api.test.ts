import { describe, expect, it, vi } from "vitest";

import {
  ApiClient,
  ApiError,
  ContractError,
  NetworkError,
  describeFailure,
  MAX_HISTORY_PAGES,
} from "@/lib/api";

import { fixture } from "./support";

const BASE = "http://backend.test";

function respond(body: unknown, status = 200): Response {
  return new Response(JSON.stringify(body), {
    status,
    headers: { "Content-Type": "application/json" },
  });
}

function client(fetcher: typeof fetch): ApiClient {
  return new ApiClient({ baseUrl: BASE, fetcher });
}

describe("ApiClient", () => {
  it("returns a parsed, typed response and calls the right URL", async () => {
    const fetcher = vi.fn(() => Promise.resolve(respond(fixture("status-online"))));
    const status = await client(fetcher).getStatus();
    expect(status.gateway.state).toBe("online");
    expect(fetcher).toHaveBeenCalledWith(`${BASE}/api/status`, expect.anything());
  });

  it("turns a payload that breaks the contract into a ContractError and shows nothing of it", async () => {
    const broken = { ...(fixture("machines") as object), items: [{ machine_id: "Not Valid" }] };
    const api = client(() => Promise.resolve(respond(broken)));
    const failure = await api.getMachines().catch((error: unknown) => error);
    expect(failure).toBeInstanceOf(ContractError);
    expect((failure as ContractError).issues.length).toBeGreaterThan(0);
    expect(describeFailure(failure)).toMatch(/does not match the contract, so it was not shown/);
  });

  it("turns an error-response into an ApiError with its stable code and request id", async () => {
    const api = client(() => Promise.resolve(respond(fixture("error-unknown-machine"), 404)));
    const failure = await api.getLatest().catch((error: unknown) => error);
    expect(failure).toBeInstanceOf(ApiError);
    expect(failure).toMatchObject({
      status: 404,
      code: "unknown_machine",
      requestId: "sample-request",
    });
  });

  it("treats an error body that is not an error-response as a generic http_error", async () => {
    const api = client(() =>
      Promise.resolve(new Response("<html>bad gateway</html>", { status: 502 })),
    );
    const failure = await api.getStatus().catch((error: unknown) => error);
    expect(failure).toMatchObject({ status: 502, code: "http_error" });
  });

  it("reports an unreachable backend as a NetworkError", async () => {
    const api = client(() => Promise.reject(new TypeError("fetch failed")));
    const failure = await api.getStatus().catch((error: unknown) => error);
    expect(failure).toBeInstanceOf(NetworkError);
    expect(describeFailure(failure)).toBe("Cannot reach the backend.");
  });

  it("does not report a cancelled request as a network failure", async () => {
    const controller = new AbortController();
    const api = client(
      (_url, init) =>
        new Promise((_resolve, reject) => {
          init?.signal?.addEventListener("abort", () => {
            reject(new DOMException("aborted", "AbortError"));
          });
        }),
    );
    const pending = api.getStatus(controller.signal).catch((error: unknown) => error);
    controller.abort();
    const failure = await pending;
    expect(failure).not.toBeInstanceOf(NetworkError);
  });

  it("follows the cursor until the range is exhausted", async () => {
    const first = fixture("history-page") as { next_cursor: string };
    const last = fixture("history-last-page");
    const urls: string[] = [];
    const fetcher = vi.fn((url: string) => {
      urls.push(url);
      return Promise.resolve(respond(urls.length === 1 ? first : last));
    });
    const result = await client(fetcher as unknown as typeof fetch).getHistory({
      machineId: "machine-01",
      from: "2026-12-04T10:00:00Z",
      to: "2026-12-04T11:00:00Z",
    });
    expect(urls).toHaveLength(2);
    expect(urls[0]).not.toContain("cursor=");
    expect(urls[1]).toContain(`cursor=${encodeURIComponent(first.next_cursor)}`);
    expect(result.truncated).toBe(false);
    expect(result.items.length).toBeGreaterThan(4);
  });

  it("stops at the page cap and says the result is truncated", async () => {
    const endless = fixture("history-page");
    const fetcher = vi.fn(() => Promise.resolve(respond(endless)));
    const result = await client(fetcher).getHistory({
      machineId: "machine-01",
      from: "2026-12-04T10:00:00Z",
      to: "2026-12-04T11:00:00Z",
    });
    expect(fetcher).toHaveBeenCalledTimes(MAX_HISTORY_PAGES);
    expect(result.truncated).toBe(true);
  });

  it("sends a fault request as JSON with the ramp only when one is given", async () => {
    const bodies: unknown[] = [];
    const fetcher = vi.fn((_url: string, init?: RequestInit) => {
      bodies.push(JSON.parse(typeof init?.body === "string" ? init.body : "null"));
      return Promise.resolve(respond(fixture("simulator-fault")));
    });
    const api = client(fetcher as unknown as typeof fetch);
    await api.injectFault("machine-01", "bearing_wear", 8);
    await api.injectFault("machine-01", "overheating");
    expect(bodies).toEqual([
      { machine_id: "machine-01", fault: "bearing_wear", ramp_seconds: 8 },
      { machine_id: "machine-01", fault: "overheating" },
    ]);
  });

  it("encodes the machine id of a clear request", async () => {
    const fetcher = vi.fn(() => Promise.resolve(respond(fixture("simulator-fault"))));
    await client(fetcher).clearFault("machine-01");
    expect(fetcher).toHaveBeenCalledWith(
      `${BASE}/api/simulator/fault?machine_id=machine-01`,
      expect.objectContaining({ method: "DELETE" }),
    );
  });
});

describe("ApiClient.explainEvent", () => {
  const eventId = "11111111-1111-4111-8111-111111111111";
  const body = {
    event_id: eventId,
    source: "rule_based",
    fallback_reason: "not_configured",
    summary: "Likely cause: cooling failure",
    checks: ["Check cooling airflow"],
    evidence: ["Event: threshold_high"],
    advisory: "Advisory only.",
  };

  it("posts the event id and parses the labelled explanation", async () => {
    const fetcher = vi.fn(() => Promise.resolve(respond(body)));
    const result = await client(fetcher).explainEvent(eventId);
    expect(result.source).toBe("rule_based");
    expect(fetcher).toHaveBeenCalledWith(
      `${BASE}/api/ai/explain`,
      expect.objectContaining({ method: "POST", body: JSON.stringify({ event_id: eventId }) }),
    );
  });

  it("rejects an answer that has no source label", async () => {
    const unlabelled: Record<string, unknown> = { ...body };
    delete unlabelled.source;
    const failure = await client(() => Promise.resolve(respond(unlabelled)))
      .explainEvent(eventId)
      .catch((error: unknown) => error);
    expect(failure).toBeInstanceOf(ContractError);
  });

  it("waits longer than the normal request timeout for the model", async () => {
    // A fetcher that honours the abort signal and answers after 50 ms. The normal timeout is 5 ms.
    const slow: typeof fetch = (_input, init) =>
      new Promise<Response>((resolve, reject) => {
        const timer = setTimeout(() => {
          resolve(respond(body));
        }, 50);
        init?.signal?.addEventListener("abort", () => {
          clearTimeout(timer);
          reject(new DOMException("aborted", "AbortError"));
        });
      });
    const api = new ApiClient({ baseUrl: BASE, fetcher: slow, timeoutMs: 5 });
    await expect(api.explainEvent(eventId)).resolves.toMatchObject({ source: "rule_based" });
    await expect(api.getStatus()).rejects.toBeInstanceOf(NetworkError);
  });
});
