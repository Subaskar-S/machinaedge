/** The overview wired to a fake backend and a fake WebSocket: what a user would see. */
import { act, render, screen, waitFor, within } from "@testing-library/react";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";

import { DashboardProvider } from "@/components/dashboard-provider";
import { OverviewView } from "@/components/overview-view";
import { SiteHeader } from "@/components/site-header";
import { type ApiClient, ContractError, NetworkError } from "@/lib/api";
import {
  AnomaliesResponse,
  MachinesResponse,
  StatusResponse,
  type AnomalyEvent,
  type TelemetryMessage,
} from "@/lib/schemas";

import { anomaly, fixture, sample } from "./support";

vi.mock("next/navigation", () => ({ usePathname: () => "/" }));
vi.mock("next/link", () => ({
  default: ({ href, children, ...rest }: { href: string; children: React.ReactNode }) => (
    <a href={href} {...rest}>
      {children}
    </a>
  ),
}));

class FakeWebSocket {
  static instances: FakeWebSocket[] = [];
  onopen: ((event: unknown) => void) | null = null;
  onmessage: ((event: { data: unknown }) => void) | null = null;
  onclose: ((event: unknown) => void) | null = null;
  onerror: ((event: unknown) => void) | null = null;
  constructor(readonly url: string) {
    FakeWebSocket.instances.push(this);
  }
  close(): void {}
  open(): void {
    this.onopen?.({});
  }
  push(type: "telemetry" | "anomaly", data: TelemetryMessage | AnomalyEvent): void {
    this.onmessage?.({ data: JSON.stringify({ schema_version: "1.0", type, data }) });
  }
  pushRaw(data: string): void {
    this.onmessage?.({ data });
  }
}

function fakeApi(
  overrides: Partial<
    Record<"getStatus" | "getMachines" | "getAnomalies", () => Promise<unknown>>
  > = {},
): ApiClient {
  const online = StatusResponse.parse(fixture("status-online"));
  const api = {
    getStatus: overrides.getStatus ?? (() => Promise.resolve(online)),
    getMachines:
      overrides.getMachines ?? (() => Promise.resolve(MachinesResponse.parse(fixture("machines")))),
    getAnomalies:
      overrides.getAnomalies ??
      (() =>
        Promise.resolve(AnomaliesResponse.parse({ schema_version: "1.0", count: 0, items: [] }))),
  };
  return api as unknown as ApiClient;
}

function renderDashboard(api: ApiClient) {
  return render(
    <DashboardProvider client={api}>
      <SiteHeader />
      <OverviewView />
    </DashboardProvider>,
  );
}

const live = () => FakeWebSocket.instances.at(-1) as FakeWebSocket;
const at = (seconds: number) => new Date(Date.now() - 1000 + seconds * 1000).toISOString();

describe("Overview", () => {
  beforeEach(() => {
    FakeWebSocket.instances = [];
    vi.stubGlobal("WebSocket", FakeWebSocket);
  });
  afterEach(() => {
    vi.unstubAllGlobals();
  });

  it("shows machines the moment their first sample arrives", async () => {
    renderDashboard(fakeApi());
    await waitFor(() => {
      expect(FakeWebSocket.instances).toHaveLength(1);
    });
    act(() => {
      live().open();
      live().push("telemetry", sample("machine-01", 1, at(0), { temperature: 66.4 }));
    });
    const panel = await waitFor(() => {
      const found = document.querySelector("[data-machine='machine-01']");
      expect(found).not.toBeNull();
      return found as HTMLElement;
    });
    expect(within(panel).getByText("66.4")).toBeInTheDocument();
    expect(screen.getByText("Live")).toBeInTheDocument();
  });

  it("raises an event and marks the metric the instant an anomaly arrives", async () => {
    renderDashboard(fakeApi());
    await waitFor(() => {
      expect(FakeWebSocket.instances).toHaveLength(1);
    });
    act(() => {
      live().open();
      live().push("telemetry", sample("machine-01", 1, at(0), { temperature: 90 }));
      live().push("anomaly", anomaly({ severity: "critical", timestamp: at(0) }));
    });
    await waitFor(() => {
      expect(document.querySelector("[data-event='threshold_high']")).not.toBeNull();
    });
    expect(document.querySelector("[data-metric='temperature']")).toHaveAttribute(
      "data-severity",
      "critical",
    );
    expect(screen.getByRole("log", { name: "Anomaly events" })).toHaveTextContent("Machine 01");
  });

  it("loads the stored events so a reload does not start with an empty log", async () => {
    const stored = anomaly({ severity: "high", timestamp: "2026-12-04T09:00:00.000Z" });
    renderDashboard(
      fakeApi({
        getAnomalies: () => Promise.resolve({ schema_version: "1.0", count: 1, items: [stored] }),
      }),
    );
    await waitFor(() => {
      expect(document.querySelector("[data-event='threshold_high']")).not.toBeNull();
    });
  });

  it("does not show a message that breaks the contract, and says it discarded it", async () => {
    renderDashboard(fakeApi());
    await waitFor(() => {
      expect(FakeWebSocket.instances).toHaveLength(1);
    });
    act(() => {
      live().open();
      live().pushRaw(
        JSON.stringify({
          schema_version: "1.0",
          type: "telemetry",
          data: { machine_id: "machine-01" },
        }),
      );
      live().pushRaw("not json");
    });
    expect(await screen.findByText("Messages discarded")).toBeInTheDocument();
    expect(document.querySelector("[data-metric]")).toBeNull(); // panels wait with placeholders, no numbers
    expect(screen.getAllByLabelText("Waiting for the first sample").length).toBeGreaterThan(0);
  });

  it("explains an unreachable backend and keeps what it already knows", async () => {
    let failing = false;
    const online = StatusResponse.parse(fixture("status-online"));
    const api = fakeApi({
      getStatus: () =>
        failing ? Promise.reject(new NetworkError("down")) : Promise.resolve(online),
    });
    renderDashboard(api);
    await waitFor(() => {
      expect(FakeWebSocket.instances).toHaveLength(1);
    });
    act(() => {
      live().open();
      live().push("telemetry", sample("machine-01", 1, at(0)));
    });
    await waitFor(() => {
      expect(document.querySelector("[data-machine='machine-01']")).not.toBeNull();
    });
    failing = true;
    // The next poll fails: use fake timers only for that interval.
    await act(async () => {
      await new Promise((resolve) => setTimeout(resolve, 3200));
    });
    expect(await screen.findByText("Backend unreachable")).toBeInTheDocument();
    expect(document.querySelector("[data-machine='machine-01']")).not.toBeNull(); // last values stay
  }, 10_000);

  it("shows an error state, not the data, when the status response breaks the contract", async () => {
    renderDashboard(
      fakeApi({
        getStatus: () => Promise.reject(new ContractError("/api/status", ["gateway: required"])),
      }),
    );
    expect(await screen.findByText("Data not shown")).toBeInTheDocument();
  });

  it("tells the offline-first story in the header and above the machines", async () => {
    const status = StatusResponse.parse(fixture("status-online"));
    if (status.gateway.status) {
      status.gateway.status.mqtt.state = "disconnected";
      status.gateway.status.mqtt.outbox_pending = 312;
    }
    renderDashboard(fakeApi({ getStatus: () => Promise.resolve(status) }));
    expect(await screen.findByText("Running offline")).toBeInTheDocument();
    expect(screen.getByText(/312 records are stored safely on the gateway/)).toBeInTheDocument();
    expect(document.querySelector("[data-backlog='312']")).not.toBeNull();
    // Announced once: the notice itself is the live region, no wrapper repeats it.
    const notice = document.querySelector("[data-notice='offline-first']");
    expect(notice?.getAttribute("role")).toBe("status");
    expect(notice?.parentElement?.closest("[role='status'], [role='alert']")).toBeNull();
  });

  it("shows loading placeholders, not an empty message, before the first answer", () => {
    renderDashboard(
      fakeApi({
        getMachines: () => new Promise(() => undefined),
        getStatus: () => new Promise(() => undefined),
      }),
    );
    expect(document.querySelector("[data-loading='machines']")).not.toBeNull();
    expect(screen.queryByText(/No machines yet/)).toBeNull();
  });
  it("starts with calm placeholders when no machine has reported yet", async () => {
    renderDashboard(
      fakeApi({
        getMachines: () => Promise.resolve({ schema_version: "1.0", items: [] }),
        getStatus: () => Promise.resolve(StatusResponse.parse(fixture("status-unknown"))),
      }),
    );
    expect(await screen.findByText(/No machines yet/)).toBeInTheDocument();
  });
});
