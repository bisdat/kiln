// (0.2.0-dev.32.37) The players' pack picker (pages/servers/playersPack.ts): which Library mods it offers and in what order.
import { describe, expect, test } from "bun:test";
import type { LibraryEntry, LibraryVersion } from "../src/api/commands";
import { clientOnly, pickRows } from "../src/pages/servers/playersPack";

const v = (version: string, side: LibraryVersion["side"]): LibraryVersion => ({ version, hash: "kdh1:" + version, side } as LibraryVersion);
const e = (kind: LibraryEntry["kind"], id: string, name: string, side: LibraryVersion["side"] = "both"): LibraryEntry => ({ kind, id, name, versions: [v("1.0.0", side)] });

describe("players' pack picker", () => {
  const lib = [
    e("kiln", "zeta-loot", "Zeta Loot"),
    e("kiln", "hud-plus", "HUD Plus", "client"),
    e("kiln", "isle-icons", "Isle Icons"),
    e("plugin", "fov", "Wide FOV", null),
    e("kiln", "pack.ember", "Ember (pack layer)"),
    e("kiln", "local.p1", "My changes"),
    { kind: "kiln", id: "gone", name: "Gone", versions: [] },
  ] as LibraryEntry[];

  test("client-only mods are a kind no server takes or a copy made for the game client", () => {
    expect(clientOnly(lib[1])).toBe(true);
    expect(clientOnly(lib[3])).toBe(true);
    expect(clientOnly(lib[0])).toBe(false);
  });

  test("offers what the server does not run, client-only first, never pack or player layers", () => {
    const rows = pickRows(lib, [{ kind: "kiln", id: "isle-icons" }]);
    expect(rows.map((r) => r.id)).toEqual(["hud-plus", "fov", "zeta-loot"]);
  });

  test("filters by name or id", () => {
    expect(pickRows(lib, [], "fov").map((r) => r.id)).toEqual(["fov"]);
    expect(pickRows(lib, [], "loot").map((r) => r.id)).toEqual(["zeta-loot"]);
  });
});
