import { expect, test } from "@playwright/test";
import { chainNode, collectConsoleErrors } from "./support";

test("normal operation: both machines are live and every link is healthy", async ({ page }) => {
  const errors = collectConsoleErrors(page);
  await page.goto("/");

  await expect(page.locator("[data-machine='machine-01']")).toBeVisible();
  await expect(page.locator("[data-machine='legacy-press-02']")).toBeVisible();
  await expect(page.locator("[data-machine='machine-01']")).toContainText("Connected");

  for (const id of ["machines", "gateway", "broker", "backend"] as const) {
    await expect(chainNode(page, id)).toHaveAttribute("data-tone", "ok");
  }
  await expect(chainNode(page, "broker")).toContainText("Delivering");
  await expect(page.locator("[data-notice]")).toHaveCount(0);

  // The first value must be a real number, not a placeholder.
  await expect(
    page.locator("[data-machine='machine-01'] [data-metric='temperature']"),
  ).toContainText(/\d+\.\d/);

  expect(errors).toEqual([]);
});

test("replay page loads stored history", async ({ page }) => {
  const errors = collectConsoleErrors(page);
  await page.goto("/replay");
  await expect(page.getByRole("heading", { name: "Replay" })).toBeVisible();
  await expect(page.locator("[data-replay-clock]")).toBeVisible();
  await expect(page.getByRole("slider", { name: "Replay position" })).toBeVisible();
  expect(errors).toEqual([]);
});
