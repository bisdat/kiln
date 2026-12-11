// "Use my settings" on a server's "Locked for players" page (docs/kiln/server-locked-settings.md): the player's own client
// configs, from the profile the game uses, and the copy of one of them to a server's config folder. A dedicated server never
// runs a mod's client part, so a client config such as Auto Loot's has nothing on it to lock; a copy of the player's file and
// its schema snapshot (config_copy) gives the server the settings and the settings' shape. Local servers only (a remote or
// rented server's folder is not on this PC). Also the launcher's AdminHost.useOwnSettings (api/adminTauri.ts).
import { useQueries, useQuery, useQueryClient } from "@tanstack/react-query";
import * as api from "../../api/commands";
import type { ConfigTarget } from "../../api/commands";
import { qk, useActiveProfile, useGame } from "../../api/hooks";
import type { AdminOwnSettings } from "../../api/admin";
import type { OwnConfig } from "../../admin/configLocks";
import { useServer } from "./serverApi";

/** The player's client configs (Kiln's, with a schema snapshot of kind "client") of the active profile, and the copy to
 *  `serverId`. undefined for a server that is not on this PC, and while no profile is active. */
export function useOwnSettings(serverId: string): AdminOwnSettings | undefined {
  const qc = useQueryClient();
  const server = useServer(serverId);
  const { game } = useGame();
  const active = useActiveProfile(game?.id);
  const pid = active.data?.profileId ?? null;
  const local = server.data?.kind === "local" && !!server.data.dir;
  const on = local && !!pid;
  const from: ConfigTarget = { profile: pid ?? "" };
  const list = useQuery({ queryKey: qk.configs(from), queryFn: () => api.configList(from), enabled: on });
  const files = on ? (list.data ?? []).filter((f) => f.kind === "kiln" && f.hasSchema && !f.orphaned) : [];
  const docs = useQueries({ queries: files.map((f) => ({ queryKey: qk.config(from, f.file), queryFn: () => api.configRead(from, f.file) })) });
  const configs: OwnConfig[] = docs.flatMap((q, i) => {
    const s = q.data?.schema;
    return s && s.source === "kiln" && s.kind === "client" ? [{ file: files[i].file, id: s.id, mod: s.mod, entries: s.entries.length }] : [];
  });
  if (!on) return undefined;
  return {
    configs,
    copy: async (c) => {
      const to: ConfigTarget = { server: serverId };
      const doc = await api.configCopy(from, to, c.file, false);
      void qc.invalidateQueries({ queryKey: qk.configs(to) });
      void qc.invalidateQueries({ queryKey: qk.config(to, c.file) });
      return doc;
    },
  };
}
