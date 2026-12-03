import { describe, expect, it } from "vitest";

import { formatAge, formatClock, formatClockMs, titleCase } from "@/lib/format";
import { formatValue, metricInfo } from "@/lib/metrics";

const NOW = Date.parse("2026-12-04T10:00:00.000Z");

describe("format", () => {
  it("shows UTC time, whatever the machine's time zone", () => {
    expect(formatClock("2026-12-04T10:30:05.250Z")).toBe("10:30:05 UTC");
    expect(formatClockMs("2026-12-04T10:30:05.250Z")).toBe("10:30:05.250");
  });
  it.each([
    [0, "just now"],
    [4, "4 s ago"],
    [89, "89 s ago"],
    [120, "2 min ago"],
    [7200, "2 h ago"],
  ])("ages %i s as %s", (seconds, text) => {
    expect(formatAge(new Date(NOW - seconds * 1000).toISOString(), NOW)).toBe(text);
  });
  it("never shows a negative age for a clock that runs ahead", () => {
    expect(formatAge(new Date(NOW + 5000).toISOString(), NOW)).toBe("just now");
  });
  it("makes machine ids readable", () => {
    expect(titleCase("legacy-press-02")).toBe("Legacy Press 02");
  });
  it("formats values with the precision of the metric", () => {
    expect(formatValue("temperature", 65.234)).toBe("65.2");
    expect(formatValue("motor_speed", 1449.6)).toBe("1450");
    expect(metricInfo("vibration").unit).toBe("mm/s");
    expect(metricInfo("unknown_metric").unit).toBe("");
  });
});
