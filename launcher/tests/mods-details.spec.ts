import { expect, test, type Page } from "@playwright/test";

// The Play column's width from which the panel is a column beside the list (theme/base.css, the k-play-mods container
// query). The column's width follows the window's height too, so the viewports below say where they expect the panel.
const BESIDE_FROM_COLUMN = 640;
const columnWidth = async (page: Page) => (await page.locator(".k-hero > .k-mods").boundingBox())!.width;

type MockApi = {
  addLibraryMod: (kind: string, m: Record<string, unknown>) => { kind: string; id: string; version: string; hash: string };
  profileMod: (profileId: string, ref: unknown, enabled?: boolean) => void;
  opened: () => string[];
};

/** `bulk`: that many more mods in the profile (half of them off), a long list. */
async function openSeededPlay(page: Page, query = "", bulk = 0) {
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
  await page.evaluate((count) => {
    const m = (window as unknown as { __kilnMock: MockApi }).__kilnMock;
    for (let i = 0; i < count; i++) {
      const n = String(i).padStart(count > 100 ? 3 : 2, "0");
      const ref = m.addLibraryMod("kiln", { id: `bulk-${n}`, name: `Bulk Mod ${n}`, version: "1.0.0", side: "both" });
      m.profileMod("ember-run", ref, i % 2 === 0);
    }
  }, bulk);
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

test("layout handles narrow, Steam Deck, laptop, wide and wide-short viewports without overflow", async ({ page }) => {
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
    { width: 1366, height: 768 },
    { width: 1499, height: 800 },
    { width: 1500, height: 800 },
    { width: 1640, height: 900 },
    { width: 1920, height: 680 },
  ]) {
    await page.setViewportSize(vp);
    const beside = (await columnWidth(page)) >= BESIDE_FROM_COLUMN;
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
        besideList: detail.left >= document.querySelector(".k-mods-list")!.getBoundingClientRect().right - 1,
      };
    });
    expect(metrics.detailOverflowX, `${vp.width}x${vp.height} overflowX`).toBeLessThanOrEqual(1);
    expect(metrics.detailRightGap, `${vp.width}x${vp.height} right`).toBeGreaterThanOrEqual(-1);
    expect(metrics.detailBottomGap, `${vp.width}x${vp.height} bottom`).toBeGreaterThanOrEqual(-1);
    expect(metrics.factsTopGap, `${vp.width}x${vp.height} facts`).toBeGreaterThanOrEqual(-1);
    expect(metrics.besideList, `${vp.width}x${vp.height} beside`).toBe(beside);
    if (beside) expect(metrics.detailWidth, `${vp.width}x${vp.height} side panel width`).toBeGreaterThanOrEqual(279);
  }
});


// ---- where the panel sits: beside the list (a wide window) or under it, never over a row ----

const PLACEMENT_VIEWPORTS = [
  { width: 1024, height: 640, beside: false }, // the window's minimum (a 464 px column)
  { width: 1280, height: 800, beside: false }, // a Steam Deck's desktop (620 px)
  { width: 1366, height: 768, beside: true }, // the common laptop (726 px): beside, rows without their version
  { width: 1440, height: 900, beside: true }, // a 14" laptop (718 px)
  { width: 1499, height: 800, beside: true }, // 839 px: the last width without the version column
  { width: 1500, height: 800, beside: true }, // 840 px: the rows keep their version
  { width: 1536, height: 864, beside: true }, // a 1920x1080 screen at 125 % (836 px)
  { width: 1920, height: 1080, beside: true }, // 920 px, the column's widest
];

const rows = (page: Page) => list(page).getByRole("listitem");
const LONG_LIST = 20; // mods added to the seeded profile: the list is about 50 rows, the game folder's after them

/** The Play page has stopped changing size (the page's queries land a moment after the list shows, and the column's
 *  height moves with them): twenty frames in a row with the same size. */
async function settled(page: Page) {
  await page.evaluate(() => new Promise<void>((done) => {
    const hero = document.querySelector(".k-hero")!;
    let last = "";
    let still = 0;
    const tick = () => {
      const now = `${hero.scrollHeight}/${hero.clientHeight}/${document.querySelector(".k-mods")?.getBoundingClientRect().height}`;
      still = now === last ? still + 1 : 0;
      last = now;
      if (still >= 20) done(); else requestAnimationFrame(tick);
    };
    tick();
  }));
}

/** What a player has on screen before they click a mod low in the list: the Play page's column scrolled to its end, and
 *  the list scrolled until the row sits flush with the bottom of what the list shows (the first row: the list at its
 *  top). Scrolled here by hand, not by Playwright's own scroll into view, which would also move the window's other
 *  scrollers and hide the very thing under test. */
async function showRowLow(page: Page, idx: number) {
  await settled(page);
  await rows(page).nth(idx).evaluate((li, first) => {
    const ul = li.closest(".k-mods-list") as HTMLElement;
    for (let p = ul.parentElement; p; p = p.parentElement) {
      if (/auto|scroll/.test(getComputedStyle(p).overflowY)) { p.scrollTop = p.scrollHeight; break; }
    }
    const r = li.getBoundingClientRect(), u = ul.getBoundingClientRect();
    ul.scrollTop += first ? r.top - u.top - 4 : r.bottom - u.bottom;
  }, idx === 0);
}

/** A click as a player's pointer makes it: at the name's place on the screen. */
async function clickName(page: Page, idx: number) {
  const box = (await rows(page).nth(idx).locator(".k-mod-name").boundingBox())!;
  await page.mouse.click(box.x + 4, box.y + box.height / 2);
}

/** What is wrong with the panel's place now, as one text per problem (none: it is right). `row`: the row it shows. */
async function placementProblems(page: Page, idx: number): Promise<string[]> {
  return rows(page).nth(idx).evaluate((li) => {
    const out: string[] = [];
    const box = (e: Element) => e.getBoundingClientRect();
    const list = li.closest(".k-mods-list")!;
    let column: Element | null = null;
    for (let p = list.parentElement; p; p = p.parentElement) {
      if (/auto|scroll/.test(getComputedStyle(p).overflowY)) { column = p; break; }
    }
    const panel = document.querySelector("[data-testid='mod-details']")!;
    const l = box(list), p = box(panel), c = column ? box(column) : null;
    // what the player can see of the list: the list's own box inside the scrolling column and the window
    const see = { top: Math.max(l.top, c?.top ?? 0, 0), bottom: Math.min(l.bottom, c?.bottom ?? innerHeight, innerHeight) };
    const hits = (e: Element) => {
      const r = box(e);
      const at = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2);
      return !!at && (at === e || e.contains(at));
    };
    const overlap = (a: DOMRect, b: DOMRect) => Math.min(a.right, b.right) - Math.max(a.left, b.left) > 0.5 && Math.min(a.bottom, b.bottom) - Math.max(a.top, b.top) > 0.5;

    // the panel is in the window, and in the column that scrolls around the list
    const pv = { top: Math.max(0, c?.top ?? 0), bottom: Math.min(innerHeight, c?.bottom ?? innerHeight) };
    if (p.top < pv.top - 1 || p.bottom > pv.bottom + 1 || p.left < -1 || p.right > innerWidth + 1) out.push(`panel out of sight: ${Math.round(p.top)}-${Math.round(p.bottom)} in ${Math.round(pv.top)}-${Math.round(pv.bottom)}`);
    // it covers nothing: no row, and none of the list's box
    if (overlap(p, l)) out.push("panel overlaps the list's box");
    for (const other of list.querySelectorAll(":scope > li.k-mod")) {
      const r = box(other);
      const shown = { top: Math.max(r.top, see.top), bottom: Math.min(r.bottom, see.bottom) };
      if (shown.bottom - shown.top > 1 && overlap(p, new DOMRect(r.left, shown.top, r.width, shown.bottom - shown.top))) out.push(`panel covers ${other.querySelector(".k-mod-name")?.textContent}`);
    }
    // the row it shows is whole in the list's view, and its switch and More button are what a click would reach
    const r = box(li);
    if (r.top < see.top - 1 || r.bottom > see.bottom + 1) out.push(`row out of the list's view: ${Math.round(r.top)}-${Math.round(r.bottom)} in ${Math.round(see.top)}-${Math.round(see.bottom)}`);
    for (const what of [".k-mod-switch", ".k-mod-name", "button[aria-label^='More for']"]) {
      const e = li.querySelector(what);
      if (!e || !hits(e)) out.push(`${what} is covered or gone`);
    }
    // every row whole in the view stays clickable (its name), the others' too
    for (const other of list.querySelectorAll(":scope > li.k-mod")) {
      const rr = box(other);
      const name = other.querySelector(".k-mod-name");
      if (name && rr.top >= see.top && rr.bottom <= see.bottom && !hits(name)) out.push(`${name.textContent} is covered`);
    }
    return out;
  });
}

for (const vp of PLACEMENT_VIEWPORTS) {
  test(`details of the first, a middle and the last row of a long list never cover a row, ${vp.width}x${vp.height}`, async ({ page }) => {
    // four rows, each opened, checked, switched off and on, its menu read and closed: about 7 s on a quiet machine, over
    // the 60 s default on win1 with 16 workers sharing it (the panel itself stays fast: the 200-mod test below times it)
    test.slow();
    await page.setViewportSize(vp);
    await openSeededPlay(page, "", LONG_LIST);
    const n = await rows(page).count();
    const lastOwn = await rows(page).evaluateAll((els) => els.map((e) => e.classList.contains("found")).lastIndexOf(false));
    const details = page.getByTestId("mod-details");
    const beside = vp.beside;
    expect((await columnWidth(page)) >= BESIDE_FROM_COLUMN, "the column's width says the same place").toBe(beside);

    // the first, a middle one, the last of the profile's mods and the very last (a game folder mod: no switch, no Remove)
    for (const idx of [0, Math.floor(n / 2), lastOwn, n - 1]) {
      const li = rows(page).nth(idx);
      const name = (await li.locator(".k-mod-name").textContent())!;
      await showRowLow(page, idx);
      const widthBefore = (await list(page).boundingBox())!.width;
      await clickName(page, idx);
      await expect(details).toContainText(name);

      // where it is: a column beside the list, or under it
      const place = await page.evaluate(() => {
        const l = document.querySelector(".k-mods-list")!.getBoundingClientRect();
        const p = document.querySelector("[data-testid='mod-details']")!.getBoundingClientRect();
        return { right: p.left >= l.right - 1, under: p.top >= l.bottom - 1 };
      });
      expect(beside ? place.right : place.under, `${name}: ${JSON.stringify(place)}`).toBe(true);
      if (beside) {
        expect((await list(page).boundingBox())!.width).toBeLessThan(widthBefore);
        // the names keep room to be read beside the panel (the version column goes first where the list is narrow)
        expect((await li.locator(".k-mod-text").boundingBox())!.width, `${name}: name room`).toBeGreaterThanOrEqual(150);
      }

      expect(await placementProblems(page, idx), name).toEqual([]);

      // the row's own actions answer: Turn off (the icon) and back on, and the More menu's Remove is there to pick (a game
      // folder mod has neither: its row has its fixes, and its menu Details and its folder)
      if (!(await li.evaluate((el) => el.classList.contains("found")))) {
        const sw = li.getByRole("switch");
        const was = await sw.getAttribute("aria-checked");
        await sw.click();
        await expect(sw).not.toHaveAttribute("aria-checked", was!);
        await sw.click();
        await expect(sw).toHaveAttribute("aria-checked", was!);
        await li.getByRole("button", { name: `More for ${name}` }).click();
        await expect(page.getByRole("menuitem", { name: "Remove", exact: true })).toBeEnabled();
        await page.keyboard.press("Escape");
        await expect(page.getByRole("menu")).toHaveCount(0);
        expect(await placementProblems(page, idx), `${name} after the actions`).toEqual([]);
      }

      // Escape in the panel closes it and the list has its width back
      await details.getByTestId("mod-details-close").focus();
      await page.keyboard.press("Escape");
      await expect(details).toHaveCount(0);
      await expect(li.locator(".k-mod-name")).toBeFocused();
      expect((await list(page).boundingBox())!.width).toBeCloseTo(widthBefore, 0);
    }
  });
}

test("the panel's own Turn off and Remove act on the mod it shows", async ({ page }) => {
  await page.setViewportSize({ width: 1500, height: 800 });
  await openSeededPlay(page, "", LONG_LIST);
  const details = page.getByTestId("mod-details");
  const li = row(page, "Bulk Mod 19");   // off (an odd number)
  const idx = await rows(page).evaluateAll((els, name) => els.findIndex((e) => e.textContent?.includes(name)), "Bulk Mod 19");
  await showRowLow(page, idx);
  await clickName(page, idx);
  await expect(details).toContainText("Bulk Mod 19");
  const sw = li.getByRole("switch");
  await expect(sw).toHaveAttribute("aria-checked", "false");
  await details.getByTestId("mod-details-toggle").click();
  await expect(sw).toHaveAttribute("aria-checked", "true");
  await expect(details.getByTestId("mod-details-toggle")).toHaveText("Turn off");
  await details.getByTestId("mod-details-remove").click();
  const dlg = page.getByRole("dialog", { name: "Remove Bulk Mod 19?" });
  await expect(dlg).toBeVisible();
  await dlg.getByRole("button", { name: "Cancel" }).click();
  await expect(dlg).toHaveCount(0);
  await expect(li).toHaveCount(1);
});

// ---- switching mods, the panel's Remove and keyboard, a long list ----

for (const vp of [{ width: 1280, height: 800 }, { width: 1366, height: 768 }, { width: 1920, height: 1080 }]) {
  test(`picking another mod moves nothing on the page, ${vp.width}x${vp.height}`, async ({ page }) => {
    await page.setViewportSize(vp);
    await openSeededPlay(page, "", LONG_LIST);
    await settled(page);
    const details = page.getByTestId("mod-details");
    const boxes = () => page.evaluate(() => {
      const r = (s: string) => { const b = document.querySelector(s)!.getBoundingClientRect(); return [b.left, b.top, b.width, b.height].map(Math.round); };
      return { list: r(".k-mods-list"), panel: r("[data-testid='mod-details']"), column: document.querySelector(".k-hero")!.scrollTop };
    });
    // Better Torch (a description, links and a changelog), then its neighbours: Better Chests and Big Stacks (no text)
    await row(page, "Better Torch").locator(".k-mod-name").click();
    await expect(details).toContainText("Better Torch");
    const first = await boxes();
    for (const name of ["Better Chests", "Big Stacks", "Better Torch"]) {
      const idx = await rows(page).evaluateAll((els, n) => els.findIndex((e) => e.querySelector(".k-mod-name")?.textContent === n), name);
      // the row in the list's view by the list's own scroll (as a player's wheel over the list), never the page's
      await rows(page).nth(idx).evaluate((li) => {
        const ul = li.closest(".k-mods-list") as HTMLElement;
        const r = li.getBoundingClientRect(), u = ul.getBoundingClientRect();
        if (r.top < u.top) ul.scrollTop -= u.top - r.top + 4;
        else if (r.bottom > u.bottom) ul.scrollTop += r.bottom - u.bottom + 4;
      });
      await clickName(page, idx);
      await expect(details).toContainText(name);
      expect(await boxes(), name).toEqual(first);
    }
  });
}

test("the panel's Remove asks as the More menu's does, and the focus goes to the next row after it", async ({ page }) => {
  await page.setViewportSize({ width: 1366, height: 768 });
  await openSeededPlay(page, "", LONG_LIST);
  const details = page.getByTestId("mod-details");
  const li = row(page, "Bulk Mod 04");
  // the More menu's Remove: its dialog, word for word
  await li.getByRole("button", { name: "More for Bulk Mod 04" }).click();
  await page.getByRole("menuitem", { name: "Remove", exact: true }).click();
  const dlg = page.getByRole("dialog", { name: "Remove Bulk Mod 04?" });
  await expect(dlg).toContainText("Its files leave the Library."); // once it has checked what uses the mod
  const fromMenu = await dlg.innerText();
  await dlg.getByRole("button", { name: "Cancel" }).click();
  await expect(dlg).toHaveCount(0);
  // the panel's: the same dialog
  await li.locator(".k-mod-name").click();
  await expect(details).toContainText("Bulk Mod 04");
  await details.getByTestId("mod-details-remove").click();
  await expect(dlg).toContainText("Its files leave the Library.");
  expect(await dlg.innerText()).toBe(fromMenu);
  // confirmed: the mod goes, the panel closes, and the focus is on the row after it, not lost to the page
  const word = dlg.locator("#k-confirm-word");
  if (await word.count()) await word.fill("bulk-04");
  await dlg.getByRole("button", { name: "Remove", exact: true }).click();
  await expect(dlg).toHaveCount(0);
  await expect(row(page, "Bulk Mod 04")).toHaveCount(0);
  await expect(details).toHaveCount(0);
  await expect(row(page, "Bulk Mod 05").locator(".k-mod-name")).toBeFocused();
});

test("keyboard: the panel follows its row in the focus order, and its actions are named for the mod", async ({ page }) => {
  await page.setViewportSize({ width: 1366, height: 768 });
  await openSeededPlay(page);
  const details = page.getByTestId("mod-details");
  const name = row(page, "Better Torch").locator(".k-mod-name");
  await name.focus();
  await page.keyboard.press("Enter");
  await expect(details).toBeVisible();
  await expect(name).toHaveAttribute("aria-expanded", "true");
  await expect(page.getByRole("complementary", { name: "Better Torch details" })).toBeVisible();
  // the focus is on the panel's close button; Tab goes on to Turn off, then Remove (in the order they are seen)
  await expect(details.getByTestId("mod-details-close")).toBeFocused();
  await page.keyboard.press("Tab");
  await expect(details.getByTestId("mod-details-toggle")).toBeFocused();
  await page.keyboard.press("Tab");
  await expect(details.getByTestId("mod-details-remove")).toBeFocused();
  // a screen reader hears whose they are: the group is named by the mod
  await expect(page.getByRole("group", { name: "Better Torch" }).getByRole("button", { name: "Turn off" })).toBeVisible();
  // Turn off from the keyboard: the row's switch follows, the focus stays on the button
  await details.getByTestId("mod-details-toggle").focus();
  await page.keyboard.press("Enter");
  await expect(row(page, "Better Torch").getByRole("switch")).toHaveAttribute("aria-checked", "false");
  await expect(details.getByTestId("mod-details-toggle")).toHaveText("Turn on");
  await expect(details.getByTestId("mod-details-toggle")).toBeFocused();
  await page.keyboard.press("Escape");
  await expect(details).toHaveCount(0);
  await expect(name).toBeFocused();
});

test("a list of 200 mods: the panel opens and moves between mods quickly", async ({ page }) => {
  await page.setViewportSize({ width: 1366, height: 768 });
  await openSeededPlay(page, "", 200);
  await expect(rows(page)).toHaveCount(await rows(page).count());
  expect(await rows(page).count()).toBeGreaterThan(200);
  await settled(page);
  // from the click to the frame painted with the panel, for the first opening and three switches to another mod
  const times = await page.evaluate(async () => {
    const out: number[] = [];
    const frame = () => new Promise<void>((r) => requestAnimationFrame(() => requestAnimationFrame(() => r())));
    for (const n of ["Bulk Mod 150", "Bulk Mod 010", "Bulk Mod 199", "Bulk Mod 100"]) {
      const btn = [...document.querySelectorAll<HTMLButtonElement>(".k-mods-list button.k-mod-name")].find((b) => b.textContent === n)!;
      const t0 = performance.now();
      btn.click();
      await frame();
      if (!document.querySelector("[data-testid='mod-details']")?.textContent?.includes(n)) throw new Error(`no panel for ${n}`);
      out.push(Math.round(performance.now() - t0));
    }
    return out;
  });
  console.log("details with 200 mods, ms per open/switch:", times.join(", "));
  for (const ms of times) expect(ms).toBeLessThan(1000);
  expect(await placementProblems(page, await rows(page).evaluateAll((els) => els.findIndex((e) => e.textContent?.includes("Bulk Mod 100"))))).toEqual([]);
});
