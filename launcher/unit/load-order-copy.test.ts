// Copy mod list on /mods/order (pages/mods/LoadOrder.tsx): plain-text mod list in exact load order for bug reports,
// plus clipboard write and confirmation/error handling.
import { afterEach, beforeEach, expect, test } from "bun:test";
import type { ModKind, ResolvePreview } from "../src/api/commands";
import { setLanguage } from "../src/i18n";
import { copyLoadOrder, formatModList } from "../src/pages/mods/LoadOrder";
import type { ModRow } from "../src/shell/mods";
import { useToasts } from "../src/ui/Toast";

beforeEach(() => {
  setLanguage("en");
  useToasts.setState({ items: [] });
});
afterEach(() => {
  setLanguage("en");
  useToasts.setState({ items: [] });
});

function row(over: Partial<ModRow> & { id: string; name: string; kind: ModKind | null }): ModRow {
  return {
    key: over.found ? `found:${over.found.path}` : `${over.kind}/${over.id}`,
    version: "1.0.0",
    on: true,
    entry: over.found ? null : { id: over.id, version: over.version ?? "1.0.0", hash: "kdh1:a", enabled: over.on ?? true },
    lib: null,
    found: null,
    note: null,
    wontRun: null,
    changed: null,
    withWorld: false,
    staysOff: false,
    ...over,
  };
}

test("formatModList orders mods by load order with name, version, loader, and status", () => {
  const rows: ModRow[] = [
    row({ kind: "native", id: "fps-unlock", name: "FPS Unlock", version: "1.2.0" }),
    row({ kind: "native", id: "early-fix", name: "Early Fix", version: "0.4.0" }),
    row({ kind: "shroudforge", id: "building-tools", name: "Building Tools", version: "0.35.3" }),
    row({ kind: "eml", id: "unified-tweaks", name: "Unified Tweaks Live", version: "2.4.1" }),
    row({ kind: "native", id: "boot-patch", name: "Boot Patch", version: "0.9.0" }),
    // Deliberately reversed vs preview.kiln.order so we prove resolved load order wins over list order
    row({ kind: "kiln", id: "more-altars", name: "More Flame Altars", version: "0.5.9" }),
    row({ kind: "kiln", id: "auto-loot", name: "Kiln Auto Loot", version: "0.2.33" }),
    row({ kind: "kiln", id: "world-helper", name: "World Helper", version: "0.1.0", withWorld: true }),
    row({ kind: "native", id: "world-nat", name: "World Native", version: "0.2.0" }),
    row({ kind: "native", id: "placed-nat", name: "Placed Native", version: "0.5.0" }),
    row({
      kind: "shroudforge", id: "hand-mod", name: "Hand Mod", version: null, on: false,
      found: { path: "mods/HandMod", kind: "shroudforge", id: null, name: "Hand Mod", version: null, state: "loads", reason: "" },
    }),
    row({ kind: "native", id: "old-native", name: "Old Native", version: "0.8.0", wontRun: "requires kiln >=0.2.0-dev.31.1" }),
    row({ kind: "kiln", id: "disabled-mod", name: "Disabled Mod", version: "3.0.0", on: false }),
  ];

  const preview: ResolvePreview = {
    side: "client",
    kiln: { order: ["auto-loot", "more-altars"], rejected: [] },
    withWorld: ["world-helper"],
    warnings: [],
    native: [
      { id: "fps-unlock", version: "1.2.0", phase: "dllmain", enabled: true, reason: null },
      { id: "early-fix", version: "0.4.0", phase: "early", enabled: true, reason: null },
      { id: "boot-patch", version: "0.9.0", phase: "boot", enabled: true, reason: null },
      { id: "world-nat", version: "0.2.0", phase: "world", enabled: true, reason: null },
      { id: "placed-nat", version: "0.5.0", phase: "boot", enabled: true, reason: "placed in game folder" },
      { id: "old-native", version: "0.8.0", phase: "early", enabled: false, reason: "requires kiln >=0.2.0-dev.31.1" },
    ],
  };

  const text = formatModList({ profileName: "Survival Main", side: "client", rows, preview });
  expect(text).toBe([
    "Profile: Survival Main (client)",
    "",
    "In the proxy, before Kiln:",
    "1. FPS Unlock 1.2.0 [Native] (enabled)",
    "",
    "As Kiln starts:",
    "1. Early Fix 0.4.0 [Native] (enabled)",
    "",
    "Kiln's plugins:",
    "- Unified Tweaks Live 2.4.1 [EML] (enabled)",
    "- Building Tools 0.35.3 [ShroudForge] (enabled)",
    "",
    "After the plugins:",
    "1. Boot Patch 0.9.0 [Native] (enabled)",
    "",
    "At the main menu:",
    "1. Kiln Auto Loot 0.2.33 [Kiln] (enabled)",
    "2. More Flame Altars 0.5.9 [Kiln] (enabled)",
    "",
    "With your world:",
    "- World Helper 0.1.0 [Kiln] (enabled)",
    "1. World Native 0.2.0 [Native] (enabled)",
    "",
    "From the game folder:",
    "- Placed Native 0.5.0 [Native] (enabled, placed by Kiln)",
    "- Hand Mod [ShroudForge] (enabled, game folder)",
    "",
    "On, but not loading:",
    "- Old Native 0.8.0 [Native] (enabled, not loading: requires kiln >=0.2.0-dev.31.1)",
    "",
    "Off:",
    "- Disabled Mod 3.0.0 [Kiln] (disabled)",
    "",
  ].join("\n"));
});

test("formatModList uses server headings, handles missing version/profile name, and stays English in other locales", () => {
  setLanguage("pl");
  const rows: ModRow[] = [
    row({ kind: "kiln", id: "server-mod", name: "Server Mod", version: null }),
    row({ kind: "kiln", id: "rejected-mod", name: "Rejected Mod", version: "1.0.0" }),
  ];
  const preview: ResolvePreview = {
    side: "server",
    kiln: { order: ["server-mod"], rejected: [{ id: "rejected-mod", dir: "rejected-mod", state: "Skipped", reason: "client only" }] },
    withWorld: [],
    warnings: [],
    native: [],
  };
  const text = formatModList({ profileName: "  ", side: "server", rows, preview });
  expect(text).toBe([
    "Mod list (server)",
    "",
    "When the server world starts:",
    "1. Server Mod [Kiln] (enabled)",
    "",
    "On, but not loading:",
    "- Rejected Mod 1.0.0 [Kiln] (enabled, not loading: client only)",
    "",
  ].join("\n"));
});

test("formatModList returns empty string when a profile has no mods", () => {
  expect(formatModList({ profileName: "Empty", side: "client", rows: [], preview: null })).toBe("");
});

test("copyLoadOrder writes to the clipboard, confirms with toast, and reports failures", async () => {
  let written = "";
  const ok = await copyLoadOrder("Profile: P (client)\n", 2, async (s) => { written = s; });
  expect(ok).toBe(true);
  expect(written).toBe("Profile: P (client)\n");
  expect(useToasts.getState().items[0]?.kind).toBe("ok");
  expect(useToasts.getState().items[0]?.title).toBe("Mod list copied");
  expect(useToasts.getState().items[0]?.detail).toBe("2 mods copied to the clipboard.");

  useToasts.setState({ items: [] });
  expect(await copyLoadOrder("Profile: P (client)\n", 1, async () => {})).toBe(true);
  expect(useToasts.getState().items[0]?.detail).toBe("1 mod copied to the clipboard.");

  useToasts.setState({ items: [] });
  const noClip = await copyLoadOrder("Profile: P (client)\n", 1, null);
  expect(noClip).toBe(false);
  expect(useToasts.getState().items[0]?.kind).toBe("err");
  expect(useToasts.getState().items[0]?.title).toBe("Could not copy the mod list");

  useToasts.setState({ items: [] });
  const failed = await copyLoadOrder("Profile: P (client)\n", 1, async () => { throw new Error("denied"); });
  expect(failed).toBe(false);
  expect(useToasts.getState().items[0]?.kind).toBe("err");
  expect(useToasts.getState().items[0]?.title).toBe("Could not copy the mod list");
});

test("formatModList uses server native rejection reason and collapses newlines in names, versions, and reasons", () => {
  const rows: ModRow[] = [
    row({
      kind: "native",
      id: "client-only-nat",
      name: "Client\nNative",
      version: "1.0.0\nbeta",
      note: null,
      wontRun: null,
    }),
    row({
      kind: "kiln",
      id: "blank-name-id",
      name: "   \n  ",
      version: "  ",
      note: { text: "Ignored", tone: "warn", title: "line one\r\nline two" },
    }),
  ];
  const preview: ResolvePreview = {
    side: "server",
    kiln: { order: [], rejected: [] },
    withWorld: [],
    warnings: [],
    native: [
      { id: "client-only-nat", version: "1.0.0", phase: "boot", enabled: false, reason: "client only\nnot on server" },
    ],
  };
  const text = formatModList({ profileName: "My\nProfile", side: "server", rows, preview });
  expect(text).toBe([
    "Profile: My Profile (server)",
    "",
    "On, but not loading:",
    "- Client Native 1.0.0 beta [Native] (enabled, not loading: client only not on server)",
    "- blank-name-id [Kiln] (enabled, not loading: line one line two)",
    "",
  ].join("\n"));
});

test("copyLoadOrder treats navigator.clipboard without writeText function as unavailable", async () => {
  const orig = globalThis.navigator;
  Object.defineProperty(globalThis, "navigator", { value: { clipboard: {} }, configurable: true });
  try {
    expect(await copyLoadOrder("Profile: P (client)\n", 1)).toBe(false);
    expect(useToasts.getState().items[0]?.kind).toBe("err");
    expect(useToasts.getState().items[0]?.title).toBe("Could not copy the mod list");
    expect(useToasts.getState().items[0]?.detail).toBe("No clipboard is available here.");
  } finally {
    Object.defineProperty(globalThis, "navigator", { value: orig, configurable: true });
  }
});
