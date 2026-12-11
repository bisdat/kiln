// "Locked for players" while the server runs: `config_locks` (the rules, every config the server can lock, its decisions)
// and a switch writes the rules with `config_set` on Kiln's own config "locked-settings" (paths lockAll, lock, unlock;
// Kiln checks them and applies them at once, and sends the new locks to the players who are connected). The panel is
// ConfigLocksPanel; "Use my settings" is the host's (AdminHost.useOwnSettings: the launcher copies the player's own client
// config to the server; Kilnwarden has none).
import { useQueryClient } from "@tanstack/react-query";
import { useMemo, useState } from "react";
import { adminHost, invalidateAdmin, useAdminCaller, useAdminQuery, type AdminOwnSettings } from "../../api/admin";
import type { ServerId } from "../../api/shared";
import { useT } from "../../i18n";
import { useServerId } from "../common";
import { LOCK_CONFIG_ID, ruleWrites, type ConfigLocksView, type LockRules, type OwnConfig } from "../configLocks";
import type { KilnMod } from "../types";
import { Skeleton, toastError, toastOk } from "../ui";
import { ConfigLocksPanel } from "./ConfigLocksPanel";

const noOwnSettings = (_serverId: ServerId): AdminOwnSettings | undefined => undefined;

export function ConfigLocksLive({ mods }: { mods?: KilnMod[] }) {
  const t = useT();
  const id = useServerId();
  const qc = useQueryClient();
  const call = useAdminCaller();
  const view = useAdminQuery<ConfigLocksView>("config_locks", {}, { refetchInterval: 10_000 });
  const own = (adminHost().useOwnSettings ?? noOwnSettings)(id);
  const [busy, setBusy] = useState(false);
  // what the server was given a copy of this session: it reads a new snapshot within a few seconds, so the offer waits
  const [copied, setCopied] = useState<ReadonlySet<string>>(new Set());
  const v = view.data;
  const rules = useMemo<LockRules>(() => ({ lockAll: !!v?.lockAll, lock: v?.lock ?? [], unlock: v?.unlock ?? [] }), [v]);
  const names = useMemo(() => new Map((mods ?? []).map((m) => [m.id.toLowerCase(), m.name] as const)), [mods]);
  const offers = useMemo(() => (own?.configs ?? []).filter((c) => !copied.has(c.id)), [own, copied]);
  const refresh = () => invalidateAdmin(qc, id, ["config_locks", "config_list"]);

  const change = async (next: LockRules, says: string) => {
    const writes = ruleWrites(rules, next);
    if (!writes.length) return;
    setBusy(true);
    try {
      for (const w of writes) await call("config_set", { id: LOCK_CONFIG_ID, path: w.path, value: w.value });
      toastOk(says);
    } catch (e) {
      toastError(e);
    } finally {
      // the page shows what the server holds now, whether or not every write went through
      await refresh();
      setBusy(false);
    }
  };

  const useMine = async (c: OwnConfig) => {
    if (!own) return;
    setBusy(true);
    try {
      await own.copy(c);
      setCopied((s) => new Set(s).add(c.id));
      toastOk(t("admin.locks.copied", { id: c.id }), t("admin.locks.copiedLater"));
      window.setTimeout(() => void refresh(), 6_000);
    } catch (e) {
      toastError(e);
    } finally {
      await refresh();
      setBusy(false);
    }
  };

  if (view.error) return <div className="k-error-text">{view.error.message}</div>;
  if (!v) return <Skeleton lines={4} />;
  return (
    <ConfigLocksPanel rules={rules} configs={v.configs} busy={busy} file={v.file} error={v.error} serving={v.serving} modNames={names}
      own={own ? offers : undefined} onUseMine={own ? (c) => void useMine(c) : undefined} onChange={(next, says) => void change(next, says)} />
  );
}
