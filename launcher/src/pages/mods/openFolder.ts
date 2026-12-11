// What a mod's folder entries open (0.2.0-dev.32.37, HTR: a player could not find Building Tools' BuildingTools.ini, since
// Open folder showed the Library copy). "Open folder": the mod's own folder in the active game, where its settings and ini
// files are, only when it has one. "Open library copy": always, when the Library has a copy (HTR asked to keep it); when
// there is no folder in the game it is the one entry, and its tooltip says why. Only a Library copy that is the very folder
// "Open folder" opens is left out (no two entries for one folder). Mods that write files next to enshrouded.exe also get
// "Open game folder". Pure, for the unit tests (unit/open-folder.test.ts). The folders come from the backend (mod_folders:
// a real folder below the game folder, never a path read from a manifest), so the window opens only a folder it was given
// or the game folder itself.
import type { ModFolders, ModKind } from "../../api/commands";

/** What the menu and the details panel offer for one mod. */
export interface FolderOffer {
  /** "Open folder": the mod's own folder where it runs (`base`: the folder `path` is relative to). Null: it has none there
   *  (the game loads it from the Library, it is switched off and taken out, not activated yet, or not on the server). */
  open: { path: string; base?: string } | null;
  /** "Open library copy": the Library's copy, whenever there is one, except when it is the very folder "Open folder"
   *  opens. With no "Open folder" it is the only entry, and its tooltip says the mod has no folder of its own there. */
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
    open: own ? { path: own, ...(base ? { base } : {}) } : null,
    library: lib && !(own && !base && sameFolder(lib, own)) ? lib : null,
    gameFolder: gameFolder || null,
  };
}

/** Do two absolute folder paths name the same folder as written (a trailing separator aside; Windows: any case, either
 *  separator)? Only for leaving out a literal duplicate entry. */
function sameFolder(a: string, b: string): boolean {
  const win = /^[A-Za-z]:|^\\\\/.test(a) || /^[A-Za-z]:|^\\\\/.test(b);
  const norm = (p: string) => {
    const t = (win ? p.replace(/\//g, "\\") : p).replace(/[\\/]+$/, "");
    return win ? t.toLowerCase() : t;
  };
  return norm(a) === norm(b);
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
