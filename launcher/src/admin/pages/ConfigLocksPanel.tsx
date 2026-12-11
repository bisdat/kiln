// "Locked for players" on the server's Configs page (docs/kiln/server-locked-settings.md): the server owner locks every
// mod setting (one switch), then opens up the ones players may keep: per mod, per config, per setting. A locked setting
// runs with the server's value on every Kiln client while it is connected, read-only there; the player's own value comes
// back when they leave. Switches only, no values typed: the rules are the server's `locked-settings.json`
// (src/admin/configLocks.ts), which the page below this one writes with `config_set` (live) or the launcher's file editor
// (stopped). This component draws the rules and the configs it is given and says what a flip means (`onChange`); it
// reaches neither Kiln.Admin nor the launcher, so it is the same in Kilnwarden.
import { ChevronDown, ChevronRight, Lock, LockOpen } from "lucide-react";
import { useMemo, useState } from "react";
import { useT, type TFunction } from "../../i18n";
import {
  clickTarget, configState, decideAll, entryHints, entryName, groupByMod, lockCounts, modState, ownOffers, toggleAll, toggleConfig, toggleEntry,
  toggleMod, type ConfigLocksView, type LockBy, type LockRules, type LockableConfig, type LockableEntry, type OwnConfig, type SwitchState,
} from "../configLocks";
import { Banner, Button, EmptyState, TextInput, cx } from "../ui";

export interface ConfigLocksPanelProps {
  rules: LockRules;
  /** Every config the server can lock; the panel decides each entry again from `rules`, so a flip shows at once. */
  configs: LockableConfig[];
  /** A write is under way: the switches wait. */
  busy?: boolean;
  /** The server is stopped: only a client config's source ("from the server's file", "defaults") is worth saying. */
  stopped?: boolean;
  /** The lock file's path (shown small), and its error. */
  file?: string;
  error?: string | null;
  serving?: ConfigLocksView["serving"];
  /** The server's mods: names by id (lower case), for mods whose configs carry none; a mod here with no config on the
   *  server still gets "Use my settings" for the player's client configs of it. */
  modNames?: ReadonlyMap<string, string>;
  /** The player's own client configs (a launcher that has them), offered as "Use my settings" where the server lacks them. */
  own?: OwnConfig[];
  onUseMine?: (c: OwnConfig) => void;
  /** The new rules after a flip, and the words for its toast ("Busy Hands: locked"). */
  onChange: (next: LockRules, says: string) => void;
}

/** A switch with a third look: some of what it covers is locked (`aria-checked="mixed"`). A click on it locks. */
export function LockSwitch({ state, label, onClick, disabled, title }: { state: SwitchState; label: string; onClick: () => void; disabled?: boolean; title?: string }) {
  return (
    <button type="button" role="switch" aria-checked={state === "mixed" ? "mixed" : state === "on"} aria-label={label} title={title} disabled={disabled}
      className={cx("ka-sw", state)} onClick={onClick}>
      <span className="ka-sw-knob" aria-hidden />
    </button>
  );
}

function byWords(t: TFunction, by: LockBy): string {
  switch (by) {
    case "lockAll": return t("admin.locks.by.lockAll");
    case "mod": return t("admin.locks.by.mod");
    case "config": return t("admin.locks.by.config");
    case "entry": return t("admin.locks.by.entry");
    case "synced": return t("admin.locks.by.synced");
    case "never": return t("admin.locks.by.never");
    default: return t("admin.locks.by.none");
  }
}

const kindWords = (t: TFunction, kind: LockableConfig["kind"]) =>
  kind === "client" ? t("admin.locks.kindClient") : kind === "server" ? t("admin.locks.kindServer") : t("admin.locks.kindCommon");
const kindTip = (t: TFunction, kind: LockableConfig["kind"]) =>
  kind === "client" ? t("admin.locks.kindClientTip") : kind === "server" ? t("admin.locks.kindServerTip") : t("admin.locks.kindCommonTip");

export function ConfigLocksPanel({ rules, configs, busy, stopped, file, error, serving, modNames, own, onUseMine, onChange }: ConfigLocksPanelProps) {
  const t = useT();
  const [filter, setFilter] = useState("");
  const [open, setOpen] = useState<ReadonlySet<string>>(new Set());
  const decided = useMemo(() => decideAll(rules, configs), [rules, configs]);
  const offers = useMemo(() => ownOffers(own ?? [], decided, modNames?.keys()), [own, decided, modNames]);
  // a mod the server has whose only config is a client one the server lacks: listed for its "Use my settings"
  const groups = useMemo(() => {
    const gs = groupByMod(decided, modNames);
    for (const o of offers.missing)
      if (!gs.some((g) => g.mod.toLowerCase() === o.mod.toLowerCase()))
        gs.push({ mod: o.mod, name: o.modName || modNames?.get(o.mod.toLowerCase()) || o.mod, configs: [] });
    return gs;
  }, [decided, modNames, offers]);
  const total = useMemo(() => lockCounts(rules, decided), [rules, decided]);
  const q = filter.trim().toLowerCase();
  const has = (s: string | null | undefined) => !!q && (s ?? "").toLowerCase().includes(q);
  const toggle = (key: string) => setOpen((o) => { const n = new Set(o); if (!n.delete(key)) n.add(key); return n; });
  const said = (name: string, on: boolean) => t(on ? "admin.locks.said.locked" : "admin.locks.said.unlocked", { name });

  // a filter shows the mods, configs and settings that match, opened; a match on a mod or config name shows all of it
  const view = groups.map((g) => {
    const modHit = has(g.name) || has(g.mod);
    const configs = g.configs.map((c) => {
      const hit = modHit || has(c.id);
      const entries = hit || !q ? c.entries : c.entries.filter((e) => has(e.path) || has(entryName(e.path)) || has(e.comment));
      return { c, entries, show: !q || hit || entries.length > 0 };
    }).filter((x) => x.show);
    return { g, configs, show: !q || configs.length > 0 };
  }).filter((x) => x.show);

  return (
    <div className="k-stack ka-locks" style={{ gap: 14 }}>
      {error ? <Banner tone="err" title={t("admin.locks.errorTitle")}>{t("admin.locks.errorBody", { error })}</Banner> : null}
      <div className="ka-lock-all">
        <LockSwitch state={rules.lockAll ? "on" : "off"} label={t("admin.locks.lockAll")} disabled={busy}
          onClick={() => onChange(toggleAll(rules, !rules.lockAll), rules.lockAll ? t("admin.locks.said.allOff") : t("admin.locks.said.allOn"))} />
        <div className="k-stack" style={{ gap: 2 }}>
          <div className="ka-lock-all-title">{t("admin.locks.lockAll")}</div>
          <div className="k-hint">{t("admin.locks.lockAllSub")}</div>
        </div>
      </div>
      {serving?.skipped.length ? <Banner tone="warn" title={t("admin.locks.skippedTitle")}>{t("admin.locks.skippedBody", { ids: serving.skipped.join(", ") })}</Banner> : null}
      <div className="ka-lock-bar">
        <TextInput aria-label={t("admin.locks.filterLabel")} placeholder={t("admin.locks.filterPlaceholder")} value={filter} onChange={(e) => setFilter(e.target.value)} style={{ width: 220 }} />
        <span className="k-hint">
          {t("admin.locks.summary", { locked: total.locked, total: total.total })}
          {serving ? <> · {t("admin.locks.serving", { configs: serving.configs })}</> : null}
        </span>
      </div>
      {!groups.length ? <EmptyState title={t("admin.locks.none")} hint={t("admin.locks.noneHint")} /> : null}
      {groups.length && !view.length ? <div className="k-hint">{t("admin.locks.noMatch")}</div> : null}
      <div className="ka-lock-list">
        {view.map(({ g, configs: shown }) => {
          const mKey = "m:" + g.mod.toLowerCase();
          const isOpen = !!q || open.has(mKey);
          const state = modState(rules, decided, g.mod);
          const count = lockCounts(rules, g.configs);
          const mine = offers.missing.filter((o) => o.mod.toLowerCase() === g.mod.toLowerCase());
          return (
            <section key={mKey} className="ka-lock-mod" data-mod={g.mod}>
              <div className="ka-lock-head">
                <button type="button" className="ka-lock-name" aria-expanded={isOpen} aria-label={t("admin.locks.showMod", { name: g.name })} onClick={() => toggle(mKey)} disabled={!!q}>
                  {isOpen ? <ChevronDown size={16} aria-hidden /> : <ChevronRight size={16} aria-hidden />}
                  <span className="ka-lock-title">{g.name}</span>
                  {g.name !== g.mod ? <span className="k-mono k-dim">{g.mod}</span> : null}
                </button>
                <span className="k-hint ka-lock-count">{count.total ? t("admin.locks.count", { locked: count.locked, total: count.total }) : t("admin.locks.noSettings")}</span>
                <LockSwitch state={state} label={t("admin.locks.lockThing", { name: g.name })} disabled={busy || !count.total}
                  onClick={() => { const on = clickTarget(state); onChange(toggleMod(rules, decided, g.mod, on), said(g.name, on)); }} />
              </div>
              {isOpen ? (
                <div className="ka-lock-body">
                  {shown.map(({ c, entries }) => {
                    const cKey = "c:" + c.id.toLowerCase();
                    const cOpen = !!q || open.has(cKey);
                    const cState = configState(rules, c);
                    const cCount = lockCounts(rules, [c]);
                    const fill = offers.fill.find((o) => o.id.toLowerCase() === c.id.toLowerCase());
                    return (
                      <div key={cKey} className="ka-lock-cfg" data-config={c.id}>
                        <div className="ka-lock-head">
                          <button type="button" className="ka-lock-name" aria-expanded={cOpen} aria-label={t("admin.locks.showConfig", { name: c.id })} onClick={() => toggle(cKey)} disabled={!!q}>
                            {cOpen ? <ChevronDown size={16} aria-hidden /> : <ChevronRight size={16} aria-hidden />}
                            <span className="k-mono">{c.id}</span>
                          </button>
                          <span className="k-word-sm k-tone-idle" title={kindTip(t, c.kind)}>{kindWords(t, c.kind)}</span>
                          {c.perWorld ? <span className="k-word-sm k-tone-idle" title={t("admin.locks.perWorldTip")}>{t("admin.locks.perWorld")}</span> : null}
                          {c.source === "file" && (!stopped || c.kind === "client") ? <span className="k-word-sm k-tone-idle">{t("admin.locks.srcFile")}</span> : null}
                          {c.source === "defaults" && (!stopped || c.kind === "client") ? <span className="k-word-sm k-tone-warn">{t("admin.locks.srcDefaults")}</span> : null}
                          {c.error ? <span className="k-word-sm k-tone-err" title={c.error}>{t("admin.locks.cfgError")}</span> : null}
                          <span className="k-hint ka-lock-count">{cCount.total ? t("admin.locks.count", { locked: cCount.locked, total: cCount.total }) : t("admin.locks.noSettings")}</span>
                          {fill && onUseMine ? <Button size="s" disabled={busy} onClick={() => onUseMine(fill)}>{t("admin.locks.useMine")}</Button> : null}
                          <LockSwitch state={cState} label={t("admin.locks.lockThing", { name: c.id })} disabled={busy || !cCount.total}
                            onClick={() => { const on = clickTarget(cState); onChange(toggleConfig(rules, decided, c.id, on), said(c.id, on)); }} />
                        </div>
                        {cOpen ? (
                          <div className="ka-lock-entries">
                            {entries.map((e) => <EntryRow key={e.path} config={c} entry={e} busy={busy}
                              onClick={() => onChange(toggleEntry(rules, decided, c.id, e.path, !e.locked), said(entryName(e.path), !e.locked))} />)}
                            {!entries.length ? <div className="k-hint">{t("admin.locks.noSettings")}</div> : null}
                          </div>
                        ) : null}
                      </div>
                    );
                  })}
                  {!q ? mine.map((o) => (
                    <div key={"own:" + o.id} className="ka-lock-cfg ka-lock-missing" data-config={o.id}>
                      <div className="ka-lock-head">
                        <span className="ka-lock-name"><span className="k-mono">{o.id}</span></span>
                        <span className="k-word-sm k-tone-idle" title={kindTip(t, "client")}>{kindWords(t, "client")}</span>
                        <span className="k-hint ka-lock-count">{t("admin.locks.notOnServer")}</span>
                        {onUseMine ? <Button size="s" disabled={busy} onClick={() => onUseMine(o)}>{t("admin.locks.useMine")}</Button> : null}
                      </div>
                    </div>
                  )) : null}
                </div>
              ) : null}
            </section>
          );
        })}
      </div>
      {file ? <div className="k-hint">{t("admin.locks.fileNote", { file: file.replace(/^.*[\\/]kiln[\\/]/, "kiln/").replace(/\\/g, "/") })}</div> : null}
    </div>
  );
}

function EntryRow({ config, entry: e, busy, onClick }: { config: LockableConfig; entry: LockableEntry; busy?: boolean; onClick: () => void }) {
  const t = useT();
  const name = entryName(e.path);
  const hints = entryHints(config, e);
  return (
    <div className={cx("ka-lock-entry", e.locked && "locked")} data-entry={e.path}>
      <div className="k-stack" style={{ gap: 1, minWidth: 0 }}>
        <div className="ka-lock-entry-name">
          <span>{name}</span>
          <span className="k-mono k-dim ka-lock-key">{e.path}</span>
          {hints.map((h) => h.kind === "personal"
            ? <span key="personal" className="k-word-sm k-tone-ember" title={h.reason || undefined}>{h.reason ? t("admin.locks.hintPersonalWhy", { why: h.reason }) : t("admin.locks.hintPersonal")}</span>
            : h.kind === "synced" ? <span key="synced" className="k-word-sm k-tone-info">{t("admin.locks.hintSynced")}</span>
            : null)}
        </div>
        {e.comment ? <div className="k-hint ka-lock-comment">{e.comment}</div> : null}
      </div>
      <span className="ka-lock-state" aria-hidden>{e.locked ? <Lock size={14} /> : <LockOpen size={14} />}</span>
      <LockSwitch state={e.locked ? "on" : "off"} label={t("admin.locks.lockThing", { name })} title={byWords(t, e.by)} disabled={busy} onClick={onClick} />
    </div>
  );
}
