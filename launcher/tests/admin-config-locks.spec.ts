// "Locked for players" on the Configs page of a running server (docs/kiln/server-locked-settings.md): the page's second
// view, where Kiln.Admin has `config_locks`. The pages are the vendored package (src/admin/harness) over a fake KAP socket
// in front of the mock world (tests/fixtures/kapServer.ts; src/admin/mock/world.ts op_config_locks, whose rules are the
// config "locked-settings", written with config_set). Checks the writes a switch makes, as KAP frames: one config_set per
// changed rule list (lockAll, then unlock, then lock), the third look of a switch that covers some locks, a click on it,
// the author's hints, and "Use my settings" only where the host has the seam (the launcher; Kilnwarden has none).
// The same page for a stopped server, over files: tests/server-config-locks.spec.ts. Rules without a page: unit/config-locks.test.ts.
import { expect, test, type Page } from "@playwright/test";
import { kapServer, type Frame } from "./fixtures/kapServer";

const HARNESS = (hash: string) => `/src/admin/harness/index.html?kap=ws://kap.test/kap#/servers/lab/admin/${hash}`;
const LOAD = { timeout: 30_000 };

type Win = { __kilnHarnessHost: unknown; __copied: unknown[] };

const sets = (frames: Frame[]) =>
  frames.filter((f) => f.t === "req" && f.op === "config_set" && (f.args as { id?: string }).id === "locked-settings").map((f) => {
    const a = f.args as { path: string; value: unknown };
    return [a.path, a.value] as const;
  });

async function openLocks(page: Page) {
  await page.goto(HARNESS("configs"));
  const view = page.getByRole("radiogroup", { name: "Settings or locked for players" });
  await view.getByRole("radio", { name: "Locked for players" }).click(LOAD);
  await expect(page.getByRole("switch", { name: "Lock all mod settings" })).toBeVisible(LOAD);
}
const lockAll = (page: Page) => page.getByRole("switch", { name: "Lock all mod settings" });
const mod = (page: Page, id: string) => page.locator(`section[data-mod="${id}"]`);
const modSwitch = (page: Page, id: string) => mod(page, id).getByRole("switch").first();

test("lock all, unlock one mod, lock one setting, then a click on the mixed switch locks the mod again", async ({ page }) => {
  const kap = await kapServer(page);
  await openLocks(page);
  await expect(lockAll(page)).toHaveAttribute("aria-checked", "false");
  await expect(page.getByText("0 of 2 settings locked")).toBeVisible();

  await lockAll(page).click();
  await expect(lockAll(page)).toHaveAttribute("aria-checked", "true", LOAD);
  await expect(page.getByText("2 of 2 settings locked")).toBeVisible(LOAD);
  expect(sets(kap.frames)).toEqual([["lockAll", true]]);
  await expect(modSwitch(page, "bigstacks")).toHaveAttribute("aria-checked", "true");

  // one mod off: an exception for the mod, Lock all stays on
  await modSwitch(page, "bigstacks").click();
  await expect(modSwitch(page, "bigstacks")).toHaveAttribute("aria-checked", "false", LOAD);
  await expect(page.getByText("0 of 2 settings locked")).toBeVisible(LOAD);
  expect(sets(kap.frames).at(-1)).toEqual(["unlock", ["mod:bigstacks"]]);
  await expect(lockAll(page)).toHaveAttribute("aria-checked", "true");

  // open the mod and its config: one setting on gives the mod and the config the third look
  await mod(page, "bigstacks").getByRole("button", { name: "Show the configs of Big Stacks" }).click();
  await mod(page, "bigstacks").getByRole("button", { name: "Show the settings in bigstacks" }).click();
  const entry = page.locator('[data-entry="multiplier"]');
  await expect(entry).toBeVisible();
  await expect(entry.getByRole("switch")).toHaveAttribute("aria-checked", "false");
  await entry.getByRole("switch").click();
  await expect(entry.getByRole("switch")).toHaveAttribute("aria-checked", "true", LOAD);
  expect(sets(kap.frames).at(-1)).toEqual(["lock", ["bigstacks:multiplier"]]);
  await expect(modSwitch(page, "bigstacks")).toHaveAttribute("aria-checked", "mixed");
  await expect(mod(page, "bigstacks")).toContainText("1 of 2 locked");

  // a click on a mixed switch locks: the mod's rules go, Lock all alone holds it
  const before = sets(kap.frames).length;
  await modSwitch(page, "bigstacks").click();
  await expect(modSwitch(page, "bigstacks")).toHaveAttribute("aria-checked", "true", LOAD);
  await expect.poll(() => sets(kap.frames).slice(before)).toEqual([["unlock", []], ["lock", []]]);
  await expect(page.getByText("2 of 2 settings locked")).toBeVisible(LOAD);

  // Lock all off again: nothing else was written
  await lockAll(page).click();
  await expect(lockAll(page)).toHaveAttribute("aria-checked", "false", LOAD);
  expect(sets(kap.frames).at(-1)).toEqual(["lockAll", false]);
  await expect(page.getByText("0 of 2 settings locked")).toBeVisible(LOAD);
});

test("the filter opens the mods and settings that match, and says when nothing does", async ({ page }) => {
  await kapServer(page);
  await openLocks(page);
  const box = page.getByRole("textbox", { name: "Filter mods and settings" });
  await box.fill("multipl");
  await expect(page.locator('[data-entry="multiplier"]')).toBeVisible(LOAD);
  await expect(page.locator('[data-entry="max"]')).toHaveCount(0);
  await box.fill("nothing like this");
  await expect(page.getByText("Nothing matches that.")).toBeVisible();
  await box.fill("");
  await expect(mod(page, "bigstacks")).toBeVisible();
  await expect(page.locator('[data-entry="multiplier"]')).toHaveCount(0);
});

test("hints: the author's [Synced] locks a setting with no rule, [Personal] says it is the player's own choice; neither stops a lock", async ({ page }) => {
  const kap = await kapServer(page, (world) => {
    world.configs.push({
      id: "petbar", mod: "petbar", kind: "common", file: "Z:\\srv\\lab\\kiln\\config\\petbar.json", error: null, warnings: [],
      sections: [], entries: [
        { path: "barScale", type: "float", comment: "How big the bar is.", default: 1, value: 1, requiresRestart: false, synced: false, personal: "your own screen" },
        { path: "maxPets", type: "int", comment: "How many pets a player may have.", default: 3, value: 3, requiresRestart: false, synced: true },
      ],
    });
  });
  await openLocks(page);
  await expect(modSwitch(page, "petbar")).toHaveAttribute("aria-checked", "mixed");
  await mod(page, "petbar").getByRole("button", { name: "Show the configs of petbar" }).click();
  await mod(page, "petbar").getByRole("button", { name: "Show the settings in petbar" }).click();
  const synced = page.locator('[data-entry="maxPets"]');
  const personal = page.locator('[data-entry="barScale"]');
  await expect(synced).toContainText("Synced by the mod", LOAD);
  await expect(synced.getByRole("switch")).toHaveAttribute("aria-checked", "true");
  await expect(personal).toContainText("The mod’s author: the player’s own choice (your own screen)");
  await expect(personal.getByRole("switch")).toHaveAttribute("aria-checked", "false");
  // the server may still lock the personal one, and unlock the synced one
  await personal.getByRole("switch").click();
  await expect(personal.getByRole("switch")).toHaveAttribute("aria-checked", "true", LOAD);
  await synced.getByRole("switch").click();
  await expect(synced.getByRole("switch")).toHaveAttribute("aria-checked", "false", LOAD);
  expect(sets(kap.frames)).toEqual([["lock", ["petbar:barScale"]], ["unlock", ["petbar:maxPets"]]]);
});

test("a host without the own-settings seam (Kilnwarden) shows no Use my settings", async ({ page }) => {
  await kapServer(page);
  await openLocks(page);
  await mod(page, "bigstacks").getByRole("button", { name: "Show the configs of Big Stacks" }).click();
  await expect(mod(page, "bigstacks").getByRole("button", { name: "Show the settings in bigstacks" })).toBeVisible(LOAD);
  await expect(page.getByRole("button", { name: "Use my settings" })).toHaveCount(0);
});

test("the launcher's host offers the player's client configs the server lacks; Use my settings copies one and the offer goes", async ({ page }) => {
  await page.addInitScript(() => {
    const w = window as unknown as Win;
    w.__copied = [];
    w.__kilnHarnessHost = {
      kind: "launcher",
      useOwnSettings: () => ({
        configs: [{ file: "bigstacks-client.json", id: "bigstacks-client", mod: "bigstacks", entries: 2 }],
        copy: async (c: unknown) => { w.__copied.push(c); return null; },
      }),
    };
  });
  await kapServer(page);
  await openLocks(page);
  await mod(page, "bigstacks").getByRole("button", { name: "Show the configs of Big Stacks" }).click();
  const missing = page.locator('[data-config="bigstacks-client"]');
  await expect(missing).toContainText("Not on the server: players keep their own", LOAD);
  await missing.getByRole("button", { name: "Use my settings" }).click();
  await expect.poll(() => page.evaluate(() => (window as unknown as Win).__copied)).toEqual([
    { file: "bigstacks-client.json", id: "bigstacks-client", mod: "bigstacks", entries: 2 },
  ]);
  // the server reads the copy within a few seconds: the offer goes at once
  await expect(missing).toHaveCount(0, LOAD);
});

// The running server's page (the same one Kilnwarden serves) at a wide and a narrow width (Kilnwarden's web page can be
// narrower than the launcher's smallest window): nothing runs past the right edge. Pictures attached (locks-live-<width>.png).
test("the live page at a wide and a narrow width: nothing runs off the right edge", async ({ page }, testInfo) => {
  await kapServer(page);
  await openLocks(page);
  await lockAll(page).click();
  await expect(lockAll(page)).toHaveAttribute("aria-checked", "true", LOAD);
  await mod(page, "bigstacks").getByRole("button", { name: "Show the configs of Big Stacks" }).click();
  await mod(page, "bigstacks").getByRole("button", { name: "Show the settings in bigstacks" }).click();
  await page.locator('[data-entry="multiplier"]').getByRole("switch").click();
  await expect(page.locator('[data-entry="multiplier"]').getByRole("switch")).toHaveAttribute("aria-checked", "false", LOAD);
  for (const width of [1280, 760]) {
    await page.setViewportSize({ width, height: 800 });
    await expect(page.locator('[data-entry="multiplier"]')).toBeVisible();
    const over = await page.evaluate(() => [...document.querySelectorAll(".ka-locks, .ka-locks *")]
      .filter((el) => el.getBoundingClientRect().right > document.documentElement.clientWidth + 1)
      .map((el) => `${el.tagName.toLowerCase()}.${(el as HTMLElement).className}`).slice(0, 5));
    expect(over, `at ${width}px`).toEqual([]);
    const shot = testInfo.outputPath(`locks-live-${width}.png`);
    await page.screenshot({ path: shot, fullPage: true, animations: "disabled" });
    await testInfo.attach(`locks-live-${width}`, { path: shot, contentType: "image/png" });
  }
});
