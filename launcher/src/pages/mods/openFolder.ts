// What a mod's "Open folder" opens (0.2.0-dev.32.37, HTR: a player could not find Building Tools' BuildingTools.ini, since
// Open folder showed the Library copy): the mod's own folder in the active game, where its settings and ini files are,
// else the Library copy (and the tooltip says so); the Library copy stays in the More menu as "Open library copy"; mods
// that write files next to enshrouded.exe also get "Open game folder". Pure, for the unit tests
// (unit/open-folder.test.ts). The folders come from the backend (mod_folders: a real folder below the game folder, never
// a path read from a manifest), so the window opens only a folder it was given or the game folder itself.
import type { ModFolders, ModKind } from "../../api/commands";

/** What the menu and the details panel offer for one mod. */
export interface FolderOffer {
  /** "Open folder": the folder it opens, and whether that is the Library copy because the mod has no folder of its own
   *  where it runs (the tooltip says which). Null: nothing to open (no Library copy either). */
  open: { path: string; library: boolean; base?: string } | null;
  /** "Open library copy": only when it is another folder than "Open folder" opens (else "Open folder" is it). */
  library: string | null;
  /** "Open game folder": the game folder, for a mod that writes its files there. */
  gameFolder: string | null;
}

export interface FolderInputs {
  /** The mod's own folder in the game (mod_folders `installed`), or on the server (its mods folder). */
  installed?: string | null;
  /** `installed` is relative to this folder (a mod found in the game folder: its game-relative path, the game folder as base). */
  base?: string;
  /** The Library folder of the version in use. */
  library?: string | null;
  /** The game folder, when this mod writes its files there; else null. */
  gameFolder?: string | null;
}

/** Open folder / Open library copy / Open game folder from where the mod is. */
export function folderOffer({ installed, base, library, gameFolder }: FolderInputs): FolderOffer {
  const own = installed || null;
  const lib = library || null;
  return {
    open: own ? { path: own, library: false, ...(base ? { base } : {}) } : lib ? { path: lib, library: true } : null,
    library: own && lib && lib !== own ? lib : null,
    gameFolder: gameFolder || null,
  };
}

/** A mod's own folder in the game, from mod_folders; null when it has none there (or the list is not read yet). */
export function installedIn(folders: ModFolders | undefined, kind: ModKind | null | undefined, id: string): string | null {
  if (!folders || !kind) return null;
  return folders.mods.find((m) => m.kind === kind && m.id === id)?.installed ?? null;
}

/** The game folder when mods of `kind` write their settings and ini files there (mod_folders `gameRootKinds`), else null. */
export function gameFolderFor(folders: ModFolders | undefined, kind: ModKind | null | undefined, gamePath: string): string | null {
  return folders && kind && gamePath && folders.gameRootKinds.includes(kind) ? gamePath : null;
}
