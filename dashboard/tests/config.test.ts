import { describe, expect, it } from "vitest";

import { apiBaseUrl, websocketUrl } from "@/lib/config";

describe("config", () => {
  it("defaults to a local backend", () => {
    expect(apiBaseUrl({})).toBe("http://localhost:8000");
    expect(websocketUrl({})).toBe("ws://localhost:8000/ws/telemetry");
  });
  it("derives the WebSocket URL from the API URL, secure for https", () => {
    expect(websocketUrl({ NEXT_PUBLIC_API_BASE_URL: "https://demo.example/" })).toBe(
      "wss://demo.example/ws/telemetry",
    );
  });
  it("prefers an explicit WebSocket URL", () => {
    expect(
      websocketUrl({ NEXT_PUBLIC_WS_URL: "ws://x/y", NEXT_PUBLIC_API_BASE_URL: "http://z" }),
    ).toBe("ws://x/y");
  });
});

describe("build-time values", () => {
  it("reach the bundle: the source names each NEXT_PUBLIC variable in full", async () => {
    // A regression guard: `process.env[...]` lookups are not inlined by Next.js in the browser.
    const { readFileSync } = await import("node:fs");
    const source = readFileSync(`${process.cwd()}/src/lib/config.ts`, "utf-8");
    expect(source).toContain("process.env.NEXT_PUBLIC_API_BASE_URL");
    expect(source).toContain("process.env.NEXT_PUBLIC_WS_URL");
  });
});
