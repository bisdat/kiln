// Updates from Crucible packs for mods with no source of their own (docs/kiln/launcher/crucible.md, "Update checks from
// Crucible packs"; browser mock: src/api/mockUpdates.ts `crucible(id, offer)`). Big Stacks (no source) gets an offer from
// the pack "Ember run" by Emberfox: its notice opens a dialog with the pack, the creator and the credit; Install is the
// one action, a version with other authors needs a second yes, and the profile changes only on "Use <version>".
import { expect, test, type Page } from "@playwright/test";

async function desktop(page: Page) {
  await page.goto("/#/");
  await page.locator(".k-splash").waitFor({ state: "detached" });
}
const mock = (page: Page, fn: string, ...args: unknown[]) =>
  page.evaluate(([f, a]) => (window as unknown as { __kilnUpdatesMock: Record<string, (...x: unknown[]) => unknown> }).__kilnUpdatesMock[f as string](...(a as unknown[])), [fn, args] as const);
const list = (page: Page) => page.locator(".k-hero").getByRole("list", { name: "Mods" });
const row = (page: Page, name: string) => list(page).getByRole("listitem").filter({ has: page.getByText(name, { exact: true }) });

for (const otherAuthors of [false, true]) {
  test(`a Crucible pack's newer version: where it comes from, then Install${otherAuthors ? " (other authors: a second yes)" : ""}`, async ({ page }) => {
    await desktop(page);
    await expect(row(page, "New Items")).toContainText("Update 1.1.0", { timeout: 10_000 });
    await mock(page, "crucible", "big-stacks", { version: "0.4.0", otherAuthors });
    // remembered nothing yet: an offline read shows no notice; "Check for updates" finds it
    await expect(row(page, "Big Stacks")).not.toContainText(/update/i);
    await page.getByRole("button", { name: /^(Check for updates|Checking…)$/ }).click();
    const badge = row(page, "Big Stacks").getByRole("button", { name: /Update 0\.4\.0 for Big Stacks/ });
    await expect(badge).toBeVisible();
    await expect(badge).toHaveAttribute("title", /Crucible pack Ember run by Emberfox/);

    await badge.click();
    const dialog = page.getByRole("dialog", { name: "Update Big Stacks from a Crucible pack" });
    await expect(dialog).toBeVisible();
    await expect(dialog).toContainText("Ember run");
    await expect(dialog).toContainText("Emberfox");
    await expect(dialog).toContainText("someone else's pack");
    await expect(dialog.getByRole("button", { name: "Where the mod comes from" })).toBeVisible();
    expect(await mock(page, "crucibleInstalls")).toEqual([]);

    await dialog.getByRole("button", { name: "Install 0.4.0" }).click();
    if (otherAuthors) {
      await expect(dialog).toContainText("Other authors");
      await expect(dialog).toContainText("mallory");
      await dialog.getByRole("button", { name: "Install anyway" }).click();
    }
    await expect(dialog).toContainText("Big Stacks 0.4.0 is in your Library");
    const installs = await mock(page, "crucibleInstalls") as { acceptAuthors?: boolean; versionId: string }[];
    expect(installs.map((r) => !!r.acceptAuthors)).toEqual(otherAuthors ? [false, true] : [false]);
    expect(installs.every((r) => r.versionId === "pv_ember2")).toBe(true);
    // the profile keeps 0.3.1 until "Use 0.4.0"
    await dialog.getByRole("button", { name: "Use 0.4.0" }).click();
    await expect(dialog).toBeHidden();
  });
}
