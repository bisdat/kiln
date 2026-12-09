// pages/AboutPage.tsx + CREDITS.md: every table row in CREDITS.md must parse to a unique React key (r.project)
// and markdown table headers (such as the Translations table header) must never render as credit entries.
import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { afterEach, beforeEach, expect, spyOn, test } from "bun:test";
import { readFileSync } from "node:fs";
import { resolve } from "node:path";
import { createElement } from "react";
import { renderToStaticMarkup } from "react-dom/server";
import { setLanguage } from "../src/i18n";
import AboutPage, { parseCredits } from "../src/pages/AboutPage";

beforeEach(() => setLanguage("en"));
afterEach(() => setLanguage("en"));

test("parseCredits produces unique React keys and skips every markdown table header", () => {
  const md = readFileSync(resolve(import.meta.dir, "../../CREDITS.md"), "utf8");
  const { rows, notes } = parseCredits(md);

  expect(rows.length).toBeGreaterThan(40);
  const seenProjects = new Set<string>();
  const duplicateProjects: string[] = [];
  for (const row of rows) {
    if (seenProjects.has(row.project)) duplicateProjects.push(row.project);
    seenProjects.add(row.project);
  }
  expect(duplicateProjects).toEqual([]);
  expect(rows.map((r) => r.project)).not.toContain("Project");
  expect(rows.map((r) => r.project)).not.toContain("Language");
  expect(rows.some((r) => r.project === "Town Portals (town-portals-enshrouded, render textures) 2.0.4")).toBe(true);
  expect(rows.some((r) => r.project === "Town Portals (town-portals-enshrouded, world faces) 2.0.4")).toBe(true);
  expect(rows.some((r) => r.project === "Town Portals 2.0.4")).toBe(true);
  expect(rows.some((r) => r.who === "Felix Wang (felix-windsor)")).toBe(true);
  expect(rows.some((r) => r.who === "baejungsim591")).toBe(true);
  expect(new Set(notes).size).toBe(notes.length);
});

test("AboutPage renders CREDITS.md without table header rows or console errors", () => {
  const qc = new QueryClient({ defaultOptions: { queries: { retry: false } } });
  const errSpy = spyOn(console, "error").mockImplementation(() => {});
  try {
    const html = renderToStaticMarkup(
      createElement(QueryClientProvider, { client: qc }, createElement(AboutPage)),
    );
    const errors = errSpy.mock.calls.map((args) => args.map(String).join(" "));
    expect(errors).toEqual([]);
    expect(html).toContain("ShroudForge");
    expect(html).toContain("sdfox945");
    expect(html).toContain("Felix Wang (felix-windsor)");
    expect(html).toContain("baejungsim591");
    expect(html).not.toContain(">Language</span><span class=\"k-muted\" style=\"font-size:15px\">Translator</span>");
  } finally {
    errSpy.mockRestore();
    qc.clear();
  }
});
