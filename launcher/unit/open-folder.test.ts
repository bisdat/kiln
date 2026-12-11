// What a mod's "Open folder" opens (0.2.0-dev.32.37, HTR; src/pages/mods/openFolder.ts and libraryRowFolders in
// src/pages/servers/serverModsModel.ts): the mod's own folder in the game, else the Library copy; on a server, the copy in
// the server's mods folder, else the Library copy; "Open game folder" only for the kinds that write files there.
import { expect, test } from "bun:test";
import type { LibraryEntry, LibraryVersion, ModFolders, ServerMod } from "../src/api/commands";

const store = new Map<string, string>();
(globalThis as { localStorage?: unknown }).localStorage ??= {
  getItem: (k: string) => store.get(k) ?? null,
  setItem: (k: string, v: string) => void store.set(k, v),
  removeItem: (k: string) => void store.delete(k),
};
const F = await import("../src/pages/mods/openFolder");
const S = await import("../src/pages/servers/serverModsModel");

const GAME = "/games/Enshrouded";
const LIB = "/data/library/shroudforge/building-tools/1.2.0-abc";
const folders: ModFolders = {
  mods: [
    { kind: "shroudforge", id: "building-tools", installed: `${GAME}/mods/building-tools` },
    { kind: "shroudforge", id: "switched-off" },
    { kind: "kiln", id: "weather" },
  ],
  gameRootKinds: ["shroudforge", "eml", "native"],
};

test("a mod installed in the game opens its own folder there; the Library copy is the other item", () => {
  const o = F.folderOffer({ installed: F.installedIn(folders, "shroudforge", "building-tools"), library: LIB, gameFolder: F.gameFolderFor(folders, "shroudforge", GAME) });
  expect(o.open).toEqual({ path: `${GAME}/mods/building-tools`, library: false });
  expect(o.library).toBe(LIB);
  expect(o.gameFolder).toBe(GAME);
});

test("a mod not installed in the game opens the Library copy, and says so (library: true); no second item for the same folder", () => {
  // a Kiln mod runs from the Library in Z mode: no folder of its own
  const kiln = F.folderOffer({ installed: F.installedIn(folders, "kiln", "weather"), library: "/data/library/kiln/weather/1.0.0", gameFolder: F.gameFolderFor(folders, "kiln", GAME) });
  expect(kiln.open).toEqual({ path: "/data/library/kiln/weather/1.0.0", library: true });
  expect(kiln.library).toBeNull();
  expect(kiln.gameFolder).toBeNull();
  // switched off: listed without a folder
  const off = F.folderOffer({ installed: F.installedIn(folders, "shroudforge", "switched-off"), library: "/data/library/shroudforge/switched-off/1.0.0", gameFolder: F.gameFolderFor(folders, "shroudforge", GAME) });
  expect(off.open?.library).toBe(true);
  expect(off.gameFolder).toBe(GAME);
  // not in the profile at all, or the list not read yet
  expect(F.installedIn(folders, "shroudforge", "nothing")).toBeNull();
  expect(F.installedIn(undefined, "shroudforge", "building-tools")).toBeNull();
  expect(F.installedIn(folders, null, "building-tools")).toBeNull();
  // nothing installed and no Library copy: nothing to open
  expect(F.folderOffer({})).toEqual({ open: null, library: null, gameFolder: null });
});

test("a mod found in the game folder opens its game-relative folder under the game folder", () => {
  const o = F.folderOffer({ installed: "mods/Some Pack", base: GAME, gameFolder: F.gameFolderFor(folders, "eml", GAME) });
  expect(o.open).toEqual({ path: "mods/Some Pack", library: false, base: GAME });
  expect(o.gameFolder).toBe(GAME);
});

test("Open game folder is offered for the kinds the backend names, never for the others or before the list is read", () => {
  for (const k of ["shroudforge", "eml", "native"] as const) expect(F.gameFolderFor(folders, k, GAME)).toBe(GAME);
  for (const k of ["kiln", "greeneye", "set", "emf"] as const) expect(F.gameFolderFor(folders, k, GAME)).toBeNull();
  expect(F.gameFolderFor(undefined, "shroudforge", GAME)).toBeNull();
  expect(F.gameFolderFor(folders, null, GAME)).toBeNull();
  expect(F.gameFolderFor(folders, "shroudforge", "")).toBeNull();
});

// ---------------------------------------------------------------- a server

const ver = (version: string, folder: string): LibraryVersion => ({
  version, hash: `kdh1:${version}`, folder, imported: "2026-12-06T00:00:00Z", side: "both", clients: null, size: 1, source: null, manifestId: null, manifest: null,
});
const libEntry = (id: string, versions: LibraryVersion[], kind: LibraryEntry["kind"] = "kiln"): LibraryEntry => ({ kind, id, name: id, versions });
const onServer = (id: string, extra: Partial<ServerMod> = {}): ServerMod => ({
  id, version: "1.0.0", folder: id, enabled: true, source: { kind: "kiln", id, version: "1.0.0", hash: "kdh1:1.0.0" }, clients: null, state: null, kind: "kiln", ...extra,
});
const row = (id: string, servers: ServerMod[], kind: LibraryEntry["kind"] = "kiln") => {
  const entry = libEntry(id, [ver("1.0.0", `/data/library/${kind}/${id}/1.0.0`)], kind);
  return { entry, version: entry.versions[0], onServer: servers };
};

test("on a server, Open folder is the mod's copy in the server's mods folder; the Library copy is the other item", () => {
  const o = S.libraryRowFolders(row("weather", [onServer("weather")]), "/srv/enshrouded");
  expect(o.open).toEqual({ path: "kiln/mods/weather", library: false, base: "/srv/enshrouded" });
  expect(o.library).toBe("/data/library/kiln/weather/1.0.0");
  expect(o.gameFolder).toBeNull();
  // a native mod and an engine's mod are in their own folders; one switched off is in kiln/disabled
  expect(S.libraryRowFolders(row("lamp", [onServer("lamp", { kind: "native" })], "native"), "/srv/e").open?.path).toBe("kiln/native/lamp");
  expect(S.libraryRowFolders(row("sf", [onServer("sf", { kind: "shroudforge", enabled: false })], "shroudforge"), "/srv/e").open?.path).toBe("kiln/disabled/shroudforge/sf");
  // two copies (a folder and a .kiln): the one that is on
  const two = S.libraryRowFolders(row("weather", [onServer("weather", { folder: "weather.kiln", enabled: false }), onServer("weather")]), "/srv/e");
  expect(two.open?.path).toBe("kiln/mods/weather");
});

test("on a server, a mod that is not there, or a server whose folder is not on this PC, opens the Library copy", () => {
  const notThere = S.libraryRowFolders(row("weather", []), "/srv/enshrouded");
  expect(notThere.open).toEqual({ path: "/data/library/kiln/weather/1.0.0", library: true });
  expect(notThere.library).toBeNull();
  // a rented or remote server: no folder here (the pane passes null)
  const remote = S.libraryRowFolders(row("weather", [onServer("weather")]), null);
  expect(remote.open).toEqual({ path: "/data/library/kiln/weather/1.0.0", library: true });
  expect(remote.library).toBeNull();
  // an entry with no Library folder at all
  expect(S.libraryRowFolders({ entry: libEntry("x", []), version: null, onServer: [] }, "/srv/e").open).toBeNull();
});
