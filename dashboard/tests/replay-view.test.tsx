/** The replay page wired to a fake backend: what a user sees and can do. */
import { render, screen, waitFor, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, describe, expect, it, vi } from "vitest";
import { DashboardProvider } from "@/components/dashboard-provider";
import { ReplayView } from "@/components/replay-view";
import { formatClock } from "@/lib/format";
import { ApiError, type ApiClient } from "@/lib/api";
import { AnomaliesResponse, MachinesResponse, StatusResponse } from "@/lib/schemas";
import { anomaly, fixture, sample } from "./support";

class QuietSocket {
  onopen = null;
  onmessage = null;
  onclose = null;
  onerror = null;
  close(): void {}
}

// The range of "Around last event" ends at the real clock, so the data must lie in the past.
const T0 = Math.floor((Date.now() - 10 * 60_000) / 1000) * 1000;
const iso = (s: number) => new Date(T0 + s * 1000).toISOString();

function fakeApi(getHistory: ApiClient["getHistory"]): ApiClient {
  const event = anomaly({ severity: "critical", timestamp: iso(60), machine_id: "machine-01" });
  return {
    getStatus: () => Promise.resolve(StatusResponse.parse(fixture("status-online"))),
    getMachines: () => Promise.resolve(MachinesResponse.parse(fixture("machines"))),
    getAnomalies: () =>
      Promise.resolve(AnomaliesResponse.parse({ schema_version: "1.0", count: 1, items: [event] })),
    getHistory,
  } as unknown as ApiClient;
}

afterEach(() => {
  vi.unstubAllGlobals();
});

function renderReplay(api: ApiClient) {
  vi.stubGlobal("WebSocket", QuietSocket);
  return render(
    <DashboardProvider client={api}>
      <ReplayView />
    </DashboardProvider>,
  );
}

describe("ReplayView", () => {
  it("loads history, shows the machine at the start position and a flag for the event", async () => {
    const getHistory = vi.fn((params: { machineId: string }) =>
      Promise.resolve({
        items: [0, 10, 20, 60, 70].map((s, i) => sample(params.machineId, i, iso(s))),
        truncated: false,
      }),
    );
    renderReplay(fakeApi(getHistory));
    const flag = await screen.findByRole("button", { name: /Jump to critical event/ });
    expect(getHistory).toHaveBeenCalled();
    expect(document.querySelector("[data-machine]")).not.toBeNull();
    await userEvent.click(flag);
    const clock = document.querySelector("[data-replay-clock]");
    expect(clock?.textContent).toContain(formatClock(T0 + 60_000));
    expect(screen.getByRole("log", { name: "Anomaly events" })).toBeInTheDocument();
  });

  it("says so when the range holds no samples", async () => {
    renderReplay(fakeApi(() => Promise.resolve({ items: [], truncated: false })));
    await waitFor(() => {
      expect(document.querySelector("[data-empty='replay']")).not.toBeNull();
    });
  });

  it("reports a failed load and offers a retry", async () => {
    const getHistory = vi
      .fn()
      .mockRejectedValueOnce(new ApiError(503, "database_unavailable", "down", "req-1"))
      .mockResolvedValue({ items: [], truncated: false });
    renderReplay(fakeApi(getHistory));
    const alert = await screen.findByText("History could not be loaded");
    expect(alert).toBeInTheDocument();
    await userEvent.click(
      within(alert.closest("[role='alert']") as HTMLElement).getByRole("button"),
    );
    await waitFor(() => {
      expect(document.querySelector("[data-empty='replay']")).not.toBeNull();
    });
  });
});
