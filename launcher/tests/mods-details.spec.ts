import { expect, test, type Page } from "@playwright/test";

type MockApi = {
  addLibraryMod: (kind: string, m: Record<string, unknown>) => { kind: string; id: string; version: string; hash: string };
  profileMod: (profileId: string, ref: unknown, enabled?: boolean) => void;
  opened: () => string[];
};

async function openSeededPlay(page: Page) {
  await page.goto("/#/about");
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

  // More menu Details item opens it again, and Close dismisses it
  await row(page, "Better Torch").getByRole("button", { name: "More for Better Torch" }).click();
  await page.getByRole("menuitem", { name: "Details", exact: true }).click();
  await expect(details).toBeVisible();
  await details.getByTestId("mod-details-close").click();
  await expect(details).toHaveCount(0);
});
