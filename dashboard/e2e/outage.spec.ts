import { expect, test } from "@playwright/test";
import { broker, chainNode, collectConsoleErrors } from "./support";

test.skip(process.env["E2E_DOCKER"] !== "1", "needs E2E_DOCKER=1 and the Compose stack");

test.afterAll(() => {
  broker("start"); // never leave the stack without its broker
});

test("broker outage: the gateway keeps storing and nothing is lost", async ({ page }) => {
  const errors = collectConsoleErrors(page);
  await page.goto("/");
  await expect(chainNode(page, "broker")).toContainText("Delivering");

  broker("stop");

  // Only the broker is out: it is blamed, the gateway and machines are not.
  await expect(chainNode(page, "broker")).toContainText("Unreachable");
  await expect(chainNode(page, "gateway")).toContainText("Storing locally");
  await expect(chainNode(page, "machines")).toContainText("Samples arriving");
  const notice = page.locator("[data-notice='offline-first']");
  await expect(notice).toContainText("Running offline");
  await expect(notice).toContainText(/\d+ records stored safely/);
  await expect(page.getByText("Gateway not reporting")).toHaveCount(0);

  broker("start");

  // The backlog drains and the chain returns to normal.
  await expect(chainNode(page, "broker")).toContainText("Delivering");
  await expect(page.locator("[data-notice]")).toHaveCount(0);
  await expect(page.locator("[data-backlog]")).toHaveCount(0);

  expect(errors).toEqual([]);
});
