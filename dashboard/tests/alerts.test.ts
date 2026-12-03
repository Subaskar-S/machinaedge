import { describe, expect, it } from "vitest";

import {
  OUTLIER_ACTIVE_MS,
  activeExcursions,
  describeReading,
  kindLabel,
  machineSeverity,
  severityRank,
  worstSeverity,
} from "@/lib/alerts";

import { anomaly, sample } from "./support";

const NOW = Date.parse("2026-12-04T10:00:30.000Z");
const hot = (temperature: number) =>
  sample("machine-01", 1, "2026-12-04T10:00:30.000Z", { temperature });

describe("severity", () => {
  it("orders warning < high < critical", () => {
    expect(["critical", "warning", "high"].map((s) => severityRank(s as "warning")).sort()).toEqual(
      [0, 1, 2],
    );
    expect(worstSeverity(["warning", "critical", "high"])).toBe("critical");
    expect(worstSeverity([])).toBeUndefined();
  });
});

describe("activeExcursions", () => {
  const warning = anomaly({
    severity: "warning",
    threshold: 75,
    value: 76,
    timestamp: "2026-12-04T10:00:10.000Z",
  });
  const critical = anomaly({
    severity: "critical",
    threshold: 85,
    value: 90,
    timestamp: "2026-12-04T10:00:20.000Z",
  });
  const events = [critical, warning]; // newest first

  it("is empty without a sample or without events", () => {
    expect(activeExcursions("machine-01", undefined, events, NOW)).toEqual({});
    expect(activeExcursions("machine-01", hot(95), [], NOW)).toEqual({});
  });

  it("reports the worst limit the latest value still violates", () => {
    expect(activeExcursions("machine-01", hot(90), events, NOW)).toEqual({
      temperature: "critical",
    });
  });

  it("drops back to warning when the value falls below the critical limit but not the warning limit", () => {
    expect(activeExcursions("machine-01", hot(80), events, NOW)).toEqual({
      temperature: "warning",
    });
  });

  it("is clear once the value is back inside every limit", () => {
    expect(activeExcursions("machine-01", hot(70), events, NOW)).toEqual({});
  });

  it("treats a value exactly on a limit as inside it, like the gateway does", () => {
    expect(activeExcursions("machine-01", hot(75), events, NOW)).toEqual({});
  });

  it("handles low limits", () => {
    const low = anomaly({
      severity: "high",
      kind: "threshold_low",
      metric: "pressure",
      unit: "bar",
      threshold: 3.5,
      value: 3.2,
    });
    const reading = (pressure: number) =>
      sample("machine-01", 1, "2026-12-04T10:00:30.000Z", { pressure });
    expect(activeExcursions("machine-01", reading(3.2), [low], NOW)).toEqual({ pressure: "high" });
    expect(activeExcursions("machine-01", reading(4.5), [low], NOW)).toEqual({});
  });

  it("ignores other machines", () => {
    expect(activeExcursions("legacy-press-02", hot(95), events, NOW)).toEqual({});
  });

  it("counts a statistical outlier for a short while only", () => {
    const outlier = anomaly({
      severity: "high",
      kind: "statistical_outlier",
      z_score: 5,
      timestamp: new Date(NOW - 5_000).toISOString(),
    });
    delete (outlier as { threshold?: number }).threshold;
    expect(activeExcursions("machine-01", hot(70), [outlier], NOW)).toEqual({
      temperature: "high",
    });
    expect(activeExcursions("machine-01", hot(70), [outlier], NOW + OUTLIER_ACTIVE_MS + 1)).toEqual(
      {},
    );
  });

  it("ignores machine-level events that name no metric", () => {
    const loss = anomaly({ severity: "critical", kind: "communication_loss" });
    delete (loss as { metric?: string }).metric;
    expect(activeExcursions("machine-01", hot(95), [loss], NOW)).toEqual({});
  });

  it("gives a machine the worst severity of its metrics", () => {
    expect(machineSeverity({ temperature: "warning", pressure: "critical" })).toBe("critical");
    expect(machineSeverity({})).toBeUndefined();
  });
});

describe("wording", () => {
  it("describes a threshold event with the limit and unit", () => {
    expect(describeReading(anomaly({ severity: "critical" }))).toBe(
      "Temperature 90.0 °C, limit 85.0 °C",
    );
  });
  it("describes an outlier with its distance from the baseline", () => {
    const outlier = anomaly({ severity: "high", kind: "statistical_outlier", z_score: -4.26 });
    delete (outlier as { threshold?: number }).threshold;
    expect(describeReading(outlier)).toContain("4.3 standard deviations");
  });
  it("has nothing to say about a machine-level event", () => {
    const loss = anomaly({ severity: "critical", kind: "communication_loss" });
    delete (loss as { metric?: string }).metric;
    expect(describeReading(loss)).toBeUndefined();
    expect(kindLabel("communication_loss")).toBe("Communication lost");
  });
});
