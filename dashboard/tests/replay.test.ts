import { describe, expect, it } from "vitest";

import {
  PRESET_LABEL,
  adjacentEvent,
  advance,
  clusterFlags,
  flagsFor,
  startPosition,
  clamp,
  countUpTo,
  downsample,
  eventsUpTo,
  formatRemaining,
  percentOf,
  rangeFor,
  sampleAt,
  sampleInterval,
  toApiTime,
  type Point,
  type RangePreset,
} from "@/lib/replay";

import { anomaly, sample } from "./support";

const T0 = Date.parse("2026-12-04T10:00:00.000Z");
const iso = (seconds: number): string => new Date(T0 + seconds * 1000).toISOString();
const at = (seconds: number): number => T0 + seconds * 1000;
const series = (seconds: number[]) => seconds.map((s, i) => sample("machine-01", i, iso(s)));

describe("sampleAt", () => {
  const samples = series([0, 1, 2, 5, 6]);
  it("returns the newest sample at or before the position", () => {
    expect(sampleAt(samples, at(0))?.sequence).toBe(0);
    expect(sampleAt(samples, at(1.9))?.sequence).toBe(1);
    expect(sampleAt(samples, at(2))?.sequence).toBe(2);
    expect(sampleAt(samples, at(4))?.sequence).toBe(2); // a gap: the machine's last known state
    expect(sampleAt(samples, at(99))?.sequence).toBe(4);
  });
  it("has no state before the first sample, and none without samples", () => {
    expect(sampleAt(samples, at(-1))).toBeUndefined();
    expect(sampleAt([], at(0))).toBeUndefined();
  });
  it("never moves backwards as the position moves forward", () => {
    let previous = -1;
    for (let t = -1; t <= 8; t += 0.25) {
      const found = sampleAt(samples, at(t))?.sequence ?? -1;
      expect(found).toBeGreaterThanOrEqual(previous);
      previous = found;
    }
  });
  it("agrees with a linear search on random data", () => {
    let seed = 11;
    const next = () => (seed = (seed * 48271) % 2147483647) / 2147483647;
    for (let round = 0; round < 50; round += 1) {
      let t = 0;
      const times = Array.from({ length: 1 + Math.floor(next() * 40) }, () => (t += next() * 3));
      const data = series(times);
      const probe = next() * (t + 2) - 1;
      const expected = [...data].reverse().find((s) => Date.parse(s.timestamp) <= at(probe));
      expect(sampleAt(data, at(probe))).toBe(expected);
      expect(countUpTo(data, at(probe))).toBe(
        data.filter((s) => Date.parse(s.timestamp) <= at(probe)).length,
      );
    }
  });
});

describe("eventsUpTo", () => {
  it("lists what had happened by the position, newest first, whatever the input order", () => {
    const events = [
      anomaly({ severity: "warning", timestamp: iso(5) }),
      anomaly({ severity: "critical", timestamp: iso(20) }),
      anomaly({ severity: "high", timestamp: iso(10) }),
    ];
    expect(eventsUpTo(events, at(12)).map((e) => e.severity)).toEqual(["high", "warning"]);
    expect(eventsUpTo(events, at(1))).toEqual([]);
    expect(eventsUpTo(events, at(20)).map((e) => e.severity)).toEqual([
      "critical",
      "high",
      "warning",
    ]);
  });
});

describe("advance", () => {
  it("moves by wall time times speed", () => {
    expect(advance(at(0), 100, 1, at(60))).toEqual({ position: at(0) + 100, finished: false });
    expect(advance(at(0), 100, 10, at(60))).toEqual({ position: at(0) + 1000, finished: false });
  });
  it("stops exactly at the end and says it finished", () => {
    expect(advance(at(59.95), 100, 1, at(60))).toEqual({ position: at(60), finished: true });
    expect(advance(at(60), 100, 30, at(60))).toEqual({ position: at(60), finished: true });
  });
});

describe("small helpers", () => {
  it("clamps", () => {
    expect([clamp(5, 0, 3), clamp(-1, 0, 3), clamp(2, 0, 3)]).toEqual([3, 0, 2]);
  });
  it("maps a time to a percentage of the range, safely", () => {
    expect(percentOf(at(15), at(0), at(60))).toBe(25);
    expect(percentOf(at(-5), at(0), at(60))).toBe(0);
    expect(percentOf(at(99), at(0), at(60))).toBe(100);
    expect(percentOf(at(1), at(5), at(5))).toBe(0);
  });
  it("finds the usual gap between samples, ignoring a single long gap", () => {
    expect(sampleInterval(series([0, 1, 2, 3, 60, 61]))).toBe(1000);
    expect(sampleInterval(series([0]))).toBe(1000);
    expect(sampleInterval([])).toBe(1000);
  });
  it("formats the time left", () => {
    expect(formatRemaining(at(0), at(42))).toBe("0:42 left");
    expect(formatRemaining(at(0), at(125))).toBe("2:05 left");
    expect(formatRemaining(at(10), at(5))).toBe("0:00 left");
  });
  it("writes the UTC time the API requires", () => {
    expect(toApiTime(Date.parse("2026-12-04T10:30:00.250Z"))).toBe("2026-12-04T10:30:00.250Z");
  });
});

describe("rangeFor", () => {
  const now = at(10_000);
  it.each([
    ["5m", 5],
    ["15m", 15],
    ["1h", 60],
    ["6h", 360],
  ] as [RangePreset, number][])("covers the last part of time for %s", (preset, minutes) => {
    expect(rangeFor(preset, now, undefined)).toEqual({ from: now - minutes * 60_000, to: now });
  });
  it("centres on the last event, with the build-up before it", () => {
    const event = at(9000);
    expect(rangeFor("event", now, event)).toEqual({ from: event - 180_000, to: event + 60_000 });
  });
  it("never reaches into the future, and falls back without an event", () => {
    expect(rangeFor("event", now, now - 1000).to).toBe(now);
    expect(rangeFor("event", now, undefined)).toEqual(rangeFor("15m", now, undefined));
  });
  it("has a label for every preset", () => {
    expect(Object.keys(PRESET_LABEL).sort()).toEqual(["15m", "1h", "5m", "6h", "event"]);
  });
});

describe("downsample", () => {
  const wave = (n: number): Point[] =>
    Array.from({ length: n }, (_, i) => ({ t: i, v: Math.sin(i / 7) * 10 }));

  it("returns short series unchanged", () => {
    expect(downsample(wave(50), 200)).toEqual(wave(50));
  });
  it("stays near the limit and keeps time order, first and last point", () => {
    const input = wave(21_600);
    const output = downsample(input, 1200);
    expect(output.length).toBeLessThanOrEqual(1200);
    expect(output.length).toBeGreaterThan(900);
    expect(output[0]).toEqual(input[0]);
    expect(output.at(-1)).toEqual(input.at(-1));
    for (let i = 1; i < output.length; i += 1) {
      expect((output[i] as Point).t).toBeGreaterThanOrEqual((output[i - 1] as Point).t);
    }
  });
  it("never loses the highest or the lowest value (a spike must stay visible)", () => {
    const input = wave(10_000);
    input[4321] = { t: 4321, v: 500 };
    input[7777] = { t: 7777, v: -400 };
    const values = downsample(input, 300).map((p) => p.v);
    expect(Math.max(...values)).toBe(500);
    expect(Math.min(...values)).toBe(-400);
  });
});

describe("flagsFor and startPosition", () => {
  const events = [
    anomaly({ severity: "high", timestamp: iso(30) }),
    anomaly({ severity: "critical", timestamp: iso(90) }),
    anomaly({ severity: "warning", timestamp: iso(500) }),
  ];
  const range = { from: at(0), to: at(100) };

  it("positions flags in time order and leaves out events outside the range", () => {
    const flags = flagsFor(events, range.from, range.to);
    expect(flags.map((flag) => flag.severity)).toEqual(["high", "critical"]);
    expect(flags.map((flag) => flag.percent)).toEqual([30, 90]);
  });

  it("starts three minutes before the newest event, never before the range", () => {
    expect(startPosition(range, events)).toBe(range.from);
    const wide = { from: at(0), to: at(1000) };
    expect(startPosition(wide, events)).toBe(at(500) - 180_000);
  });

  it("starts at the beginning of a range without events", () => {
    expect(startPosition(range, [])).toBe(range.from);
  });
});

describe("adjacentEvent", () => {
  const events = [
    anomaly({ severity: "high", timestamp: iso(10) }),
    anomaly({ severity: "high", timestamp: iso(20) }),
  ];
  it("finds the closest event on each side and nothing past the ends", () => {
    expect(adjacentEvent(events, at(15), -1)).toBe(at(10));
    expect(adjacentEvent(events, at(15), 1)).toBe(at(20));
    expect(adjacentEvent(events, at(10), -1)).toBeUndefined();
    expect(adjacentEvent(events, at(20), 1)).toBeUndefined();
  });
});

describe("clusterFlags", () => {
  const flag = (id: string, percent: number, severity: "warning" | "high" | "critical") => ({
    id,
    t: percent,
    percent,
    severity,
    label: id,
  });

  it("merges close flags, keeps the worst severity and the first position", () => {
    const clusters = clusterFlags(
      [
        flag("a", 10, "high"),
        flag("b", 10.5, "critical"),
        flag("c", 11, "warning"),
        flag("d", 60, "high"),
      ],
      3,
    );
    expect(clusters.map((c) => [c.id, c.count, c.severity])).toEqual([
      ["a", 3, "critical"],
      ["d", 1, "high"],
    ]);
  });

  it("keeps flags that are far enough apart", () => {
    expect(clusterFlags([flag("a", 10, "high"), flag("b", 20, "high")], 3)).toHaveLength(2);
    expect(clusterFlags([], 3)).toEqual([]);
  });
});
