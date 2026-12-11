// The step indicator (src/ui/TaskProgress.tsx, styles in src/ui/ui.css "steps"): every state at every size and in the
// places it shows, on the gallery page tests/fixtures/steps-gallery (the real pages are in servers-list.spec.ts).
//   KILN_DEV_PORT=1521 bun x playwright test tests/step-track.spec.ts
// SHOTS_DIR=<dir> [SHOTS_PREFIX=before|after] keeps screenshots: <prefix>-<section>-<dark|festive>.png (sections at 3x)
// and <prefix>-gallery-<theme>.png (the whole page at 1x, the size a player sees).
import { expect, test, type Page } from "@playwright/test";
import { mkdirSync } from "node:fs";

const SHOTS = process.env.SHOTS_DIR;
const PREFIX = process.env.SHOTS_PREFIX ?? "after";
const SECTIONS = ["pack-normal", "pack-small", "pips", "tasks", "rows", "stages"];
const THEMES = ["dark", "festive"] as const;
type Theme = (typeof THEMES)[number];

async function open(page: Page, theme: Theme = "dark") {
  await page.goto(`/tests/fixtures/steps-gallery/index.html${theme === "festive" ? "?theme=festive" : ""}`);
  await expect(page.locator("[data-shot]")).toHaveCount(SECTIONS.length);
  await page.evaluate(() => document.fonts.ready);
}
const section = (page: Page, id: string) => page.locator(`[data-shot=${id}]`);
const WAIT = "k-step", RUN = "k-step active", DONE = "k-step done", FAIL = "k-step failed", CANCEL = "k-step canceled";

// the gallery's rows: waiting, step 1 running, step 2 running, step 3 running, all done, failed at 2, canceled at 2
const ROWS = [[WAIT, WAIT, WAIT], [RUN, WAIT, WAIT], [DONE, RUN, WAIT], [DONE, DONE, RUN], [DONE, DONE, DONE], [DONE, FAIL, WAIT], [DONE, CANCEL, WAIT]];

for (const id of ["pack-normal", "pack-small"]) {
  test(`${id}: every state, step by step`, async ({ page }) => {
    await open(page);
    const rows = section(page, id).locator(".g-row");
    await expect(rows).toHaveCount(ROWS.length);
    for (const [r, want] of ROWS.entries()) await expect(rows.nth(r).locator(".k-step")).toHaveClass(want);
  });
}

test("sizes: full size 28x8, small 10x5, and a pip stands wherever its place puts it", async ({ page }) => {
  await open(page);
  const size = async (sel: string) => { const b = await page.locator(sel).first().boundingBox(); return [Math.round(b!.width), Math.round(b!.height)]; };
  expect(await size("[data-shot=pack-normal] .k-step")).toEqual([28, 8]);
  expect(await size("[data-shot=pack-small] .k-step")).toEqual([10, 5]);
  // the wizard's list: a short bar left of the step's name; the stage track: the stage's own top bar
  expect(await size("[data-shot=pips] .k-wiz-pip .k-step")).toEqual([22, 6]);
  const stage = await section(page, "stages").locator(".k-strack li").first().boundingBox();
  const bar = await section(page, "stages").locator(".k-strack li .k-step").first().boundingBox();
  expect(Math.round(bar!.width)).toBe(Math.round(stage!.width));
  expect(Math.round(bar!.height)).toBe(6);
  // Play's boot stages: the mark runs the width of the stage's name
  const boot = section(page, "stages").locator(".k-boot li").nth(2);
  expect(Math.round((await boot.locator(".k-step").boundingBox())!.width)).toBe(Math.round((await boot.boundingBox())!.width));
});

test("a track with a label is a progress bar that says its step; one without is decoration", async ({ page }) => {
  await open(page);
  // decoration: hidden from assistive technology, no role
  for (const id of ["pack-normal", "pack-small", "stages"]) await expect(section(page, id).locator(".k-steps").first()).toHaveAttribute("aria-hidden", "true");
  await expect(section(page, "pack-normal").getByRole("progressbar")).toHaveCount(0);
  await expect(section(page, "rows").getByRole("progressbar")).toHaveCount(2);
  const row = section(page, "rows").getByRole("progressbar");
  await expect(row.first()).toHaveAttribute("aria-label", "Install Kiln 0.2.0-dev.30.4");
  await expect(row.first()).toHaveAttribute("aria-valuetext", "Step 2 of 3: Install Kiln 0.2.0-dev.30.4");
  await expect(row.first()).toHaveAttribute("title", "Step 2 of 3: Install Kiln 0.2.0-dev.30.4");
  await expect(row.first()).toHaveAttribute("aria-valuenow", "1");
  await expect(row.first()).toHaveAttribute("aria-valuemax", "3");
  await expect(row.nth(1)).toHaveAttribute("aria-valuetext", "Step 1 of 5: Check the files");
  // the tray button's and the activity head's tracks sit inside text and a button: decoration
  await expect(section(page, "rows").locator(".k-tray-btn [role=progressbar]")).toHaveCount(0);
});

test("a task's track follows its progress and its end: failed and canceled keep the step they stopped at", async ({ page }) => {
  await open(page);
  const tasks = section(page, "tasks").locator(".k-task");
  await expect(tasks).toHaveCount(6);
  // 15%, 55%, no progress yet (the steps walk along: one of them runs), done, failed at 55%, canceled at 30%
  await expect(tasks.nth(0).locator(".k-step")).toHaveClass([RUN, WAIT, WAIT]);
  await expect(tasks.nth(1).locator(".k-step")).toHaveClass([DONE, RUN, WAIT]);
  await expect(tasks.nth(2).locator(".k-step.active")).toHaveCount(1);
  await expect(tasks.nth(3).locator(".k-step")).toHaveClass([DONE, DONE, DONE]);
  await expect(tasks.nth(4).locator(".k-step")).toHaveClass([DONE, FAIL, WAIT]);
  await expect(tasks.nth(5).locator(".k-step")).toHaveClass([CANCEL, WAIT, WAIT]);
  // tasks have a fraction, not real steps: named by the task, no "step n of m" claimed
  const bar = tasks.nth(1).getByRole("progressbar");
  await expect(bar).toHaveAttribute("aria-label", "Cook mods");
  await expect(bar).not.toHaveAttribute("aria-valuenow");
  await expect(tasks.nth(4)).toHaveAttribute("aria-label", "Install Kiln: Failed");
});

for (const theme of THEMES) {
  test(`the colours are the launcher's own tokens (${theme})`, async ({ page }) => {
    await open(page, theme);
    const fill = (cls: string) => section(page, "pack-normal").locator(`.${cls.split(" ").join(".")} > i`).first().evaluate((el) => getComputedStyle(el).backgroundColor);
    // the season's look re-tints ember and gold (festive.css); the rest comes from tokens.css
    expect(await fill("k-step active")).toBe(theme === "festive" ? "rgb(255, 127, 60)" : "rgb(255, 143, 69)");
    expect(await fill("k-step done")).toBe("rgb(233, 169, 28)");
    expect(await fill("k-step failed")).toBe("rgb(255, 125, 102)");
    expect(await fill("k-step canceled")).toBe("rgb(255, 125, 102)");
  });
}

test("the running step animates (a sheen); reduced motion stops it and the fills' transitions", async ({ page }) => {
  await open(page);
  const sheen = (p: Page) => section(p, "pack-normal").locator(".k-step.active > i").first().evaluate((el) => getComputedStyle(el, "::after").animationName);
  const fade = (p: Page) => section(p, "pack-normal").locator(".k-step.done > i").first().evaluate((el) => getComputedStyle(el).transitionDuration);
  expect(await sheen(page)).toBe("k-step-sheen");
  expect(await fade(page)).toContain("0.6");
  await page.emulateMedia({ reducedMotion: "reduce" });
  expect(await sheen(page)).toBe("none");
  expect(await fade(page)).toMatch(/^0s/);
  // still told apart without motion: the running step is lit (glow), the done one is not
  const glow = (cls: string) => section(page, "pack-normal").locator(`.${cls}`).first().evaluate((el) => getComputedStyle(el).boxShadow);
  expect(await glow("k-step.active")).not.toBe(await glow("k-step.done"));
});

if (SHOTS) {
  for (const theme of THEMES) {
    test.describe(`screenshots, ${theme}`, () => {
      test.use({ viewport: { width: 1700, height: 1000 } });
      test(`1x`, async ({ page }) => {
        mkdirSync(SHOTS, { recursive: true });
        await open(page, theme);
        await page.waitForTimeout(500);
        await page.locator(".g-root").screenshot({ path: `${SHOTS}/${PREFIX}-gallery-${theme}.png` });
      });
    });
    test.describe(`screenshots of the sections, ${theme}`, () => {
      test.use({ viewport: { width: 1700, height: 1000 }, deviceScaleFactor: 3 });
      test(`3x`, async ({ page }) => {
        mkdirSync(SHOTS, { recursive: true });
        await open(page, theme);
        await page.waitForTimeout(500);
        for (const s of SECTIONS) await section(page, s).screenshot({ path: `${SHOTS}/${PREFIX}-${s}-${theme}.png` });
      });
    });
  }
}
