import { render, screen, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { describe, expect, it, vi } from "vitest";

import { ConnectivityChain } from "@/components/connectivity-chain";
import { EventLog, modelLabel } from "@/components/event-log";
import { MachinePanel } from "@/components/machine-panel";
import { NoticeBar } from "@/components/notice-bar";
import { SeverityMark } from "@/components/severity-mark";
import { MIN_RELATIVE_SPAN as SPARK_FLOOR, sparklinePoints } from "@/components/sparkline";
import { MIN_RELATIVE_SPAN, yDomain } from "@/components/trend-chart";
import { markersFor, thresholdsFor } from "@/components/trend-panel";
import type { SeriesPoint } from "@/lib/live-feed";

import { anomaly, sample } from "./support";

const NOW = Date.parse("2026-12-04T10:00:03.000Z");
const T = "2026-12-04T10:00:02.000Z";

const point = (t: number, temperature: number): SeriesPoint => ({
  t,
  sequence: t,
  values: { temperature },
});

describe("SeverityMark", () => {
  it("has a different shape per level, so colour is never the only signal", () => {
    const shapes = (["warning", "high", "critical"] as const).map((severity) => {
      const { container, unmount } = render(<SeverityMark severity={severity} />);
      const tag = container.querySelector("path, rect")?.tagName;
      const label = screen.getByRole("img").getAttribute("aria-label");
      unmount();
      return [tag, label];
    });
    expect(shapes).toEqual([
      ["path", "Warning"],
      ["path", "High"],
      ["rect", "Critical"],
    ]);
  });
});

describe("MachinePanel", () => {
  const props = {
    machineId: "machine-01",
    sample: sample("machine-01", 7, T, { temperature: 65.24, motor_speed: 1449.6 }),
    points: [point(1, 64), point(2, 65)],
    excursions: {},
    linkState: "connected" as const,
    now: NOW,
  };

  it("shows each reading with its unit at the precision of the metric", () => {
    render(<MachinePanel {...props} />);
    const temperature = screen.getByText("Temperature").closest("li");
    expect(temperature).toHaveTextContent("65.2");
    expect(temperature).toHaveTextContent("°C");
    expect(screen.getByText("Motor speed").closest("li")).toHaveTextContent("1450");
    expect(screen.getByText("Connected")).toBeInTheDocument();
    expect(screen.getByText("just now")).toBeInTheDocument();
  });

  it("is quiet while everything is normal", () => {
    const { container } = render(<MachinePanel {...props} />);
    expect(container.querySelector("[data-severity='normal']")).not.toBeNull();
    expect(screen.queryByRole("img", { name: /warning|high|critical/i })).toBeNull();
  });

  it("marks the abnormal metric and the machine with the worst severity, by name and shape", () => {
    render(
      <MachinePanel {...props} excursions={{ temperature: "warning", pressure: "critical" }} />,
    );
    expect(screen.getByText("Temperature").closest("li")).toHaveAttribute(
      "data-severity",
      "warning",
    );
    expect(screen.getByText("Pressure").closest("li")).toHaveAttribute("data-severity", "critical");
    expect(screen.getByText("Vibration").closest("li")).toHaveAttribute("data-severity", "normal");
    const card = document.querySelector("[data-machine='machine-01']");
    expect(card).toHaveAttribute("data-severity", "critical");
    expect(within(card as HTMLElement).getAllByText("Critical").length).toBeGreaterThan(0);
  });

  it("says when the data is old", () => {
    render(<MachinePanel {...props} now={NOW + 10_000} />);
    expect(screen.getByText(/No fresh data/)).toBeInTheDocument();
  });

  it("flags a reading that the gateway marked suspect", () => {
    const suspect = sample("machine-01", 8, T);
    suspect.metrics.temperature.quality = "suspect";
    render(<MachinePanel {...props} sample={suspect} />);
    expect(screen.getByText("Suspect")).toBeInTheDocument();
  });

  it("waits with placeholders before the first sample, and does not invent numbers", () => {
    render(<MachinePanel {...props} sample={undefined} points={[]} />);
    expect(screen.getByLabelText("Waiting for the first sample")).toBeInTheDocument();
    expect(screen.getByText("No sample yet")).toBeInTheDocument();
    expect(screen.queryByText("Temperature")).toBeNull();
  });

  it("shows optional metrics only when the machine reports them", () => {
    const withCurrent = sample("machine-01", 9, T);
    withCurrent.metrics.current = { value: 8.4, unit: "ampere", quality: "good" };
    render(<MachinePanel {...props} sample={withCurrent} />);
    expect(screen.getByText("Current").closest("li")).toHaveTextContent("8.4");
    expect(screen.queryByText("Voltage")).toBeNull();
  });

  it("tells a degraded or disconnected link apart", () => {
    const { rerender } = render(<MachinePanel {...props} linkState="degraded" />);
    expect(screen.getByText("Degraded")).toBeInTheDocument();
    rerender(<MachinePanel {...props} linkState="disconnected" />);
    expect(screen.getByText("Disconnected")).toBeInTheDocument();
  });
});

describe("scaling never exaggerates noise", () => {
  it("keeps a nearly flat sparkline nearly flat", () => {
    const ys = sparklinePoints([1450, 1451, 1449, 1450], 100, 28)
      .split(" ")
      .map((pair) => Number(pair.split(",")[1]));
    expect(Math.max(...ys) - Math.min(...ys)).toBeLessThan(28 * 0.2);
  });
  it("uses the full height for a real change", () => {
    const ys = sparklinePoints([10, 20, 30, 40], 100, 28)
      .split(" ")
      .map((pair) => Number(pair.split(",")[1]));
    expect(Math.max(...ys) - Math.min(...ys)).toBeGreaterThan(20);
  });
  it("draws nothing for fewer than two values and survives constant zero", () => {
    expect(sparklinePoints([5], 100, 28)).toBe("");
    expect(sparklinePoints([0, 0, 0], 100, 28)).not.toContain("NaN");
  });
  it("gives the chart a floor of the minimum relative span and includes the limits", () => {
    const [low, high] = yDomain([57.5, 58.5], []);
    expect(high - low).toBeGreaterThanOrEqual(58 * MIN_RELATIVE_SPAN);
    const [lowWithLimit, highWithLimit] = yDomain(
      [57.5, 58.5],
      [{ value: 75, severity: "warning" }],
    );
    expect(highWithLimit).toBeGreaterThan(75);
    expect(lowWithLimit).toBeLessThan(57.5);
    expect(SPARK_FLOOR).toBeGreaterThan(0);
  });
});

describe("EventLog", () => {
  const events = [
    anomaly({
      severity: "critical",
      timestamp: "2026-12-04T10:00:09.000Z",
      diagnosis: {
        rule_id: "overheating",
        likely_cause: "Cooling failure or overload suspected",
        recommended_inspection: "Check cooling airflow",
        evidence: ["temperature high: 90.00 celsius"],
      },
    }),
    anomaly({
      severity: "warning",
      timestamp: "2026-12-04T10:00:01.000Z",
      threshold: 75,
      value: 76,
    }),
  ];

  it("lists events with severity, machine and time", () => {
    render(<EventLog events={events} />);
    const rows = screen.getAllByRole("listitem").filter((item) => item.hasAttribute("data-event"));
    expect(rows).toHaveLength(2);
    expect(rows[0]).toHaveTextContent("Critical");
    expect(rows[0]).toHaveTextContent("Machine 01");
    expect(rows[0]).toHaveTextContent("10:00:09 UTC");
    expect(rows[0]).toHaveTextContent("Temperature 90.0 °C, limit 85.0 °C");
  });

  it("shows the diagnosis as advice from the gateway, never as an action", () => {
    render(<EventLog events={events} />);
    const callout = document.querySelector("[data-diagnosis='overheating']") as HTMLElement;
    expect(callout).toHaveTextContent("Cooling failure or overload suspected");
    expect(callout).toHaveTextContent("Check cooling airflow");
    expect(callout).toHaveTextContent("Advisory only");
    expect(within(callout).queryByRole("button")).toBeNull();
  });

  it("filters by severity and says so when nothing matches", async () => {
    const user = userEvent.setup();
    render(<EventLog events={events} />);
    await user.click(screen.getByRole("radio", { name: "Warning" }));
    expect(document.querySelectorAll("[data-event]")).toHaveLength(1);
    await user.click(screen.getByRole("radio", { name: "High" }));
    expect(screen.getByText("No events at this severity.")).toBeInTheDocument();
  });

  it("has a calm empty state", () => {
    render(<EventLog events={[]} />);
    expect(screen.getByText(/No anomalies/)).toBeInTheDocument();
  });
});

describe("ConnectivityChain", () => {
  const nodes = [
    { id: "machines", label: "Machines", tone: "ok", detail: "2 of 2 connected" },
    { id: "gateway", label: "Gateway", tone: "ok", detail: "Reporting" },
    {
      id: "broker",
      label: "MQTT broker",
      tone: "bad",
      detail: "Disconnected · 312 records queued",
    },
    { id: "backend", label: "Backend", tone: "ok", detail: "Live" },
  ] as const;

  it("reads in data-flow order and spells out each state for screen readers", () => {
    render(<ConnectivityChain nodes={nodes} backlog={0} />);
    const items = screen.getAllByRole("listitem");
    expect(items.map((item) => item.getAttribute("data-node"))).toEqual([
      "machines",
      "gateway",
      "broker",
      "backend",
    ]);
    expect(items[2]).toHaveTextContent("Fault: Disconnected");
  });

  it("makes the stored backlog impossible to miss", () => {
    render(<ConnectivityChain nodes={nodes} backlog={312} />);
    expect(document.querySelector("[data-backlog='312']")).toHaveTextContent("312 stored locally");
  });

  it("shows no backlog chip when nothing is queued", () => {
    render(<ConnectivityChain nodes={nodes} backlog={0} />);
    expect(document.querySelector("[data-backlog]")).toBeNull();
  });
});

describe("NoticeBar", () => {
  it("renders nothing when all is well", () => {
    const { container } = render(<NoticeBar notices={[]} />);
    expect(container).toBeEmptyDOMElement();
  });
  it("renders each notice with its title and text", () => {
    render(
      <NoticeBar
        notices={[
          {
            id: "offline-first",
            tone: "warn",
            title: "Running offline",
            text: "312 records are stored safely.",
          },
        ]}
      />,
    );
    expect(screen.getByText("Running offline")).toBeInTheDocument();
    expect(screen.getByText("312 records are stored safely.")).toBeInTheDocument();
  });
});

describe("trend helpers", () => {
  const events = [
    anomaly({ severity: "warning", threshold: 75, timestamp: "2026-12-04T10:00:01.000Z" }),
    anomaly({ severity: "warning", threshold: 75, timestamp: "2026-12-04T10:00:03.000Z" }),
    anomaly({ severity: "critical", threshold: 85, timestamp: "2026-12-04T10:00:05.000Z" }),
    anomaly({ severity: "high", machine_id: "other-machine", threshold: 99 }),
  ];
  it("draws each reported limit once, for the right machine and metric", () => {
    expect(thresholdsFor("machine-01", "temperature", events)).toEqual([
      { value: 75, severity: "warning" },
      { value: 85, severity: "critical" },
    ]);
    expect(thresholdsFor("machine-01", "pressure", events)).toEqual([]);
  });
  it("marks events inside the visible window only", () => {
    const from = Date.parse("2026-12-04T10:00:02.000Z");
    expect(
      markersFor("machine-01", "temperature", events, from).map((marker) => marker.severity),
    ).toEqual(["warning", "critical"]);
  });
});

describe("deriveIncidents", () => {
  it("lists only machines that are abnormal and carries the newest diagnosis", async () => {
    const { deriveIncidents } = await import("@/components/incident-banner");
    const diagnosis = {
      rule_id: "bearing_wear",
      likely_cause: "Motor bearing wear suspected",
      recommended_inspection: "Inspect bearings",
      evidence: ["vibration high"],
    };
    const events = [
      anomaly({ severity: "critical", machine_id: "machine-01", diagnosis }),
      anomaly({ severity: "warning", machine_id: "machine-01" }),
    ];
    const incidents = deriveIncidents(
      { "machine-01": { temperature: "critical" }, "legacy-press-02": {} },
      events,
    );
    expect(incidents).toHaveLength(1);
    expect(incidents[0]).toMatchObject({ machineId: "machine-01", severity: "critical" });
    expect(incidents[0]?.diagnosis?.likely_cause).toBe("Motor bearing wear suspected");
  });
});

describe("EventLog explanation", () => {
  const event = anomaly({ severity: "high", timestamp: "2026-12-04T10:00:09.000Z" });
  const base = {
    event_id: event.event_id,
    summary: "The bearing is likely wearing.",
    checks: ["Inspect the bearing."],
    evidence: ["Reading: temperature = 90 celsius"],
    advisory: "Advisory only. Nothing here is executed or changes a machine.",
  };

  it("offers no button unless an explain function is given", () => {
    render(<EventLog events={[event]} />);
    expect(screen.queryByRole("button", { name: "Explain this event" })).toBeNull();
  });

  it("labels an AI answer with its model and lists the evidence", async () => {
    const user = userEvent.setup();
    const explain = vi.fn().mockResolvedValue({ ...base, source: "ai", model: "test-model" });
    render(<EventLog events={[event]} explain={explain} />);
    await user.click(screen.getByRole("button", { name: "Explain this event" }));
    const view = await screen.findByText(base.summary);
    const box = view.closest("[data-explanation]") as HTMLElement;
    expect(box).toHaveAttribute("data-explanation", "ai");
    expect(box).toHaveTextContent("AI-generated · test-model");
    expect(box).toHaveTextContent("Reading: temperature = 90 celsius");
    expect(explain).toHaveBeenCalledWith(event.event_id);
  });

  it("labels a rule-based answer and says why the AI was not used", async () => {
    const user = userEvent.setup();
    const explain = vi
      .fn()
      .mockResolvedValue({ ...base, source: "rule_based", fallback_reason: "unreachable" });
    render(<EventLog events={[event]} explain={explain} />);
    await user.click(screen.getByRole("button", { name: "Explain this event" }));
    const box = (await screen.findByText(base.summary)).closest("[data-explanation]");
    expect(box).toHaveAttribute("data-explanation", "rule_based");
    expect(box).toHaveTextContent("Rule-based");
    expect(box).toHaveTextContent("AI not used: the AI service could not be reached");
  });

  it("shows a calm message when the request fails and allows a retry", async () => {
    const user = userEvent.setup();
    const explain = vi.fn().mockRejectedValue(new Error("down"));
    render(<EventLog events={[event]} explain={explain} />);
    await user.click(screen.getByRole("button", { name: "Explain this event" }));
    expect(await screen.findByText(/could not be loaded/)).toBeInTheDocument();
    expect(screen.getByRole("button", { name: "Explain this event" })).toBeInTheDocument();
  });
});

describe("Polish: replay cards, repeated diagnoses, model label", () => {
  it("a replay card says when its sample is from, never 'just now'", () => {
    render(
      <MachinePanel
        machineId="machine-01"
        sample={sample("machine-01", 1, T)}
        points={[]}
        excursions={{}}
        linkState="connected"
        now={Date.parse(T) + 500}
        historical
      />,
    );
    expect(screen.getByText("Sample at 10:00:02 UTC")).toBeInTheDocument();
    expect(screen.queryByText(/just now/)).toBeNull();
  });

  it("a replay card before the machine's first sample says so instead of loading", () => {
    render(
      <MachinePanel
        machineId="machine-01"
        sample={undefined}
        points={[]}
        excursions={{}}
        linkState="unknown"
        now={NOW}
        historical
      />,
    );
    expect(screen.getByText("Not reporting yet")).toBeInTheDocument();
    expect(document.querySelector("[aria-busy='true']")).toBeNull();
  });

  it("shows the diagnosis block once per machine and rule, newest first", () => {
    const diagnosis = {
      rule_id: "overheating",
      likely_cause: "Cooling failure or overload suspected",
      recommended_inspection: "Check cooling airflow",
      evidence: ["temperature high"],
    };
    const events = [
      anomaly({ severity: "critical", timestamp: "2026-12-04T10:00:09.000Z", diagnosis }),
      anomaly({ severity: "high", timestamp: "2026-12-04T10:00:08.000Z", diagnosis }),
    ];
    render(<EventLog events={events} />);
    expect(document.querySelectorAll("[data-diagnosis='overheating']")).toHaveLength(1);
    expect(document.querySelectorAll("[data-diagnosis-repeat='overheating']")).toHaveLength(1);
  });

  it("names a Gemini model plainly and keeps the exact id in the tooltip", () => {
    expect(modelLabel("gemini-4-hydrogen")).toBe("Gemini");
    expect(modelLabel("other-model")).toBe("other-model");
    expect(modelLabel(undefined)).toBe("");
  });
});
