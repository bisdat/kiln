// "Locked for players" (src/admin/pages/ConfigLocksPanel.tsx), the part a page-less render shows: the Lock all switch, one
// row per mod with its switch (on, off or the third look "mixed") and its count, Kiln's own configs last, no row for the
// sync switches or the lock file, and "Use my settings" for the player's client configs the server lacks. Opening a mod,
// the entries, the hints and the writes a click makes: tests/admin-config-locks.spec.ts, tests/server-config-locks.spec.ts.
//   bun test unit/config-locks-panel.test.tsx
import { expect, test } from "bun:test";
import { renderToStaticMarkup } from "react-dom/server";
import { NO_RULES, type LockRules, type LockableConfig, type OwnConfig } from "../src/admin/configLocks";
import { ConfigLocksPanel } from "../src/admin/pages/ConfigLocksPanel";

function cfg(id: string, mod: string, kind: LockableConfig["kind"], entries: [string, boolean][], extra: Partial<LockableConfig> = {}): LockableConfig {
  return {
    id, mod, modName: null, kind, source: "running", sections: [],
    entries: entries.map(([path, synced]) => ({ path, type: "int", comment: null, synced, personal: null, locked: false, by: "none" as const })),
    ...extra,
  };
}
const WORLD: LockableConfig[] = [
  cfg("busy-hands", "busy-hands", "common", [["speed", false], ["pvp.damageFactor", false], ["pvp.enabled", true]], { modName: "Busy Hands" }),
  cfg("sky", "sky", "server", [["weather", false], ["clouds", false]]),
  cfg("chat", "kiln", "common", [["max", false]]),
  cfg("sync", "kiln", "common", [["sendContent", false]]),
  cfg("locked-settings", "kiln", "common", [["lockAll", false]]),
];
const rules = (r: Partial<LockRules>): LockRules => ({ ...NO_RULES, ...r });
const render = (r: LockRules, extra: Partial<Parameters<typeof ConfigLocksPanel>[0]> = {}) =>
  renderToStaticMarkup(<ConfigLocksPanel rules={r} configs={WORLD} onChange={() => { throw new Error("render must not write"); }} {...extra} />);

/** The switch of one row: its aria-label's words, and its state. */
const switches = (html: string) => [...html.matchAll(/<button[^>]*role="switch"[^>]*>/g)].map((m) => {
  const tag = m[0];
  return { label: /aria-label="([^"]*)"/.exec(tag)![1], checked: /aria-checked="([^"]*)"/.exec(tag)![1], disabled: tag.includes('disabled=""') };
});
const sw = (html: string, label: string) => switches(html).find((s) => s.label === label);

test("Lock all and one switch per mod, mods by name with Kiln's own last, no row for the sync switches or the lock file", () => {
  const html = render(NO_RULES);
  expect(switches(html).map((s) => s.label)).toEqual(["Lock all mod settings", "Lock Busy Hands", "Lock sky", "Lock kiln"]);
  expect(html).not.toContain("sendContent");
  expect(html).not.toContain("locked-settings");
  expect(html).toContain("Players on this server use the server’s values while they are connected; their own come back when they leave.");
});

test("no rules: Lock all is off, and a mod with a synced setting is mixed (the author's [Synced] is locked already)", () => {
  const html = render(NO_RULES);
  expect(sw(html, "Lock all mod settings")).toMatchObject({ checked: "false" });
  expect(sw(html, "Lock sky")).toMatchObject({ checked: "false" });
  expect(sw(html, "Lock Busy Hands")).toMatchObject({ checked: "mixed" });
  expect(html).toContain("1 of 3 locked");
  expect(html).toContain("0 of 2 locked");
  // the line over the list: every setting but not the sync switches or the lock file
  expect(html).toContain("1 of 6 settings locked");
});

test("Lock all: every mod's switch is on, Kiln's own is not (lockAll never reaches its settings)", () => {
  const html = render(rules({ lockAll: true }));
  expect(sw(html, "Lock all mod settings")).toMatchObject({ checked: "true" });
  expect(sw(html, "Lock Busy Hands")).toMatchObject({ checked: "true" });
  expect(sw(html, "Lock sky")).toMatchObject({ checked: "true" });
  expect(sw(html, "Lock kiln")).toMatchObject({ checked: "false" });
  expect(html).toContain("3 of 3 locked");
  expect(html).toContain("2 of 2 locked");
});

test("an unlocked mod under Lock all is off; one unlocked setting makes its mod mixed", () => {
  const off = render(rules({ lockAll: true, unlock: ["mod:sky"] }));
  expect(sw(off, "Lock sky")).toMatchObject({ checked: "false" });
  expect(sw(off, "Lock Busy Hands")).toMatchObject({ checked: "true" });
  const mixed = render(rules({ lockAll: true, unlock: ["sky:clouds"] }));
  expect(sw(mixed, "Lock sky")).toMatchObject({ checked: "mixed" });
  expect(mixed).toContain("1 of 2 locked");
});

test("a write under way: the switches wait; a lock file error and configs left out for size are said", () => {
  const html = render(NO_RULES, { busy: true, error: "line 2: expected a value", serving: { stateId: 3, configs: 2, skipped: ["huge-config"] } });
  for (const s of switches(html)) expect(s.disabled).toBe(true);
  expect(html).toContain("The lock file has an error");
  expect(html).toContain("line 2: expected a value");
  expect(html).toContain("huge-config");
  expect(html).toContain("2 configs sent to players now");
});

test("no configs: one plain line, no list", () => {
  const html = renderToStaticMarkup(<ConfigLocksPanel rules={NO_RULES} configs={[]} onChange={() => undefined} />);
  expect(html).toContain("No mod settings to lock");
  expect(html).not.toContain("ka-lock-mod");
});

test("a closed mod row has no Use my settings button: it sits in the open row, where the server lacks the config", () => {
  const own: OwnConfig[] = [{ file: "busy-hands-client.json", id: "busy-hands-client", mod: "busy-hands", entries: 4 }];
  // the offer sits in its mod's row once the row is open (a click: tests/server-config-locks.spec.ts); a closed row has none
  expect(render(NO_RULES, { own, onUseMine: () => undefined })).not.toContain("Use my settings");
  expect(render(NO_RULES)).not.toContain("Use my settings");
});
