// The mods a player extracted into the game folder (as mod pages say) that Kiln did not put there, whether each loads
// with the loaded profile and why, and the one action that helps (kiln_manage::found). The main list shows each as a row
// (pages/mods/MainList.tsx); Engines names the other loaders found next to the game.
import { useQuery } from "@tanstack/react-query";
import * as api from "../../api/commands";
import type { FoundReport, GameId, ModKind, ProfileId } from "../../api/commands";
import { GAME_POLL_MS, usePoll } from "../../api/hooks";
import { t } from "../../i18n";

/** The query key; profile saves and adds refresh every found_scan. */
export const foundKey = (gameId: GameId, profileId: ProfileId) => ["found_scan", gameId, profileId] as const;

export function useFound(gameId: GameId | null | undefined, profileId: ProfileId | null | undefined) {
  return useQuery({ queryKey: foundKey(gameId ?? "", profileId ?? ""), queryFn: () => api.foundScan(gameId!, profileId!), enabled: !!gameId && !!profileId, refetchInterval: usePoll(GAME_POLL_MS) });
}

/** (0.2.0-dev.32.37) Where each mod of the profile is installed in the game: "Open folder" opens it, and the kinds that write
 *  files next to enshrouded.exe get "Open game folder" (pages/mods/openFolder.ts). A profile save, a removal and an add refresh
 *  it, as they do found_scan. */
export const modFoldersKey = (gameId: GameId, profileId: ProfileId) => ["mod_folders", gameId, profileId] as const;

export function useModFolders(gameId: GameId | null | undefined, profileId: ProfileId | null | undefined) {
  return useQuery({ queryKey: modFoldersKey(gameId ?? "", profileId ?? ""), queryFn: () => api.modFolders(gameId!, profileId!), enabled: !!gameId && !!profileId, refetchInterval: usePoll(GAME_POLL_MS) });
}

/** The loaders line: "EML's own loader (dbghelp.dll) is in the game folder and loads its mods itself." */
export function loaderLine(r: FoundReport, kinds?: ModKind[]) {
  return r.loaders.filter((l) => l.kinds.some((k) => !kinds || kinds.includes(k)))
    .map((l) => t("profiles.gameFolder.loaderLine", { name: l.engine === "eml" ? "EML" : l.name, file: l.file }));
}
