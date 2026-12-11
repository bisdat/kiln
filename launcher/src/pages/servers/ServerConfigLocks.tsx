// "Locked for players" while the server is stopped (docs/kiln/server-locked-settings.md): the same page as a running server's
// (admin/pages/ConfigLocksPanel.tsx), built from the server's files, since nothing answers `config_locks`: the schema
// snapshots in its kiln/config/.schema (with whether a values file exists beside each), and the rules in
// kiln/config/locked-settings.json (no file: no rules). A switch writes the rules with the launcher's own config_set
// (value tokens only, comments kept; the file is made when it is missing); they apply at the next start.
import { useMutation, useQuery, useQueryClient } from "@tanstack/react-query";
import { useMemo } from "react";
import * as api from "../../api/commands";
import type { ConfigTarget } from "../../api/commands";
import { assembleOffline, LOCK_FILE, parseRules, ruleWrites, type LockRules, type OfflineSnapshot, type OwnConfig } from "../../admin/configLocks";
import { ConfigLocksPanel } from "../../admin/pages/ConfigLocksPanel";
import { useT } from "../../i18n";
import { EmptyState, Skeleton, errorText, toast } from "../../ui";
import { useOwnSettings } from "./ownSettings";

interface Model {
  rules: LockRules;
  /** The server's mods (lower-case id -> name). */
  names: Map<string, string>;
  snapshots: OfflineSnapshot[];
  /** Why the rules could not be read (a lock file with a syntax error); the rules are then none. */
  error: string | null;
}

/** The server's files as the page's model: every Kiln schema snapshot (its values file or its defaults) and the lock file. */
async function readModel(target: ConfigTarget, id: string): Promise<Model> {
  const [list, mods, lock] = await Promise.all([
    api.configList(target),
    api.serverMods(id).catch(() => []),
    api.configRead(target, LOCK_FILE).catch((e: unknown) => ((e as { code?: string })?.code === "not_found" ? null : Promise.reject(e))),
  ]);
  const names = new Map(mods.map((m) => [m.id.toLowerCase(), m.name || m.id] as const));
  const read = await Promise.all(list.filter((f) => f.kind === "kiln" && f.hasSchema).map(async (f): Promise<OfflineSnapshot | null> => {
    const doc = await api.configRead(target, f.file).catch(() => null);
    return doc?.schema ? { schema: doc.schema, hasFile: f.modified !== null, modName: names.get(doc.schema.mod.toLowerCase()) ?? null } : null;
  }));
  const syntax = lock && lock.values == null ? lock.errors[0]?.message ?? null : null;
  return { rules: parseRules(lock?.values), names, snapshots: read.filter((x): x is OfflineSnapshot => x !== null), error: syntax };
}

export function ServerConfigLocks({ id }: { id: string }) {
  const t = useT();
  const qc = useQueryClient();
  const target = useMemo<ConfigTarget>(() => ({ server: id }), [id]);
  const key = ["server_config_locks", id] as const;
  const model = useQuery({ queryKey: key, queryFn: () => readModel(target, id) });
  const own = useOwnSettings(id);
  const rules = model.data?.rules;
  const configs = useMemo(() => (model.data ? assembleOffline(model.data.rules, model.data.snapshots) : []), [model.data]);
  const refresh = () => qc.invalidateQueries({ queryKey: key });

  const change = useMutation({
    mutationFn: async (v: { next: LockRules; says: string }) => {
      for (const w of ruleWrites(rules!, v.next)) await api.configSet(target, LOCK_FILE, w.path, w.value);
      return v.says;
    },
    onSuccess: (says) => toast.ok(says),
    onError: (e) => toast.error(e),
    // what the files hold now, whether or not every write went through
    onSettled: () => refresh(),
  });
  const useMine = useMutation({
    mutationFn: (c: OwnConfig) => own!.copy(c).then(() => c),
    onSuccess: (c) => toast.ok(t("admin.locks.copied", { id: c.id })),
    onError: (e) => toast.error(e),
    onSettled: () => refresh(),
  });

  if (model.isLoading) return <Skeleton lines={4} />;
  if (model.error) return <EmptyState title={t("admin.locks.cantRead")} hint={errorText(model.error)} />;
  if (!model.data || !rules) return null;
  return (
    <ConfigLocksPanel rules={rules} configs={configs} stopped busy={change.isPending || useMine.isPending} error={model.data.error}
      modNames={model.data.names} own={own?.configs} onUseMine={own ? (c) => useMine.mutate(c) : undefined} onChange={(next, says) => change.mutate({ next, says })} />
  );
}
