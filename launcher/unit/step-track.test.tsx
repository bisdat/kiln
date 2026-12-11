// ui/TaskProgress.tsx <StepTrack/> and <StepPip/>: which pip stands how, and what a labelled track tells assistive
// technology and the tooltip (ui.taskProgress.step* in every locale).
import { afterEach, beforeEach, expect, test } from "bun:test";
import { readdirSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { createElement } from "react";
import { renderToStaticMarkup } from "react-dom/server";
import { registerLocale, setLanguage } from "../src/i18n";
import { flatten, placeholders } from "../src/i18n/format";
import { StepPip, StepTrack, type StepTrackProps } from "../src/ui/TaskProgress";

beforeEach(() => setLanguage("en"));
afterEach(() => setLanguage("en"));

const html = (p: StepTrackProps) => renderToStaticMarkup(createElement(StepTrack, p));
const pips = (markup: string) => [...markup.matchAll(/class="k-step( [a-z]+)?"/g)].map((m) => (m[1] ?? "").trim() || "pending");
const attr = (markup: string, name: string) => markup.match(new RegExp(`${name}="([^"]*)"`))?.[1];
/** The track's own tag (its pips are hidden from assistive technology either way). */
const root = (markup: string) => markup.slice(0, markup.indexOf(">") + 1);

test("the steps before the running one are done, the ones after wait, and the count and size follow the props", () => {
  expect(pips(html({ step: 1 }))).toEqual(["done", "active", "pending"]);
  expect(pips(html({ step: -1 }))).toEqual(["pending", "pending", "pending"]);
  expect(pips(html({ step: 3 }))).toEqual(["done", "done", "done"]);
  expect(pips(html({ step: 7, count: 2 }))).toEqual(["done", "done"]);
  expect(pips(html({ step: 0, count: 5 }))).toHaveLength(5);
  expect(html({ step: 0 })).toContain('class="k-steps"');
  expect(html({ step: 0, small: true })).toContain('class="k-steps k-steps-s"');
});

test("an end shows on the step that stopped: failed solid red, canceled hollow", () => {
  expect(pips(html({ step: 1, end: "failed" }))).toEqual(["done", "failed", "pending"]);
  expect(pips(html({ step: 0, end: "canceled" }))).toEqual(["canceled", "pending", "pending"]);
});

test("one pip alone takes its state as a class", () => {
  for (const s of ["active", "done", "failed", "canceled"] as const) expect(renderToStaticMarkup(createElement(StepPip, { state: s }))).toContain(`class="k-step ${s}"`);
  expect(renderToStaticMarkup(createElement(StepPip, {}))).toContain('class="k-step"');
});

test("without a label the track is decoration: hidden, no role, no tooltip", () => {
  const m = root(html({ step: 1 }));
  expect(m).toContain('aria-hidden="true"');
  expect(m).not.toContain("role=");
  expect(m).not.toContain("title=");
});

test("with a label it is a progress bar that says its step, and the tooltip says the same", () => {
  const m = html({ step: 1, label: "Install Kiln" });
  expect(attr(m, "role")).toBe("progressbar");
  expect(attr(m, "aria-label")).toBe("Install Kiln");
  expect(attr(m, "aria-valuetext")).toBe("Step 2 of 3: Install Kiln");
  expect(attr(m, "title")).toBe("Step 2 of 3: Install Kiln");
  expect(attr(m, "aria-valuenow")).toBe("1");
  expect(attr(m, "aria-valuemax")).toBe("3");
  expect(root(m)).not.toContain("aria-hidden");
  expect(attr(html({ step: 0, count: 5, label: "Check the files" }), "aria-valuetext")).toBe("Step 1 of 5: Check the files");
});

test("waiting, done, failed and canceled each have their sentence", () => {
  expect(attr(html({ step: -1, label: "Start" }), "aria-valuetext")).toBe("Waiting: Start");
  expect(attr(html({ step: 3, label: "Start" }), "aria-valuetext")).toBe("Start: all steps done");
  expect(attr(html({ step: 1, end: "failed", label: "Start" }), "aria-valuetext")).toBe("Step 2 of 3 failed: Start");
  expect(attr(html({ step: 2, end: "canceled", label: "Start" }), "aria-valuetext")).toBe("Step 3 of 3 canceled: Start");
});

test("a track that only shows work goes on names its label and claims no position", () => {
  const m = root(html({ step: 2, label: "Check the game files", indeterminate: true }));
  expect(attr(m, "role")).toBe("progressbar");
  expect(attr(m, "aria-label")).toBe("Check the game files");
  expect(attr(m, "title")).toBe("Check the game files");
  expect(m).not.toContain("aria-valuenow");
  expect(m).not.toContain("aria-valuetext");
});

const I18N = join(import.meta.dir, "../src/i18n");
const read = (tag: string) => JSON.parse(readFileSync(join(I18N, `${tag}.json`), "utf8"));
const KEYS = { stepOf: ["n", "count", "label"], stepWaiting: ["label"], stepFailed: ["n", "count", "label"], stepCanceled: ["n", "count", "label"], stepsDone: ["label"] };

test("the sentences are translated", () => {
  registerLocale("de", read("de"));
  registerLocale("ja", read("ja"));
  setLanguage("de");
  expect(attr(html({ step: 1, label: "Kiln" }), "aria-valuetext")).toBe("Schritt 2 von 3: Kiln");
  setLanguage("ja");
  expect(attr(html({ step: 0, label: "Kiln" }), "aria-valuetext")).toBe("ステップ 1/3: Kiln");
});

test("every launcher language has all the step sentences, with the placeholders English has", () => {
  const tags = readdirSync(I18N).filter((f) => f.endsWith(".json")).map((f) => f.slice(0, -5));
  expect(tags.length).toBeGreaterThanOrEqual(11);
  for (const tag of tags) {
    const table = flatten(read(tag));
    for (const [key, want] of Object.entries(KEYS)) {
      const text = table[`ui.taskProgress.${key}`];
      expect(text, `${tag} ${key}`).toBeString();
      expect([...placeholders(text)].sort(), `${tag} ${key}`).toEqual([...want].sort());
    }
  }
});
