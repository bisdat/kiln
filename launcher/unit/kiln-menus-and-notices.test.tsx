// The player's setting "Show Kiln in the game's menus and notices" (accessibility; kiln.json "ui": {"kilnMenusAndNotices": false}
// makes Kiln quiet: its own "Mods" entry in the game's main menu and pause menu, its line in the main menu's footer and its
// What's new window go; what the player has to act on still shows). Kiln.Ui reads it with the rest of the "ui" section, native:
// no restart. The launcher shows it in Settings > Game & Kiln > Kiln in the game: a switch, on by default, with one line of
// help, saved to kiln.json by config_kiln_set (the backend's own test: launcher/src-tauri/src/commands/config.rs).
import { expect, test } from "bun:test";
import { readFileSync } from "node:fs";
import { join } from "node:path";
import { renderToStaticMarkup } from "react-dom/server";
import type { ConfigDocument, SchemaSnapshot } from "../src/api/commands";
import { mockInvoke } from "../src/api/mock";
import snapshot from "../src/data/kiln-json.snapshot.json";
import { KILN_GAME_PATHS, buildIndex, kilnGroupOf, kilnLabels, kilnSchema } from "../src/pages/settings/searchIndex";
import { commentHead, SchemaForm } from "../src/ui/SchemaForm";
import { search, type SettingsCtx } from "../src/pages/settings/model";

const schema = snapshot as unknown as SchemaSnapshot;
const PATH = "ui.kilnMenusAndNotices";
const LABEL = "Show Kiln in the game's menus and notices";

test("the snapshot offers the switch: a boolean, on by default, applied without a restart, in Kiln in the game", () => {
  const e = schema.entries.find((x) => x.path === PATH);
  expect(e).toBeDefined();
  expect([e!.type, e!.default, e!.requiresRestart]).toEqual(["bool", true, false]);
  expect(kilnGroupOf(PATH)).toBe("kiln");
  expect(kilnSchema(schema, "kiln").entries.map((x) => x.path)).toContain(PATH);
  expect(KILN_GAME_PATHS).toContain(PATH);
  expect(kilnLabels()[PATH]).toBe(LABEL);
});

test("its one line of help says what it hides; the rest says what stays, that mods keep working and where to turn it back on", () => {
  const e = schema.entries.find((x) => x.path === PATH)!;
  expect(commentHead(e.comment!, LABEL)).toBe("Turn off to hide Kiln's Mods entry, footer line and What's new window.");
  for (const part of ["main menu and the pause menu", "Your mods keep working", "anything you need to act on still shows", "did not start", "broken install",
    "crash or overlay warning", "Insert", "Turn it back on here"]) expect(e.comment).toContain(part);
});

test("the key and its meaning are Kiln.Ui's own (UiPlayerLook.cs reads and writes it in the ui section; on unless a boolean false; the old key is gone)", () => {
  const managed = readFileSync(join(import.meta.dirname, "..", "..", "managed", "services", "Kiln.Ui", "UiPlayerLook.cs"), "utf8");
  expect(managed).toContain('Bool("kilnMenusAndNotices", d.KilnMenusAndNotices)');
  expect(managed).toContain('("kilnMenusAndNotices", s.KilnMenusAndNotices ? "true" : "false"');
  expect(PATH.split(".")[0]).toBe("ui");
  expect(schema.entries.map((x) => x.path)).not.toContain("ui.kilnMenu" + "Entry");  // the switch's first name, never released
});

test("the form shows a switch, on until kiln.json says off, named in plain words", () => {
  const noop = () => {};
  const group = kilnSchema(schema, "kiln", new Set([`kj:${PATH}`]));
  expect(group.entries.map((e) => e.path)).toEqual([PATH]);
  const on = renderToStaticMarkup(<SchemaForm schema={group} values={{}} onChange={noop} labels={kilnLabels()} />);
  expect(on).toContain(`>${LABEL.replace("'", "&#x27;")}</label>`);
  expect(on).toContain('role="switch"');
  expect(on).toContain(`aria-label="${PATH}"`);
  expect(on).toContain("Your mods keep working");
  expect(on).toContain("What&#x27;s new window");
  // an entry the file does not have shows its default: on
  expect(on).toContain('checked=""');
  const off = renderToStaticMarkup(<SchemaForm schema={group} values={{ ui: { kilnMenusAndNotices: false } }} onChange={noop} labels={kilnLabels()} />);
  expect(off).not.toContain('checked=""');
});

test("Settings finds it by what a player would type: hide, menu, notices, Mods entry, footer, What's new, Kiln", () => {
  const ctx: SettingsCtx = { info: undefined, dist: "direct", nexus: false, crucible: false, tauri: false, client: true, schema, values: {}, festive: false };
  const items = buildIndex(ctx);
  for (const q of ["hide kiln", "game's menus", "notices", "mods entry", "footer", "what's new", "ui.kilnMenusAndNotices", "pause menu"])
    expect(search(items, q).map((i) => i.id)).toContain(`kj:${PATH}`);
  const hit = items.find((i) => i.id === `kj:${PATH}`)!;
  expect([hit.section, hit.group, hit.label]).toEqual(["game", "kiln", LABEL]);
});

test("the switch is saved to kiln.json and read back; Reset takes the key out (the backend's own test: src-tauri commands/config.rs)", async () => {
  const set = async (value: unknown) => mockInvoke<ConfigDocument>("config_kiln_set", { gameId: "client-steam", path: PATH, value });
  const ui = (d: ConfigDocument) => (d.values as { ui?: Record<string, unknown> }).ui ?? {};
  expect(ui(await mockInvoke<ConfigDocument>("config_kiln_read", { gameId: "client-steam" })).kilnMenusAndNotices).toBeUndefined();
  const off = await set(false);
  expect(ui(off).kilnMenusAndNotices).toBe(false);
  expect(JSON.parse(off.text).ui.kilnMenusAndNotices).toBe(false);
  expect(off.errors).toEqual([]);
  expect(ui(await mockInvoke<ConfigDocument>("config_kiln_read", { gameId: "client-steam" })).kilnMenusAndNotices).toBe(false);
  expect(ui(await set(true)).kilnMenusAndNotices).toBe(true);
  const reset = await mockInvoke<ConfigDocument>("config_kiln_reset", { gameId: "client-steam", path: PATH });
  expect(ui(reset).kilnMenusAndNotices).toBeUndefined();
});
