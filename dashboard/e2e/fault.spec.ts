import { expect, test } from "@playwright/test";
import { clearFault, collectConsoleErrors, injectFault } from "./support";

const MACHINE = "machine-01";

test.afterEach(async ({ request }) => {
  await clearFault(request, MACHINE);
});

test("fault: incident with diagnosis appears and can be replayed", async ({ page, request }) => {
  const errors = collectConsoleErrors(page);
  await page.goto("/");
  await expect(page.locator(`[data-machine='${MACHINE}']`)).toBeVisible();

  await injectFault(request, MACHINE, "overheating");

  const incident = page.locator(`[data-incident='${MACHINE}']`);
  await expect(incident).toBeVisible();
  await expect(incident).toContainText("Likely cause");
  await expect(page.locator(`[data-machine='${MACHINE}']`)).not.toHaveAttribute(
    "data-severity",
    "normal",
  );
  await expect(page.locator("[data-event]").first()).toBeVisible();

  // From the incident into the replay of what led to it.
  await incident.getByRole("link", { name: "Replay what led to it" }).click();
  await expect(page).toHaveURL(/\/replay$/);
  const flag = page.getByRole("button", { name: /^Jump to/ }).first();
  await expect(flag).toBeVisible();

  // A click on a flag jumps to that event, whatever position playback started at.
  const clock = page.locator("[data-replay-clock]");
  const label = (await flag.getAttribute("aria-label")) ?? "";
  const time = /at (\d{2}:\d{2}:\d{2} UTC)/.exec(label)?.[1];
  expect(time, `no time in "${label}"`).toBeDefined();
  await flag.click();
  await expect(clock).toContainText(time ?? "");
  await expect(page.locator("[data-event]").first()).toBeVisible();

  // Step to the next event when there is one, then let playback run.
  const next = page.getByRole("button", { name: "Next event" });
  if (await next.isEnabled()) {
    const stepped = await clock.textContent();
    await next.click();
    await expect(clock).not.toHaveText(stepped ?? "");
  }
  // Play from the start of the range: a fault seconds old sits at the very end of it, where
  // playback would finish before "Pause" could be pressed.
  await page.getByRole("slider").first().press("Home");
  await page.getByRole("radio", { name: "1×" }).click();
  const paused = await clock.textContent();
  await page.getByRole("button", { name: /^(Play|Replay)$/ }).click();
  await expect(clock).not.toHaveText(paused ?? "");
  await page.getByRole("button", { name: "Pause" }).click();

  expect(errors).toEqual([]);
});
