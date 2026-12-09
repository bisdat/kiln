import { expect, test, type Page } from "@playwright/test";

type MockApi = {
  addLibraryMod: (kind: string, m: Record<string, unknown>) => { kind: string; id: string; version: string; hash: string };
  profileMod: (profileId: string, ref: unknown, enabled?: boolean) => void;
  opened: () => string[];
};

async function openSeededPlay(page: Page, query = "") {
  await page.goto(`/${query}#/about`);
  await page.locator(".k-splash").waitFor({ state: "detached" });
  await page.waitForFunction(() => !!(window as unknown as { __kilnMock?: MockApi }).__kilnMock);
  await page.evaluate(() => {
    const m = (window as unknown as { __kilnMock: MockApi }).__kilnMock;
    const betterTorch = m.addLibraryMod("kiln", {
      id: "better-torch",
      name: "Better Torch",
      version: "1.4.0",
      side: "both",
      authors: ["Pawz", "Rowan"],
      description: "Warmer torchlight with custom radius.\nKeeps dark caves readable.",
      url: "https://example.org/better-torch",
      license: "MIT",
      updates: { provider: "github", repository: "pawz-mods/better-torch" },
      changelog: [{ version: "1.4.0", date: "2026-12-03", notes: ["Added dimmer preset"] }],
    });
    m.profileMod("ember-run", betterTorch, true);

    const quietMod = m.addLibraryMod("kiln", {
      id: "quiet-mod",
      name: "Quiet Mod",
      version: "0.2.0",
      side: "client",
      url: "javascript:alert(1)",
      updates: { provider: "nexus", gameId: 5811, modId: 777 },
    });
    m.profileMod("ember-run", quietMod, false);

    const longWordMod = m.addLibraryMod("kiln", {
      id: "long-unbroken-mod-id-for-layout-overflow-verification-1234567890",
      name: "LongUnbrokenModTitleWithoutSpacesToVerifyPanelWrappingBehaviour",
      version: "3.0.0",
      side: "both",
      authors: ["AuthorWithVeryLongUnbrokenHandleForWrappingVerification123456"],
      description: "LongUnbrokenDescriptionToken_" + "x".repeat(160),
      url: "https://long-subdomain-for-wrapping-verification.example.org/" + "segment/".repeat(8),
      license: "MIT-OR-APACHE-2.0-VERY-LONG-UNBROKEN-IDENTIFIER",
      updates: { provider: "github", repository: "pawz-mods/long-unbroken-mod" },
      changelog: [{
        version: "3.0.0",
        date: "2026-12-09",
        notes: ["https://example.org/changelog/very/long/unbroken/path/" + "a".repeat(140)],
      }],
    });
    m.profileMod("ember-run", longWordMod, true);
  });
  await page.evaluate(() => {
    location.hash = "#/";
  });
  await expect(list(page)).toBeVisible();
}

const list = (page: Page) => page.locator(".k-hero").getByRole("list", { name: "Mods" });
const row = (page: Page, name: string) =>
  list(page).getByRole("listitem").filter({ has: page.locator(".k-mod-name", { hasText: name }) });
const opened = (page: Page) =>
  page.evaluate(() => (window as unknown as { __kilnMock: MockApi }).__kilnMock.opened());

test("clicking mods opens, switches, opens safe links, blocks unsafe schemes, and dismisses cleanly", async ({ page }) => {
  await page.setViewportSize({ width: 1280, height: 800 });
  await openSeededPlay(page);

  const torchRow = row(page, "Better Torch");
  const torchSwitch = torchRow.getByRole("switch");
  await expect(torchSwitch).toHaveAttribute("aria-checked", "true");

  // Open details by clicking the mod title button; toggle state must stay untouched
  await torchRow.locator(".k-mod-name").click();
  await expect(torchSwitch).toHaveAttribute("aria-checked", "true");

  const details = page.getByTestId("mod-details");
  await expect(details).toBeVisible();
  await expect(details).toContainText("Better Torch");
  await expect(details).toContainText("1.4.0");
  await expect(details.getByTestId("mod-details-authors")).toHaveText("Pawz, Rowan");
  await expect(details.getByTestId("mod-details-id")).toHaveText("better-torch");
  await expect(details.getByTestId("mod-details-description")).toContainText("Warmer torchlight with custom radius.");

  // Homepage and GitHub releases open safely via appOpenUrl
  await details.getByTestId("mod-details-homepage").click();
  await details.getByTestId("mod-details-releases").click();
  await expect.poll(() => opened(page)).toEqual([
    "https://example.org/better-torch",
    "https://github.com/pawz-mods/better-torch/releases",
  ]);

  // Expand changelog
  const changelog = details.getByTestId("mod-details-changelog");
  await changelog.locator("summary").click();
  await expect(changelog).toContainText("Added dimmer preset");

  // Steam Deck 1280x800 layout keeps the list usable and un-squashed
  const listBox = (await list(page).boundingBox())!;
  expect(listBox.height).toBeGreaterThanOrEqual(132);
  const rowBox = (await torchRow.boundingBox())!;
  expect(rowBox.width).toBeGreaterThanOrEqual(400);

  // Switch to a second mod that has no description and an unsafe javascript: url
  const quietRow = row(page, "Quiet Mod");
  await quietRow.locator(".k-mod-name").click();
  await expect(details).toContainText("Quiet Mod");
  await expect(details.getByTestId("mod-details-empty")).toHaveText("No description provided by this mod.");
  await expect(details.getByTestId("mod-details-homepage")).toHaveCount(0);

  // Escape inside details closes and returns focus to Quiet Mod's row button
  await details.getByTestId("mod-details-close").focus();
  await page.keyboard.press("Escape");
  await expect(details).toHaveCount(0);
  await expect(quietRow.locator(".k-mod-name")).toBeFocused();

  // More menu Details item opens it again, focuses close button, and Close dismisses it
  await row(page, "Better Torch").getByRole("button", { name: "More for Better Torch" }).click();
  await page.getByRole("menuitem", { name: "Details", exact: true }).click();
  await expect(details).toBeVisible();
  await expect(details.getByTestId("mod-details-close")).toBeFocused();
  // Re-clicking the already-inspected mod name toggles details closed cleanly
  await torchRow.locator(".k-mod-name").click();
  await expect(details).toHaveCount(0);
  await expect(torchRow.locator(".k-mod-name")).toHaveAttribute("aria-expanded", "false");

  // Re-open and close via button
  await torchRow.locator(".k-mod-name").click();
  await expect(details).toBeVisible();
  await expect(torchRow.locator(".k-mod-name")).toHaveAttribute("aria-expanded", "true");
  await details.getByTestId("mod-details-close").click();
  await expect(details).toHaveCount(0);
});

test("multi-select, filtering, mod removal, and profile switch interact cleanly with details", async ({ page }) => {
  await page.setViewportSize({ width: 1280, height: 800 });
  await openSeededPlay(page);

  const details = page.getByTestId("mod-details");
  const torchRow = row(page, "Better Torch");
  const quietRow = row(page, "Quiet Mod");

  // Selecting via checkbox and Shift+click must not hijack or open details
  await torchRow.getByRole("checkbox", { name: "Select Better Torch" }).click();
  await quietRow.getByRole("checkbox", { name: "Select Quiet Mod" }).click({ modifiers: ["Shift"] });
  await expect(details).toHaveCount(0);
  await expect(page.getByRole("toolbar", { name: "Selected mods" })).toBeVisible();

  // Clicking row background opens details without clearing selection
  await torchRow.locator(".k-mod-ver").click();
  await expect(details).toBeVisible();
  await expect(details).toContainText("Better Torch");
  await expect(page.getByRole("toolbar", { name: "Selected mods" })).toBeVisible();

  // Clicking non-button area inside More menu must not switch inspected mod
  await quietRow.getByRole("button", { name: "More for Quiet Mod" }).click();
  await page.getByRole("menu").click({ position: { x: 4, y: 4 }, force: true });
  await expect(details).toContainText("Better Torch");
  await page.keyboard.press("Escape");

  // Filtering out the inspected mod closes details and clearing filter does not ghost-reopen it
  const filter = page.locator(".k-hero").getByLabel("Filter", { exact: true });
  await filter.fill("Quiet Mod");
  await expect(details).toHaveCount(0);
  await filter.fill("");
  await expect(details).toHaveCount(0);

  // Removing the currently inspected mod closes details cleanly
  await quietRow.locator(".k-mod-name").click();
  await expect(details).toContainText("Quiet Mod");
  await quietRow.getByRole("button", { name: "More for Quiet Mod" }).click();
  await page.getByRole("menuitem", { name: "Remove", exact: true }).click();
  const dlg = page.getByRole("dialog", { name: "Remove Quiet Mod?" });
  await expect(dlg).toBeVisible();
  await dlg.getByRole("button", { name: "Remove", exact: true }).click();
  await expect(dlg).toHaveCount(0);
  await expect(quietRow).toHaveCount(0);
  await expect(details).toHaveCount(0);

  // Switching profiles closes open details cleanly
  await torchRow.locator(".k-mod-name").click();
  await expect(details).toBeVisible();
  await page.evaluate(async () => (await import("/src/api/commands.ts")).profileActivate("vanilla-plus", "client-steam"));
  await expect(page.locator(".k-hero .k-hero-say")).toHaveText(/^4 mods on/, { timeout: 10_000 });
  await expect(details).toHaveCount(0);
});

test("KILN_NEXUS_ENABLED off hides Nexus links while keeping GitHub links", async ({ page }) => {
  await page.setViewportSize({ width: 1280, height: 800 });
  await openSeededPlay(page, "?nexus=disabled");

  const details = page.getByTestId("mod-details");
  await row(page, "Quiet Mod").locator(".k-mod-name").click();
  await expect(details).toBeVisible();
  await expect(details.getByTestId("mod-details-releases")).toHaveCount(0);

  await row(page, "Better Torch").locator(".k-mod-name").click();
  await expect(details.getByTestId("mod-details-releases")).toHaveText("Download / Releases (GitHub)");
});

test("layout handles narrow, Steam Deck, wide >= 1640px, and wide-short viewports without overflow", async ({ page }) => {
  await openSeededPlay(page);
  const longRow = row(page, "LongUnbrokenModTitleWithoutSpacesToVerifyPanelWrappingBehaviour");
  await longRow.locator(".k-mod-name").click();

  const details = page.getByTestId("mod-details");
  await expect(details).toBeVisible();
  await details.getByTestId("mod-details-changelog").locator("summary").click();
  await expect(details.getByTestId("mod-details-changelog")).toContainText("https://example.org/changelog/");

  for (const vp of [
    { width: 1024, height: 640 },
    { width: 1280, height: 800 },
    { width: 1640, height: 900 },
    { width: 1920, height: 680 },
  ]) {
    await page.setViewportSize(vp);
    const metrics = await page.evaluate(() => {
      const mods = document.querySelector(".k-mods")!.getBoundingClientRect();
      const detailEl = document.querySelector<HTMLElement>("[data-testid='mod-details']")!;
      const detail = detailEl.getBoundingClientRect();
      const facts = document.querySelector(".k-hero-facts")!.getBoundingClientRect();
      return {
        detailOverflowX: detailEl.scrollWidth - detailEl.clientWidth,
        detailRightGap: mods.right - detail.right,
        detailBottomGap: mods.bottom - detail.bottom,
        factsTopGap: facts.top - (mods.top + mods.height),
        detailWidth: detail.width,
        detailMaxHeight: getComputedStyle(detailEl).maxHeight,
      };
    });
    expect(metrics.detailOverflowX, `${vp.width}x${vp.height} overflowX`).toBeLessThanOrEqual(1);
    expect(metrics.detailRightGap, `${vp.width}x${vp.height} right`).toBeGreaterThanOrEqual(-1);
    expect(metrics.detailBottomGap, `${vp.width}x${vp.height} bottom`).toBeGreaterThanOrEqual(-1);
    expect(metrics.factsTopGap, `${vp.width}x${vp.height} facts`).toBeGreaterThanOrEqual(-1);
    if (vp.width >= 1640) {
      expect(metrics.detailWidth, `${vp.width}x${vp.height} side panel width`).toBeGreaterThanOrEqual(299);
      expect(metrics.detailMaxHeight, `${vp.width}x${vp.height} max-height`).toBe("none");
    }
  }
});
