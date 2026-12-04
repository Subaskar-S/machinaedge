import { defineConfig, devices } from "@playwright/test";

/**
 * End-to-end scenarios against a RUNNING stack (`docker compose up -d --build`), nothing mocked.
 *   E2E_BASE_URL   dashboard, default http://localhost:3000
 *   E2E_API_URL    backend, default http://localhost:8000
 *   E2E_CHANNEL    browser channel, e.g. "chrome" to use an installed Chrome; unset uses the
 *                  Chromium that `pnpm exec playwright install chromium` downloads
 *   E2E_INSECURE=1 accepts the local certificate of the Caddy profile (https://localhost:8443)
 *   E2E_DOCKER=1   lets the broker outage scenario stop and start Mosquitto with `docker compose`
 */
const channel = process.env["E2E_CHANNEL"];

export default defineConfig({
  testDir: "./e2e",
  // The scenarios share one stack and change its state (a fault, a stopped broker): run in order.
  fullyParallel: false,
  workers: 1,
  retries: 0,
  timeout: 120_000,
  expect: { timeout: 45_000 },
  reporter: [["list"]],
  outputDir: "./test-results",
  use: {
    baseURL: process.env["E2E_BASE_URL"] ?? "http://localhost:3000",
    ignoreHTTPSErrors: process.env["E2E_INSECURE"] === "1",
    trace: "retain-on-failure",
    screenshot: "only-on-failure",
    viewport: { width: 1440, height: 900 },
  },
  projects: [
    {
      name: "desktop",
      use: { ...devices["Desktop Chrome"], ...(channel ? { channel } : {}) },
    },
  ],
});
