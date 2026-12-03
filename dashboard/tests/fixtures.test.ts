/** Every response the real backend produced must be accepted, and a broken one must be refused. */
import { describe, expect, it } from "vitest";
import { z } from "zod";

import {
  AnomaliesResponse,
  ErrorResponse,
  LatestResponse,
  MachinesResponse,
  SimulatorMachine,
  SimulatorMachinesResponse,
  StatusResponse,
  TelemetryHistoryResponse,
  WsFrame,
} from "@/lib/schemas";

import { fixture } from "./support";

const CASES: [string, z.ZodType][] = [
  ["machines", MachinesResponse],
  ["latest", LatestResponse],
  ["anomalies", AnomaliesResponse],
  ["status-unknown", StatusResponse],
  ["status-online", StatusResponse],
  ["history-page", TelemetryHistoryResponse],
  ["history-last-page", TelemetryHistoryResponse],
  ["simulator-machines", SimulatorMachinesResponse],
  ["simulator-fault", SimulatorMachine],
  ["error-invalid-request", ErrorResponse],
  ["error-invalid-timestamp", ErrorResponse],
  ["error-unknown-machine", ErrorResponse],
];

describe("responses of the real backend", () => {
  it.each(CASES)("%s is accepted by its schema", (name, schema) => {
    const result = schema.safeParse(fixture(name));
    expect(result.error?.issues).toBeUndefined();
    expect(result.success).toBe(true);
  });

  it("every WebSocket frame is accepted, in the order the backend sends them", () => {
    const frames = z.array(WsFrame).parse(fixture("ws-frames"));
    expect(frames.map((frame) => frame.type)).toEqual([
      "telemetry",
      "telemetry",
      "status",
      "anomaly",
    ]);
  });

  it("a history page that is not the last carries a cursor, the last one carries null", () => {
    expect(TelemetryHistoryResponse.parse(fixture("history-page")).next_cursor).toEqual(
      expect.any(String),
    );
    expect(TelemetryHistoryResponse.parse(fixture("history-last-page")).next_cursor).toBeNull();
  });

  it("omits absent optional fields instead of sending null", () => {
    const text = JSON.stringify([
      fixture("latest"),
      fixture("anomalies"),
      fixture("status-online"),
    ]);
    expect(text).not.toContain(":null");
  });
});

describe("a payload that breaks the contract", () => {
  const cases: [string, (document: Record<string, unknown>) => void][] = [
    ["an unknown field", (d) => (d["surprise"] = 1)],
    ["a wrong schema version", (d) => (d["schema_version"] = "2.0")],
    ["a missing list", (d) => delete d["items"]],
  ];
  it.each(cases)("is refused: %s", (_label, mutate) => {
    const broken = structuredClone(fixture("latest")) as Record<string, unknown>;
    mutate(broken);
    expect(LatestResponse.safeParse(broken).success).toBe(false);
  });

  it("a reading with the wrong unit is refused", () => {
    const broken = structuredClone(fixture("latest")) as {
      items: { metrics: { temperature: { unit: string } } }[];
    };
    const first = broken.items[0];
    expect(first).toBeDefined();
    if (first) first.metrics.temperature.unit = "fahrenheit";
    expect(LatestResponse.safeParse(broken).success).toBe(false);
  });

  it("a WebSocket frame of an unknown type is refused", () => {
    expect(WsFrame.safeParse({ schema_version: "1.0", type: "weather", data: {} }).success).toBe(
      false,
    );
  });
});
