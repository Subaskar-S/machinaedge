import { execFileSync } from "node:child_process";
import { resolve } from "node:path";
import { expect, type APIRequestContext, type Page } from "@playwright/test";

export const API = process.env["E2E_API_URL"] ?? "http://localhost:8000";
const REPO_ROOT = resolve(import.meta.dirname, "..", "..");

/** The demo fault buttons call the backend; the scenarios do the same. */
export async function injectFault(
  request: APIRequestContext,
  machineId: string,
  fault: string,
): Promise<void> {
  const response = await request.post(`${API}/api/simulator/fault`, {
    data: { machine_id: machineId, fault },
  });
  expect(response.ok(), await response.text()).toBe(true);
}

export async function clearFault(request: APIRequestContext, machineId: string): Promise<void> {
  await request.delete(`${API}/api/simulator/fault`, { params: { machine_id: machineId } });
}

export const chainNode = (page: Page, id: "machines" | "gateway" | "broker" | "backend") =>
  page.locator(`[data-node='${id}']`);

/** Stops or starts the broker through Docker Compose. Only runs when E2E_DOCKER=1. */
export function broker(action: "stop" | "start"): void {
  execFileSync("docker", ["compose", action, "mosquitto"], {
    cwd: REPO_ROOT,
    stdio: "pipe",
    env: process.env,
  });
}

/** Fails on console errors, which the scenarios must never produce. */
export function collectConsoleErrors(page: Page): string[] {
  const errors: string[] = [];
  page.on("console", (message) => {
    if (message.type() === "error") errors.push(message.text());
  });
  page.on("pageerror", (error) => errors.push(error.message));
  return errors;
}
