// ui/TaskProgress.tsx <StepTrack/> and <StepPip/>: which pip stands how, and what a labelled track tells assistive
// technology and the tooltip (ui.taskProgress.step* in every locale), and the flow step helper.
import { afterEach, beforeEach, expect, test } from "bun:test";
import { readdirSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { createElement } from "react";
import { renderToStaticMarkup } from "react-dom/server";
import { registerLocale, setLanguage } from "../src/i18n";
import { flatten, placeholders } from "../src/i18n/format";
import { flowStepAt } from "../src/pages/servers/serverActions";
import { StepPip, StepTrack, type StepTrackProps } from "../src/ui/TaskProgress";

beforeEach(() => setLanguage("en"));
afterEach(() => setLanguage("en"));

const html = (p: StepTrackProps) => renderToStaticMarkup(createElement(StepTrack, p));
const pips = (markup: string) => [...markup.matchAll(/class="k-step( [a-z]+)?"/g)].map((m) => (m[1] ?? "").trim() || "pending");
const attr = (markup: string, name: string) => markup.match(new RegExp(`${name}="([^"]*)"`))?.[1];
/** The track's own tag (its pips are hidden from assistive technology either way). */
const root = (markup: string) => markup.slice(0, markup.indexOf(">") + 1);
/** The tag with the progressbar role, wrapped or not. */
const bar = (markup: string) => markup.match(/<span[^>]*role="progressbar"[^>]*>/)?.[0] ?? "";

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

test("with a label it is a progress bar that says its step; the tooltip sits beside it, not on it", () => {
  const m = html({ step: 1, label: "Install Kiln" });
  const b = bar(m);
  expect(attr(b, "aria-label")).toBe("Install Kiln");
  expect(attr(b, "aria-valuetext")).toBe("Step 2 of 3");
  expect(attr(b, "aria-valuenow")).toBe("1");
  expect(attr(b, "aria-valuemax")).toBe("3");
  expect(attr(b, "aria-valuemin")).toBe("0");
  // a title on the bar would be read as its description after the value, which says the same: it is on a wrapper that
  // assistive technology skips
  expect(b).not.toContain("title=");
  expect(b).not.toContain("aria-hidden");
  const w = root(m);
  expect(attr(w, "class")).toBe("k-steps-tip");
  expect(attr(w, "role")).toBe("presentation");
  expect(attr(w, "title")).toBe("Step 2 of 3");
  expect(attr(bar(html({ step: 0, count: 5, label: "Check the files" })), "aria-valuetext")).toBe("Step 1 of 5");
  // the pips inside are hidden from assistive technology
  expect(m.match(/aria-hidden="true"/g)).toHaveLength(3);
});

test("waiting, done, failed and canceled each have their sentence", () => {
  const text = (p: StepTrackProps) => attr(bar(html(p)), "aria-valuetext");
  expect(text({ step: -1, label: "Start" })).toBe("Waiting");
  expect(text({ step: 3, label: "Start" })).toBe("All steps done");
  expect(text({ step: 1, end: "failed", label: "Start" })).toBe("Step 2 of 3 failed");
  expect(text({ step: 2, end: "canceled", label: "Start" })).toBe("Step 3 of 3 canceled");
});

test("a track that only shows work goes on is an indeterminate progress bar: its name, no value, no tooltip", () => {
  const m = html({ step: 2, label: "Check the game files", indeterminate: true });
  const b = bar(m);
  expect(root(m)).toBe(b);
  expect(attr(b, "aria-label")).toBe("Check the game files");
  for (const a of ["aria-valuenow", "aria-valuetext", "aria-valuemax", "title"]) expect(b).not.toContain(a);
});

test("a flow's track stands at the running step, between two steps at the next one, and past the end when none is left", () => {
  const steps = (...states: string[]) => ({ steps: states.map((state) => ({ state })) });
  expect(flowStepAt(steps("running", "pending", "pending"))).toBe(0);
  expect(flowStepAt(steps("done", "done", "running", "pending"))).toBe(2);
  expect(flowStepAt(steps("done", "pending", "pending"))).toBe(1);
  expect(flowStepAt(steps("done", "done"))).toBe(2);
  expect(flowStepAt(steps())).toBe(0);
});

test("an indeterminate track that is told how far the work is gives that as its value (0 to 100)", () => {
  const b = bar(html({ step: 1, label: "Cook mods", indeterminate: true, percent: 55 }));
  expect(attr(b, "aria-valuenow")).toBe("55");
  expect(attr(b, "aria-valuemin")).toBe("0");
  expect(attr(b, "aria-valuemax")).toBe("100");
  expect(b).not.toContain("aria-valuetext");
  expect(b).not.toContain("title=");
  expect(attr(bar(html({ step: 0, label: "Cook mods", indeterminate: true, percent: 140 })), "aria-valuenow")).toBe("100");
});

const I18N = join(import.meta.dir, "../src/i18n");
const read = (tag: string) => JSON.parse(readFileSync(join(I18N, `${tag}.json`), "utf8"));
const KEYS = { stepOf: ["n", "count"], stepWaiting: [], stepFailed: ["n", "count"], stepCanceled: ["n", "count"], stepsDone: [] };

test("the sentences are translated", () => {
  registerLocale("de", read("de"));
  registerLocale("ja", read("ja"));
  setLanguage("de");
  expect(attr(bar(html({ step: 1, label: "Kiln" })), "aria-valuetext")).toBe("Schritt 2 von 3");
  setLanguage("ja");
  expect(attr(bar(html({ step: 0, label: "Kiln" })), "aria-valuetext")).toBe("ステップ 1/3");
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
