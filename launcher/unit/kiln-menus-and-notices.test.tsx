// The player's setting "Show Kiln in the game's menus" (accessibility; kiln.json "ui": {"kilnMenuEntry": false} hides Kiln's own
// "Mods" entry in the game's main menu and pause menu; Kiln.Ui reads it with the rest of the "ui" section, native: no restart).
// The launcher shows it in Settings > Game & Kiln > Kiln in the game: a switch, on by default, with one line of help, saved to
// kiln.json by config_kiln_set (the backend's own test: launcher/src-tauri/src/commands/config.rs).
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
const PATH = "ui.kilnMenuEntry";
const LABEL = "Show Kiln in the game's menus";

test("the snapshot offers the switch: a boolean, on by default, applied without a restart, in Kiln in the game", () => {
  const e = schema.entries.find((x) => x.path === PATH);
  expect(e).toBeDefined();
  expect([e!.type, e!.default, e!.requiresRestart]).toEqual(["bool", true, false]);
  expect(kilnGroupOf(PATH)).toBe("kiln");
  expect(kilnSchema(schema, "kiln").entries.map((x) => x.path)).toContain(PATH);
  expect(KILN_GAME_PATHS).toContain(PATH);
  expect(kilnLabels()[PATH]).toBe(LABEL);
});

test("its one line of help says what it hides, that mods keep working and where to turn it back on", () => {
  const e = schema.entries.find((x) => x.path === PATH)!;
  expect(commentHead(e.comment!, LABEL)).toBe("Turn off to hide Kiln's Mods entry from the main menu and pause menu.");
  expect(e.comment).toContain("Your mods keep working");
  expect(e.comment).toContain("Insert");
  expect(e.comment).toContain("Turn it back on here");
});

test("the key and its meaning are Kiln.Ui's own (UiPlayerLook.cs reads and writes it in the ui section; on unless a boolean false)", () => {
  const managed = readFileSync(join(import.meta.dirname, "..", "..", "managed", "services", "Kiln.Ui", "UiPlayerLook.cs"), "utf8");
  expect(managed).toContain('Bool("kilnMenuEntry", d.KilnEntry)');
  expect(managed).toContain('("kilnMenuEntry", s.KilnEntry ? "true" : "false"');
  expect(PATH.split(".")[0]).toBe("ui");
});

test("the form shows a switch, on until kiln.json says off, named in plain words", () => {
  const noop = () => {};
  const group = kilnSchema(schema, "kiln", new Set([`kj:${PATH}`]));
  expect(group.entries.map((e) => e.path)).toEqual([PATH]);
  const on = renderToStaticMarkup(<SchemaForm schema={group} values={{}} onChange={noop} labels={kilnLabels()} />);
  expect(on).toContain(`>${LABEL.replace("'", "&#x27;")}</label>`);
  expect(on).toContain('role="switch"');
  expect(on).toContain('aria-label="ui.kilnMenuEntry"');
  expect(on).toContain("Your mods keep working");
  // an entry the file does not have shows its default: on
  expect(on).toContain('checked=""');
  const off = renderToStaticMarkup(<SchemaForm schema={group} values={{ ui: { kilnMenuEntry: false } }} onChange={noop} labels={kilnLabels()} />);
  expect(off).not.toContain('checked=""');
});

test("Settings finds it by what a player would type: hide, menu, Mods entry, Kiln", () => {
  const ctx: SettingsCtx = { info: undefined, dist: "direct", nexus: false, crucible: false, tauri: false, client: true, schema, values: {}, festive: false };
  const items = buildIndex(ctx);
  for (const q of ["hide kiln", "game's menus", "mods entry", "ui.kilnMenuEntry", "pause menu"])
    expect(search(items, q).map((i) => i.id)).toContain(`kj:${PATH}`);
  const hit = items.find((i) => i.id === `kj:${PATH}`)!;
  expect([hit.section, hit.group, hit.label]).toEqual(["game", "kiln", LABEL]);
});

test("the switch is saved to kiln.json and read back; Reset takes the key out (the backend's own test: src-tauri commands/config.rs)", async () => {
  const set = async (value: unknown) => mockInvoke<ConfigDocument>("config_kiln_set", { gameId: "client-steam", path: PATH, value });
  const ui = (d: ConfigDocument) => (d.values as { ui?: Record<string, unknown> }).ui ?? {};
  expect(ui(await mockInvoke<ConfigDocument>("config_kiln_read", { gameId: "client-steam" })).kilnMenuEntry).toBeUndefined();
  const off = await set(false);
  expect(ui(off).kilnMenuEntry).toBe(false);
  expect(JSON.parse(off.text).ui.kilnMenuEntry).toBe(false);
  expect(off.errors).toEqual([]);
  expect(ui(await mockInvoke<ConfigDocument>("config_kiln_read", { gameId: "client-steam" })).kilnMenuEntry).toBe(false);
  expect(ui(await set(true)).kilnMenuEntry).toBe(true);
  const reset = await mockInvoke<ConfigDocument>("config_kiln_reset", { gameId: "client-steam", path: PATH });
  expect(ui(reset).kilnMenuEntry).toBeUndefined();
});
