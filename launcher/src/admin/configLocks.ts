// Server-locked mod settings (docs/kiln/server-locked-settings.md): the rules of `kiln/config/locked-settings.json`, what
// they decide for one entry, what a switch in the "Locked for players" page writes, and the model the page shows when the
// server is stopped. Pure: no React, no commands (the admin pages are also the package @kiln/admin-ui).
//
// `decide` is Kiln's own `ConfigLocks.Decide` (managed/Kiln.Api/ConfigLocks.cs) in TypeScript, rule for rule: the C# and
// this file are tested against the same table (unit/config-locks.test.ts, managed/tests/Kiln.Api.Tests). Rules are
// `mod:<modId>`, `<configId>` and `<configId>:<path>` (a path may be a section: `pvp` covers `pvp.*`); the most specific
// rule wins, an item in both lists is unlocked, and without a rule `lockAll`, then the author's [Synced], decide.
import type { SchemaSnapshot } from "../api/shared";

/** What `locked-settings.json` holds: the whole file. */
export interface LockRules {
  lockAll: boolean;
  lock: string[];
  unlock: string[];
}
export const NO_RULES: LockRules = { lockAll: false, lock: [], unlock: [] };

/** The config and file the rules live in (Kiln's own, so `config_set` writes it live and the launcher's file editor offline). */
export const LOCK_CONFIG_ID = "locked-settings";
export const LOCK_FILE = "locked-settings.json";

/** Why an entry is locked or not (`config_locks` entries[].by). */
export type LockBy = "entry" | "config" | "mod" | "lockAll" | "synced" | "none" | "never";
export interface LockDecision {
  locked: boolean;
  by: LockBy;
}

export type ConfigKindName = "common" | "server" | "client";
/** `running`: registered on the server; `file`: a schema snapshot with its values file; `defaults`: a snapshot alone. */
export type ConfigSource = "running" | "file" | "defaults";

export interface LockableSection {
  path: string;
  comment: string | null;
  synced: boolean;
  personal: string | null;
}
export interface LockableEntry {
  path: string;
  type: string;
  comment: string | null;
  synced: boolean;
  personal: string | null;
  locked: boolean;
  by: LockBy;
}
export interface LockableConfig {
  id: string;
  mod: string;
  modName: string | null;
  kind: ConfigKindName;
  source: ConfigSource;
  perWorld?: boolean;
  /** A snapshot or its values file that could not be read (the config is then listed but not sent). */
  error?: string | null;
  sections: LockableSection[];
  entries: LockableEntry[];
}

/** Kiln.Admin's `config_locks` answer (docs/kiln/launcher/admin-protocol.md). */
export interface ConfigLocksView {
  config: "locked-settings";
  /** Full path of the lock file; "" before it exists. */
  file: string;
  /** The lock file's LastError (bad JSON). */
  error: string | null;
  lockAll: boolean;
  lock: string[];
  unlock: string[];
  configs: LockableConfig[];
  /** What the server sends now; `skipped`: ids of configs over the message limit. */
  serving: { stateId: number; configs: number; skipped: string[] } | null;
}

/** Kiln's sync switches and the lock file itself are never locked. */
const NEVER = new Set(["sync", LOCK_CONFIG_ID]);
export const isNeverLocked = (configId: string) => NEVER.has(configId.trim().toLowerCase());
const lc = (s: string) => s.trim().toLowerCase();
/** Kiln's own configs (mod id "kiln") are reached by a config or entry rule only, never by `lockAll` or `mod:`. */
export const isKilnMod = (modId: string) => lc(modId) === "kiln";

// ------------------------------------------------------------------------------------------------ the decision ----

type Rule =
  | { kind: "mod"; mod: string }
  | { kind: "config"; config: string }
  | { kind: "entry"; config: string; path: string; segments: number };

/** One item of `lock` or `unlock`; null for an empty one. (`mod:` is matched in any case, ids and paths are not case sensitive.) */
export function parseRule(raw: string): Rule | null {
  const r = raw.trim();
  if (!r) return null;
  if (r.slice(0, 4).toLowerCase() === "mod:") return { kind: "mod", mod: lc(r.slice(4)) };
  const colon = r.indexOf(":");
  if (colon < 0) return { kind: "config", config: lc(r) };
  const path = lc(r.slice(colon + 1));
  return { kind: "entry", config: lc(r.slice(0, colon)), path, segments: path.split(".").length };
}

/** 0 when the rule does not cover the entry; 1 a mod rule, 2 a config rule, 3 + the path's segments an entry or section rule. */
function specificity(rule: Rule | null, modId: string, configId: string, path: string): number {
  if (!rule) return 0;
  switch (rule.kind) {
    case "mod": return !isKilnMod(modId) && rule.mod === lc(modId) ? 1 : 0;
    case "config": return rule.config === lc(configId) ? 2 : 0;
    case "entry": {
      if (rule.config !== lc(configId) || rule.path === "") return 0;
      const p = path.toLowerCase();
      return p === rule.path || p.startsWith(rule.path + ".") ? 3 + rule.segments : 0;
    }
  }
}

export type Decider = (modId: string, configId: string, path: string, synced: boolean) => LockDecision;

/** `decide` for many entries: the rules are read once. */
export function makeDecider(rules: LockRules): Decider {
  const unlock = rules.unlock.map(parseRule);
  const lock = rules.lock.map(parseRule);
  return (modId, configId, path, synced) => {
    if (isNeverLocked(configId)) return { locked: false, by: "never" };
    let spec = 0;
    let locked = false;
    // unlock first, and only a more specific rule replaces the best one: the same target in both lists is unlocked
    for (const [list, isLock] of [[unlock, false], [lock, true]] as const)
      for (const rule of list) {
        const s = specificity(rule, modId, configId, path);
        if (s > spec) {
          spec = s;
          locked = isLock;
        }
      }
    if (spec > 0) return { locked, by: spec >= 3 ? "entry" : spec === 2 ? "config" : "mod" };
    if (rules.lockAll && !isKilnMod(modId)) return { locked: true, by: "lockAll" };
    return synced ? { locked: true, by: "synced" } : { locked: false, by: "none" };
  };
}

/** Whether a server with `rules` locks the entry `path` of config `configId` (of mod `modId`), and why. `synced`: the
 *  author's [Synced] on it (pass false for a client config: it is never synced by itself). */
export function decide(rules: LockRules, modId: string, configId: string, path: string, synced: boolean): LockDecision {
  return makeDecider(rules)(modId, configId, path, synced);
}

/** The decision for one listed entry (a client config's entries are never synced by themselves, as the server decides). */
const decisionOf = (d: Decider, c: LockableConfig, e: { path: string; synced: boolean }): LockDecision => d(c.mod, c.id, e.path, e.synced && c.kind !== "client");

/** `configs` with every entry's `locked` and `by` as `rules` decide them (the live view's own answer has the same). */
export function decideAll(rules: LockRules, configs: LockableConfig[]): LockableConfig[] {
  const d = makeDecider(rules);
  return configs.map((c) => ({ ...c, entries: c.entries.map((e) => ({ ...e, ...decisionOf(d, c, e) })) }));
}

// ---------------------------------------------------------------------------------------------------- the rules ----

const isObject = (v: unknown): v is Record<string, unknown> => typeof v === "object" && v !== null && !Array.isArray(v);
const keyCi = (o: Record<string, unknown>, key: string) => o[Object.keys(o).find((k) => k.toLowerCase() === key.toLowerCase()) ?? ""];

/** The rules of a values document (`config_read`'s `values`, or the lock file's JSON); anything missing or of the wrong
 *  kind is as Kiln reads it: no rule. */
export function parseRules(values: unknown): LockRules {
  const o = isObject(values) ? values : {};
  const list = (v: unknown) => (Array.isArray(v) ? v.filter((x): x is string => typeof x === "string") : []);
  return { lockAll: keyCi(o, "lockAll") === true, lock: list(keyCi(o, "lock")), unlock: list(keyCi(o, "unlock")) };
}

export const sameRules = (a: LockRules, b: LockRules) =>
  a.lockAll === b.lockAll && a.lock.length === b.lock.length && a.unlock.length === b.unlock.length &&
  a.lock.every((x, i) => x === b.lock[i]) && a.unlock.every((x, i) => x === b.unlock[i]);

/** What to write (`config_set` of `locked-settings`: one call per item) to get from `prev` to `next`. Order: the switch,
 *  then the exceptions, then the locks. */
export function ruleWrites(prev: LockRules, next: LockRules): { path: "lockAll" | "lock" | "unlock"; value: boolean | string[] }[] {
  const out: { path: "lockAll" | "lock" | "unlock"; value: boolean | string[] }[] = [];
  if (prev.lockAll !== next.lockAll) out.push({ path: "lockAll", value: next.lockAll });
  if (prev.unlock.join("\n") !== next.unlock.join("\n")) out.push({ path: "unlock", value: next.unlock });
  if (prev.lock.join("\n") !== next.lock.join("\n")) out.push({ path: "lock", value: next.lock });
  return out;
}

/** A list without a repeat (any case) and without empty items; the first of two spellings stays. */
function dedupe(list: string[]): string[] {
  const seen = new Set<string>();
  return list.filter((raw) => {
    const k = raw.trim().toLowerCase();
    if (!k || seen.has(k)) return false;
    seen.add(k);
    return true;
  });
}

/** `rules` without the items `drop` names (a rule that is not understood, and the rest, stay as they are). */
function without(rules: LockRules, drop: (rule: Rule) => boolean): LockRules {
  const keep = (list: string[]) => list.filter((raw) => { const r = parseRule(raw); return !r || !drop(r); });
  return { lockAll: rules.lockAll, lock: keep(rules.lock), unlock: keep(rules.unlock) };
}

function withRule(rules: LockRules, rule: string, locked: boolean): LockRules {
  return locked ? { ...rules, lock: dedupe([...rules.lock, rule]) } : { ...rules, unlock: dedupe([...rules.unlock, rule]) };
}

/** The entries a switch decides (Kiln's sync switches and the lock file have none: nothing locks them). */
const switchable = (c: LockableConfig) => (isNeverLocked(c.id) ? [] : c.entries);

// ------------------------------------------------------------------------------------------------- the switches ----
// A switch sets its whole subtree: it drops every rule below it, then adds one rule where the rest of the rules (the
// ones above it) would still decide the other way. Rules of other mods, and rules for configs the list does not have
// (a mod that is not installed here), are kept as they are.

/** The page's first switch. */
export function toggleAll(rules: LockRules, on: boolean): LockRules {
  return { ...rules, lockAll: on };
}

/** A mod's switch: `on` locks every entry of its configs, off unlocks them. */
export function toggleMod(rules: LockRules, configs: LockableConfig[], modId: string, on: boolean): LockRules {
  const mine = configs.filter((c) => lc(c.mod) === lc(modId));
  const ids = new Set(mine.map((c) => lc(c.id)));
  let next = without(rules, (r) => (r.kind === "mod" ? r.mod === lc(modId) : ids.has(r.config)));
  if (isKilnMod(modId)) {
    // `lockAll` and `mod:` never reach Kiln's own configs: one rule per config that needs it
    for (const c of mine) next = toggleConfig(next, mine, c.id, on);
    return next;
  }
  const d = makeDecider(next);
  if (mine.some((c) => switchable(c).some((e) => decisionOf(d, c, e).locked !== on))) next = withRule(next, `mod:${modId}`, on);
  return next;
}

/** A config's switch. */
export function toggleConfig(rules: LockRules, configs: LockableConfig[], configId: string, on: boolean): LockRules {
  const c = configs.find((x) => lc(x.id) === lc(configId));
  if (!c) return rules;
  let next = without(rules, (r) => r.kind !== "mod" && r.config === lc(c.id));
  const d = makeDecider(next);
  if (switchable(c).some((e) => decisionOf(d, c, e).locked !== on)) next = withRule(next, c.id, on);
  return next;
}

/** An entry's switch: its own rule only (a section's rule stays, and the entry's rule goes beyond it). */
export function toggleEntry(rules: LockRules, configs: LockableConfig[], configId: string, path: string, on: boolean): LockRules {
  const c = configs.find((x) => lc(x.id) === lc(configId));
  const e = c?.entries.find((x) => lc(x.path) === lc(path));
  if (!c || !e || isNeverLocked(c.id)) return rules;
  let next = without(rules, (r) => r.kind === "entry" && r.config === lc(c.id) && r.path === lc(e.path));
  if (decisionOf(makeDecider(next), c, e).locked !== on) next = withRule(next, `${c.id}:${e.path}`, on);
  return next;
}

export type SwitchState = "on" | "off" | "mixed";

function stateOf(entries: boolean[]): SwitchState {
  if (!entries.length) return "off";
  return entries.every(Boolean) ? "on" : entries.some(Boolean) ? "mixed" : "off";
}

/** How many entries of `configs` the rules lock, of how many. */
export function lockCounts(rules: LockRules, configs: LockableConfig[]): { locked: number; total: number } {
  const d = makeDecider(rules);
  let locked = 0, total = 0;
  for (const c of configs)
    for (const e of switchable(c)) {
      total++;
      if (decisionOf(d, c, e).locked) locked++;
    }
  return { locked, total };
}

export function configState(rules: LockRules, config: LockableConfig): SwitchState {
  const d = makeDecider(rules);
  return stateOf(switchable(config).map((e) => decisionOf(d, config, e).locked));
}

export function modState(rules: LockRules, configs: LockableConfig[], modId: string): SwitchState {
  const d = makeDecider(rules);
  return stateOf(configs.filter((c) => lc(c.mod) === lc(modId)).flatMap((c) => switchable(c).map((e) => decisionOf(d, c, e).locked)));
}

/** What a click on a switch does: a mixed one locks. */
export const clickTarget = (state: SwitchState): boolean => state !== "on";

// -------------------------------------------------------------------------------------------------------- hints ----

/** What the page says about an entry besides its switch. `personal`: the author's `[Personal("why")]` (the reason can be
 *  empty); `client`: a client config is itself a hint that its settings are the player's own; `synced`: the author's
 *  [Synced] (a lock stays on unless the server unlocks it). A hint never stops a lock. */
export type LockHint = { kind: "personal"; reason: string } | { kind: "client" } | { kind: "synced" };

export function entryHints(config: LockableConfig, entry: LockableEntry): LockHint[] {
  const out: LockHint[] = [];
  // the author's mark on the entry, else on the nearest section around it (Kiln writes it into both)
  const sections = config.sections.filter((s) => entry.path.startsWith(s.path + ".")).sort((a, b) => b.path.length - a.path.length);
  const personal = entry.personal ?? sections.find((s) => s.personal != null)?.personal ?? null;
  if (personal !== null) out.push({ kind: "personal", reason: personal });
  if (config.kind === "client") out.push({ kind: "client" });
  if (entry.synced && config.kind !== "client") out.push({ kind: "synced" });
  return out;
}

// ----------------------------------------------------------------------------------------------------- display ----

/** A setting's name from its key: `pvp.damageFactor` is "Damage Factor" (the settings forms do the same). */
export function entryName(path: string): string {
  const last = path.split(".").pop() ?? path;
  const words = last.replace(/([a-z0-9])([A-Z])/g, "$1 $2").replace(/[_-]+/g, " ").trim();
  return words.charAt(0).toUpperCase() + words.slice(1);
}

export interface ModGroup {
  mod: string;
  /** The mod's own name, else its id. */
  name: string;
  configs: LockableConfig[];
}

/** The configs grouped by mod, mods by name (Kiln's own last). Kiln's sync switches and the lock file are not listed. */
export function groupByMod(configs: LockableConfig[], names?: ReadonlyMap<string, string>): ModGroup[] {
  const by = new Map<string, ModGroup>();
  for (const c of configs) {
    if (isNeverLocked(c.id)) continue;
    const key = lc(c.mod);
    let g = by.get(key);
    if (!g) by.set(key, (g = { mod: c.mod, name: c.modName || names?.get(key) || c.mod, configs: [] }));
    else if (c.modName && g.name === g.mod) g.name = c.modName;
    g.configs.push(c);
  }
  const groups = [...by.values()];
  for (const g of groups) g.configs.sort((a, b) => a.id.localeCompare(b.id));
  return groups.sort((a, b) => Number(isKilnMod(a.mod)) - Number(isKilnMod(b.mod)) || a.name.localeCompare(b.name));
}

// --------------------------------------------------------------------------------- the model, server stopped ----

/** One schema snapshot of the server's config folder, as the offline page read it. `hasFile`: its values file exists. */
export interface OfflineSnapshot {
  schema: SchemaSnapshot;
  hasFile: boolean;
  modName?: string | null;
}

const KINDS: readonly string[] = ["common", "server", "client"];

/** What a stopped server can lock, from the snapshots in its `kiln/config/.schema` (Kiln's own reading of them, when it
 *  runs: `ConfigLocks.ReadOffline`): Kiln's configs only (not EMF's) of a kind it knows, with every entry's decision. */
export function assembleOffline(rules: LockRules, snapshots: OfflineSnapshot[]): LockableConfig[] {
  const configs: LockableConfig[] = [];
  const seen = new Set<string>();
  for (const { schema: s, hasFile, modName } of snapshots) {
    if (s.source !== "kiln" || !s.id || !s.mod || !KINDS.includes(s.kind ?? "") || isNeverLocked(s.id) || seen.has(lc(s.id))) continue;
    seen.add(lc(s.id));
    configs.push({
      id: s.id, mod: s.mod, modName: modName ?? null, kind: s.kind as ConfigKindName, source: hasFile ? "file" : "defaults",
      sections: (s.sections ?? []).map((x) => ({ path: x.path, comment: x.comment ?? null, synced: !!x.synced, personal: x.personal ?? null })),
      entries: s.entries.map((e) => ({ path: e.path, type: e.type, comment: e.comment ?? null, synced: !!e.synced, personal: e.personal ?? null, locked: false, by: "none" as LockBy })),
    });
  }
  configs.sort((a, b) => lc(a.mod).localeCompare(lc(b.mod)) || lc(a.id).localeCompare(lc(b.id)));
  return decideAll(rules, configs);
}

/** A client config of the player's own profile the server can take ("Use my settings"). */
export interface OwnConfig {
  /** The values file in the profile's config folder (and the server's). */
  file: string;
  id: string;
  mod: string;
  /** The mod's name, when the profile knows it. */
  modName?: string | null;
  /** How many settings it has. */
  entries: number;
}

/** The player's client configs the page offers: those of a mod the server has (one with a config there, or one of
 *  `serverMods`: the server's mod ids, for a mod whose only config is a client one), and that the server lacks
 *  (`missing`) or has only as defaults (a snapshot without its values file: `fill`). */
export function ownOffers(own: OwnConfig[], server: LockableConfig[], serverMods?: Iterable<string>): { missing: OwnConfig[]; fill: OwnConfig[] } {
  const mods = new Set(server.filter((c) => !isNeverLocked(c.id)).map((c) => lc(c.mod)));
  for (const m of serverMods ?? []) if (!isKilnMod(m)) mods.add(lc(m));
  const missing: OwnConfig[] = [];
  const fill: OwnConfig[] = [];
  for (const o of own) {
    if (!mods.has(lc(o.mod))) continue;
    const there = server.find((c) => lc(c.id) === lc(o.id));
    if (!there) missing.push(o);
    else if (there.source === "defaults" && there.kind === "client") fill.push(o);
  }
  return { missing, fill };
}
