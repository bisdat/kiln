// Server-locked mod settings, the pure part (src/admin/configLocks.ts): the decision table Kiln's own
// ConfigLocks.Decide shares (managed/Kiln.Api/ConfigLocks.cs; the same cases are in the C# tests), what a switch writes,
// the hints, and the model of a stopped server.   bun test unit/config-locks.test.ts
import { expect, test } from "bun:test";
import type { SchemaSnapshot } from "../src/api/shared";
import {
  NO_RULES, assembleOffline, clickTarget, configState, decide, decideAll, entryHints, entryName, groupByMod, lockCounts, modState, ownOffers,
  parseRules, ruleWrites, sameRules, toggleAll, toggleConfig, toggleEntry, toggleMod,
  type LockRules, type LockableConfig,
} from "../src/admin/configLocks";

const rules = (r: Partial<LockRules>): LockRules => ({ ...NO_RULES, ...r });
const d = (r: Partial<LockRules>, mod: string, config: string, path: string, synced = false) => decide(rules(r), mod, config, path, synced);

// ------------------------------------------------------------------------------------ the shared decision table ----

/** The rows of managed/tests/Kiln.Api.Tests/ConfigLocksTests.cs (Decide_takes_the_most_specific_rule), as they are there:
 *  [lockAll, lock "|"-joined, unlock "|"-joined, mod, config, path, synced, locked, by]. */
const SHARED_TABLE: [boolean, string, string, string, string, string, boolean, boolean, string][] = [
  [false, "", "", "m", "c", "p", false, false, "none"],
  [false, "", "", "m", "c", "p", true, true, "synced"],
  [true, "", "", "m", "c", "p", false, true, "lockAll"],
  [true, "", "", "kiln", "kiln-ui", "scale", false, false, "none"],
  [true, "sync", "", "kiln", "sync", "acceptConfigs", true, false, "never"],
  [true, "", "", "m", "locked-settings", "lockAll", false, false, "never"],
  [true, "", "", "m", "SYNC", "x", false, false, "never"],
  [true, "", "mod:m", "m", "c", "p", true, false, "mod"],
  [false, "c", "mod:m", "m", "c", "p", false, true, "config"],
  [false, "c", "c:p", "m", "c", "p", false, false, "entry"],
  [false, "c:pvp", "", "m", "c", "pvp.damageFactor", false, true, "entry"],
  [false, "c:pvp", "c:pvp.damageFactor", "m", "c", "pvp.damageFactor", false, false, "entry"],
  [false, "c:pvp", "c:pvp.damageFactor", "m", "c", "pvp.enabled", false, true, "entry"],
  [false, "c:pv", "", "m", "c", "pvp.enabled", false, false, "none"],
  [false, "c", "c", "m", "c", "p", false, false, "config"],
  [false, "C:PVP", "", "M", "c", "pvp.Enabled", false, true, "entry"],
  [false, "mod:M", "", "m", "c", "p", false, true, "mod"],
  [false, "", "c:p", "m", "c", "p", true, false, "entry"],
  [false, "mod:kiln", "", "kiln", "kiln-ui", "scale", false, false, "none"],
  [false, "kiln-ui", "", "kiln", "kiln-ui", "scale", false, true, "config"],
  [false, " c ", "", "m", "c", "p", false, true, "config"],
  [false, "c:", "", "m", "c", "p", false, false, "none"],
  [false, "other", "", "m", "c", "p", true, true, "synced"],
];
const split = (s: string) => s.split("|").filter(Boolean);

test.each(SHARED_TABLE)("shared table: lockAll=%p lock=%p unlock=%p %p/%p/%p synced=%p -> locked=%p by=%p", (all, lock, unlock, mod, config, path, synced, locked, by) => {
  const r = decide({ lockAll: all, lock: split(lock), unlock: split(unlock) }, mod, config, path, synced);
  expect([r.locked, r.by]).toEqual([locked, by]);
});


test("no rules: a synced entry is locked by the author's [Synced], an unsynced one is the player's", () => {
  expect(d({}, "m", "m", "a", true)).toEqual({ locked: true, by: "synced" });
  expect(d({}, "m", "m", "a", false)).toEqual({ locked: false, by: "none" });
  expect(decide(NO_RULES, "kiln", "chat", "a", true)).toEqual({ locked: true, by: "synced" });
});

test("lockAll locks every mod's entries, Kiln's own configs are not covered, sync and locked-settings never are", () => {
  expect(d({ lockAll: true }, "m", "m", "a")).toEqual({ locked: true, by: "lockAll" });
  expect(d({ lockAll: true }, "m", "m-client", "a")).toEqual({ locked: true, by: "lockAll" });
  expect(d({ lockAll: true }, "kiln", "chat", "a")).toEqual({ locked: false, by: "none" });
  // ... and there the author's [Synced] still decides
  expect(d({ lockAll: true }, "kiln", "chat", "a", true)).toEqual({ locked: true, by: "synced" });
  for (const id of ["sync", "locked-settings", "SYNC", "Locked-Settings"])
    expect(d({ lockAll: true, lock: [id, "kiln"] }, "kiln", id, "a", true)).toEqual({ locked: false, by: "never" });
  // a rule for them changes nothing
  expect(d({ lock: ["sync", "sync:sendContent", "mod:kiln"] }, "kiln", "sync", "sendContent", true)).toEqual({ locked: false, by: "never" });
});

test("the most specific rule wins: entry, then config, then mod, then lockAll", () => {
  // unlock "mod:m" beats lockAll
  expect(d({ lockAll: true, unlock: ["mod:m"] }, "m", "m", "a")).toEqual({ locked: false, by: "mod" });
  // lock "c" beats unlock "mod:m"
  expect(d({ unlock: ["mod:m"], lock: ["m-client"] }, "m", "m-client", "a")).toEqual({ locked: true, by: "config" });
  expect(d({ unlock: ["mod:m"], lock: ["m-client"] }, "m", "m", "a")).toEqual({ locked: false, by: "mod" });
  // unlock "c:p" beats lock "c"
  expect(d({ lock: ["m-client"], unlock: ["m-client:radius"] }, "m", "m-client", "radius")).toEqual({ locked: false, by: "entry" });
  expect(d({ lock: ["m-client"], unlock: ["m-client:radius"] }, "m", "m-client", "other")).toEqual({ locked: true, by: "config" });
  // lock "mod:m" beats lockAll's absence, lock of one entry on its own
  expect(d({ lock: ["mod:m"] }, "m", "m", "a")).toEqual({ locked: true, by: "mod" });
  expect(d({ lock: ["m:a"] }, "m", "m", "a")).toEqual({ locked: true, by: "entry" });
  expect(d({ lock: ["m:a"] }, "m", "m", "b")).toEqual({ locked: false, by: "none" });
});

test("a section rule covers the entries under it, a longer path beats a shorter one", () => {
  const sec = { lock: ["m:pvp"] };
  expect(d(sec, "m", "m", "pvp.damageFactor")).toEqual({ locked: true, by: "entry" });
  expect(d(sec, "m", "m", "pvp")).toEqual({ locked: true, by: "entry" });
  expect(d(sec, "m", "m", "pvp.deep.x")).toEqual({ locked: true, by: "entry" });
  // not a sibling that merely starts with the same letters
  expect(d(sec, "m", "m", "pvpMode")).toEqual({ locked: false, by: "none" });
  expect(d(sec, "m", "m", "other.pvp")).toEqual({ locked: false, by: "none" });
  const both = { lock: ["m:pvp"], unlock: ["m:pvp.damageFactor"] };
  expect(d(both, "m", "m", "pvp.damageFactor")).toEqual({ locked: false, by: "entry" });
  expect(d(both, "m", "m", "pvp.other")).toEqual({ locked: true, by: "entry" });
  // and the other way round
  const rev = { unlock: ["m:pvp"], lock: ["m:pvp.damageFactor"] };
  expect(d(rev, "m", "m", "pvp.damageFactor")).toEqual({ locked: true, by: "entry" });
  expect(d(rev, "m", "m", "pvp.other")).toEqual({ locked: false, by: "entry" });
  // a nested section beats the one around it
  expect(d({ unlock: ["m:a"], lock: ["m:a.b"] }, "m", "m", "a.b.c")).toEqual({ locked: true, by: "entry" });
  expect(d({ unlock: ["m:a"], lock: ["m:a.b"] }, "m", "m", "a.x")).toEqual({ locked: false, by: "entry" });
});

test("the same target in both lists is unlocked, whatever the spelling", () => {
  expect(d({ lock: ["m"], unlock: ["m"] }, "m", "m", "a")).toEqual({ locked: false, by: "config" });
  expect(d({ lock: ["mod:m"], unlock: ["mod:m"] }, "m", "m", "a")).toEqual({ locked: false, by: "mod" });
  expect(d({ lock: ["m:a.b"], unlock: ["M:A.B"] }, "m", "m", "a.b")).toEqual({ locked: false, by: "entry" });
  expect(d({ lock: ["M:A.B"], unlock: ["m:a.b"] }, "m", "m", "a.b")).toEqual({ locked: false, by: "entry" });
  expect(d({ lockAll: true, lock: ["mod:m"], unlock: ["mod:m"] }, "m", "m", "a", true)).toEqual({ locked: false, by: "mod" });
});

test("ids and paths are not case sensitive, items are trimmed, empty ones are skipped", () => {
  expect(d({ lock: ["KILN-AUTO-LOOT-CLIENT"] }, "kiln-auto-loot", "kiln-auto-loot-client", "radius")).toEqual({ locked: true, by: "config" });
  expect(d({ lock: ["Kiln-Auto-Loot-Client:Radius"] }, "kiln-auto-loot", "kiln-auto-loot-client", "radius")).toEqual({ locked: true, by: "entry" });
  expect(d({ lock: ["kiln-auto-loot-client:radius"] }, "kiln-auto-loot", "kiln-auto-loot-client", "RADIUS")).toEqual({ locked: true, by: "entry" });
  expect(d({ lock: ["MOD:Busy-Hands"] }, "busy-hands", "busy-hands", "a")).toEqual({ locked: true, by: "mod" });
  expect(d({ lock: ["mod:busy-hands"] }, "Busy-Hands", "busy-hands", "a")).toEqual({ locked: true, by: "mod" });
  expect(d({ lock: ["  m : pvp  ", "", "   "] }, "m", "m", "pvp.x")).toEqual({ locked: true, by: "entry" });
  expect(d({ lock: ["mod:  m "] }, "m", "m", "a")).toEqual({ locked: true, by: "mod" });
  // nothing to cover: an empty path or an empty mod
  expect(d({ lock: ["m:", "mod:", ":a", "mod: "] }, "m", "m", "a")).toEqual({ locked: false, by: "none" });
});

test("an unlock of a synced entry unlocks it; a mod: rule never reaches Kiln's own configs, a config rule does", () => {
  expect(d({ unlock: ["m:a"] }, "m", "m", "a", true)).toEqual({ locked: false, by: "entry" });
  expect(d({ unlock: ["mod:m"] }, "m", "m", "a", true)).toEqual({ locked: false, by: "mod" });
  expect(d({ unlock: ["m"] }, "m", "m", "a", true)).toEqual({ locked: false, by: "config" });
  expect(d({ lock: ["mod:kiln"] }, "kiln", "chat", "a")).toEqual({ locked: false, by: "none" });
  expect(d({ unlock: ["mod:kiln"] }, "kiln", "chat", "a", true)).toEqual({ locked: true, by: "synced" });
  expect(d({ lock: ["chat"] }, "kiln", "chat", "a")).toEqual({ locked: true, by: "config" });
  expect(d({ lock: ["chat:a"] }, "kiln", "chat", "a")).toEqual({ locked: true, by: "entry" });
});

test("a client config's entries are never synced by themselves", () => {
  const c = cfg("m-client", "m", "client", [["a", true]]);
  expect(decideAll(NO_RULES, [c])[0].entries[0]).toMatchObject({ locked: false, by: "none" });
  expect(decideAll(rules({ lockAll: true }), [c])[0].entries[0]).toMatchObject({ locked: true, by: "lockAll" });
  const s = cfg("m", "m", "server", [["a", true]]);
  expect(decideAll(NO_RULES, [s])[0].entries[0]).toMatchObject({ locked: true, by: "synced" });
});

// ------------------------------------------------------------------------------------------------- the switches ----

function cfg(id: string, mod: string, kind: LockableConfig["kind"], entries: [string, boolean][], extra: Partial<LockableConfig> = {}): LockableConfig {
  return {
    id, mod, modName: null, kind, source: "running", sections: [],
    entries: entries.map(([path, synced]) => ({ path, type: "int", comment: null, synced, personal: null, locked: false, by: "none" as const })),
    ...extra,
  };
}
const WORLD = [
  cfg("busy-hands", "busy-hands", "common", [["speed", false], ["pvp.damageFactor", false], ["pvp.enabled", true]]),
  cfg("busy-hands-client", "busy-hands", "client", [["bloom", false], ["radius", false]]),
  cfg("sky", "sky", "server", [["weather", false]]),
  cfg("chat", "kiln", "common", [["max", false]]),
  cfg("sync", "kiln", "common", [["sendContent", false]]),
];
const locked = (r: LockRules, c: LockableConfig, path: string) => {
  const e = c.entries.find((x) => x.path === path)!;
  return decide(r, c.mod, c.id, path, e.synced && c.kind !== "client").locked;
};

test("lock all sets lockAll and nothing else", () => {
  const r = rules({ lock: ["x"], unlock: ["y"] });
  expect(toggleAll(r, true)).toEqual({ lockAll: true, lock: ["x"], unlock: ["y"] });
  expect(toggleAll(toggleAll(r, true), false)).toEqual(r);
});

test("a mod's switch under lockAll: off adds mod:m to unlock and drops the mod's own rules; on again drops it", () => {
  const start = rules({ lockAll: true, lock: ["busy-hands:speed", "sky"], unlock: ["busy-hands-client:radius", "mod:other"] });
  const off = toggleMod(start, WORLD, "busy-hands", false);
  expect(off).toEqual({ lockAll: true, lock: ["sky"], unlock: ["mod:other", "mod:busy-hands"] });
  expect(modState(off, WORLD, "busy-hands")).toBe("off");
  for (const c of WORLD.filter((x) => x.mod === "busy-hands")) for (const e of c.entries) expect(locked(off, c, e.path)).toBe(false);
  // back on: with lockAll on nothing is needed, so no rule is added
  const on = toggleMod(off, WORLD, "busy-hands", true);
  expect(on).toEqual({ lockAll: true, lock: ["sky"], unlock: ["mod:other"] });
  expect(modState(on, WORLD, "busy-hands")).toBe("on");
});

test("a mod's switch without lockAll: on adds mod:m to lock, off takes it away again (no unlock rule is added)", () => {
  const on = toggleMod(NO_RULES, WORLD, "sky", true);
  expect(on).toEqual({ lockAll: false, lock: ["mod:sky"], unlock: [] });
  const off = toggleMod(on, WORLD, "sky", false);
  expect(off).toEqual(NO_RULES);
  // busy-hands has a synced entry: locked by the author already, so off needs an unlock rule
  expect(modState(NO_RULES, WORLD, "busy-hands")).toBe("mixed");
  expect(toggleMod(NO_RULES, WORLD, "busy-hands", false)).toEqual({ lockAll: false, lock: [], unlock: ["mod:busy-hands"] });
});

test("a mod whose entries differ shows mixed, and a click on it locks", () => {
  const r = rules({ lock: ["mod:busy-hands"], unlock: ["busy-hands-client:radius", "busy-hands:pvp"] });
  expect(modState(r, WORLD, "busy-hands")).toBe("mixed");
  expect(configState(r, WORLD[0])).toBe("mixed");
  expect(configState(r, WORLD[1])).toBe("mixed");
  expect(clickTarget("mixed")).toBe(true);
  expect(clickTarget("off")).toBe(true);
  expect(clickTarget("on")).toBe(false);
  // locking the mixed mod drops the exceptions below it and keeps one rule
  expect(toggleMod(r, WORLD, "busy-hands", true)).toEqual({ lockAll: false, lock: ["mod:busy-hands"], unlock: [] });
  expect(lockCounts(r, WORLD.filter((c) => c.mod === "busy-hands"))).toEqual({ locked: 2, total: 5 });
});

test("a config's switch drops its own rules and the entries' below it", () => {
  const r = rules({ lock: ["busy-hands-client:radius", "sky"], unlock: ["busy-hands-client", "mod:busy-hands", "busy-hands-client:bloom"] });
  const on = toggleConfig(r, WORLD, "busy-hands-client", true);
  expect(on).toEqual({ lockAll: false, lock: ["sky", "busy-hands-client"], unlock: ["mod:busy-hands"] });
  expect(configState(on, WORLD[1])).toBe("on");
  // off, where the rules above leave it locked: one unlock rule; where they leave it open: none
  expect(toggleConfig(rules({ lockAll: true }), WORLD, "busy-hands-client", false)).toEqual({ lockAll: true, lock: [], unlock: ["busy-hands-client"] });
  expect(toggleConfig(on, WORLD, "busy-hands-client", false)).toEqual({ lockAll: false, lock: ["sky"], unlock: ["mod:busy-hands"] });
  // a config the list does not have: nothing changes
  expect(toggleConfig(r, WORLD, "nope", true)).toBe(r);
});

test("an entry's switch adds its own rule; back to what the rules above give removes it (no rule added)", () => {
  const base = rules({ lock: ["mod:busy-hands"] });
  const off = toggleEntry(base, WORLD, "busy-hands-client", "radius", false);
  expect(off).toEqual({ lockAll: false, lock: ["mod:busy-hands"], unlock: ["busy-hands-client:radius"] });
  expect(locked(off, WORLD[1], "radius")).toBe(false);
  expect(locked(off, WORLD[1], "bloom")).toBe(true);
  expect(toggleEntry(off, WORLD, "busy-hands-client", "radius", true)).toEqual(base);
  // already what the switch asks: no rule
  expect(toggleEntry(base, WORLD, "busy-hands-client", "radius", true)).toEqual(base);
  expect(toggleEntry(NO_RULES, WORLD, "sky", "weather", false)).toEqual(NO_RULES);
  // lock one entry of an open mod
  expect(toggleEntry(NO_RULES, WORLD, "sky", "weather", true)).toEqual({ lockAll: false, lock: ["sky:weather"], unlock: [] });
  // the entry's rule is the exact one: a case-insensitive spelling of it goes too
  expect(toggleEntry(rules({ lock: ["SKY:Weather"] }), WORLD, "sky", "weather", false)).toEqual(NO_RULES);
});

test("an entry under a section rule: its own rule goes beyond the section's and the section's stays", () => {
  const sec = rules({ lock: ["busy-hands:pvp"] });
  expect(locked(sec, WORLD[0], "pvp.damageFactor")).toBe(true);
  const off = toggleEntry(sec, WORLD, "busy-hands", "pvp.damageFactor", false);
  expect(off).toEqual({ lockAll: false, lock: ["busy-hands:pvp"], unlock: ["busy-hands:pvp.damageFactor"] });
  expect(locked(off, WORLD[0], "pvp.enabled")).toBe(true);
  expect(toggleEntry(off, WORLD, "busy-hands", "pvp.damageFactor", true)).toEqual(sec);
});

test("Kiln's own configs: lockAll and mod: do not reach them, so the switch writes config rules", () => {
  expect(modState(rules({ lockAll: true }), WORLD, "kiln")).toBe("off");
  const on = toggleMod(NO_RULES, WORLD, "kiln", true);
  expect(on).toEqual({ lockAll: false, lock: ["chat"], unlock: [] });
  expect(JSON.stringify(on)).not.toContain("mod:kiln");
  expect(modState(on, WORLD, "kiln")).toBe("on");
  expect(toggleMod(on, WORLD, "kiln", false)).toEqual(NO_RULES);
  // sync is never locked and never counted
  expect(lockCounts(on, WORLD.filter((c) => c.mod === "kiln"))).toEqual({ locked: 1, total: 1 });
});

test("the other rules stay as they are: other mods, configs the list lacks, junk; lists have no repeats", () => {
  const start = rules({ lock: ["mod:ghost", "ghost-client:x", "junk:", "SKY"], unlock: ["mod:ghost", "mod:ghost"] });
  const next = toggleMod(start, WORLD, "busy-hands", true);
  expect(next.lock).toEqual(["mod:ghost", "ghost-client:x", "junk:", "SKY", "mod:busy-hands"]);
  expect(next.unlock).toEqual(["mod:ghost", "mod:ghost"]);
  // the mod's own rule, written by hand in another spelling, is replaced by the canonical one, not repeated
  const twice = toggleMod(rules({ lock: ["MOD:SKY"] }), WORLD, "sky", true);
  expect(twice.lock).toEqual(["mod:sky"]);
  // a list a switch adds to loses its repeats
  expect(toggleMod(rules({ lock: ["a:x", "A:X", "a:x"] }), WORLD, "sky", true).lock).toEqual(["a:x", "mod:sky"]);
});

test("what a flip writes: only the lists that changed, the switch first", () => {
  const a = rules({ lockAll: true, lock: ["x"], unlock: ["y"] });
  expect(ruleWrites(a, a)).toEqual([]);
  expect(ruleWrites(a, toggleAll(a, false))).toEqual([{ path: "lockAll", value: false }]);
  expect(ruleWrites(a, { ...a, unlock: ["y", "mod:m"] })).toEqual([{ path: "unlock", value: ["y", "mod:m"] }]);
  expect(ruleWrites(a, { lockAll: false, lock: [], unlock: ["z"] })).toEqual([
    { path: "lockAll", value: false }, { path: "unlock", value: ["z"] }, { path: "lock", value: [] },
  ]);
  expect(sameRules(a, { ...a })).toBe(true);
  expect(sameRules(a, { ...a, lock: ["x", "x2"] })).toBe(false);
});

test("rules from a values document, as Kiln reads it: keys in any case, wrong kinds are no rule", () => {
  expect(parseRules({ lockAll: true, lock: ["a", 3, "b"], unlock: ["c"] })).toEqual({ lockAll: true, lock: ["a", "b"], unlock: ["c"] });
  expect(parseRules({ LOCKALL: true, Lock: ["a"] })).toEqual({ lockAll: true, lock: ["a"], unlock: [] });
  expect(parseRules({ lockAll: "yes", lock: "a", unlock: { x: 1 } })).toEqual(NO_RULES);
  for (const v of [null, undefined, [], "x", 3]) expect(parseRules(v)).toEqual(NO_RULES);
});

// -------------------------------------------------------------------------------------------- hints and names ----

test("hints: the author's mark with or without a reason, a client config, [Synced]", () => {
  const c = cfg("m", "m", "common", [["a", true], ["pvp.x", false], ["b", false]], {
    sections: [{ path: "pvp", comment: null, synced: false, personal: "only changes what you see" }],
  });
  c.entries[0].personal = "";
  expect(entryHints(c, c.entries[0])).toEqual([{ kind: "personal", reason: "" }, { kind: "synced" }]);
  // the section's mark covers the entries under it
  expect(entryHints(c, c.entries[1])).toEqual([{ kind: "personal", reason: "only changes what you see" }]);
  expect(entryHints(c, c.entries[2])).toEqual([]);
  const client = cfg("m-client", "m", "client", [["a", true]]);
  expect(entryHints(client, client.entries[0])).toEqual([{ kind: "client" }]);
  client.entries[0].personal = "your own camera";
  expect(entryHints(client, client.entries[0])).toEqual([{ kind: "personal", reason: "your own camera" }, { kind: "client" }]);
});

test("names from keys, mods grouped by name with Kiln's own last and the sync switches left out", () => {
  expect(entryName("pvp.damageFactor")).toBe("Damage Factor");
  expect(entryName("auto_loot-radius")).toBe("Auto loot radius");
  expect(entryName("radius")).toBe("Radius");
  const g = groupByMod([...WORLD, cfg("zed", "zed", "common", [["a", false]], { modName: "Alpha Zed" })], new Map([["sky", "Skyfall"]]));
  expect(g.map((x) => x.name)).toEqual(["Alpha Zed", "busy-hands", "Skyfall", "kiln"]);
  expect(g.find((x) => x.mod === "busy-hands")!.configs.map((c) => c.id)).toEqual(["busy-hands", "busy-hands-client"]);
  expect(g.find((x) => x.mod === "kiln")!.configs.map((c) => c.id)).toEqual(["chat"]);
});

// ---------------------------------------------------------------------------------------- the stopped server ----

function snap(id: string, mod: string, kind: string | null, entries: [string, boolean][], over: Partial<SchemaSnapshot> = {}): SchemaSnapshot {
  return {
    format: 1, source: "kiln", file: `${id}.json`, valueFormat: "jsonc", id, mod, modVersion: "1.0.0", kind, written: null, kiln: null,
    sections: [{ path: "pvp", comment: null, synced: false, personal: "why" }],
    entries: entries.map(([path, synced]) => ({ path, type: "int", comment: null, default: 1, requiresRestart: false, synced })),
    ...over,
  };
}

test("a stopped server's model: Kiln's snapshots with their decisions, files or defaults, sorted by mod then id", () => {
  const model = assembleOffline(rules({ lock: ["mod:busy-hands"], unlock: ["busy-hands-client:radius"] }), [
    { schema: snap("sky", "sky", "server", [["weather", true]]), hasFile: true, modName: "Skyfall" },
    { schema: snap("busy-hands-client", "busy-hands", "client", [["bloom", false], ["radius", false]]), hasFile: false },
    { schema: snap("busy-hands", "busy-hands", "common", [["speed", false]]), hasFile: true },
    // not listed: EMF's, a kind Kiln does not know, Kiln's sync and the lock file, a repeat
    { schema: snap("beast", "beast", "common", [["a", false]], { source: "emf" }), hasFile: true },
    { schema: snap("odd", "odd", null, [["a", false]]), hasFile: true },
    { schema: snap("odd2", "odd", "weird", [["a", false]]), hasFile: true },
    { schema: snap("sync", "kiln", "common", [["sendContent", false]]), hasFile: true },
    { schema: snap("locked-settings", "kiln", "common", [["lockAll", false]]), hasFile: true },
    { schema: snap("SKY", "sky", "server", [["weather", true]]), hasFile: true },
  ]);
  expect(model.map((c) => `${c.mod}/${c.id}/${c.kind}/${c.source}`)).toEqual([
    "busy-hands/busy-hands/common/file",
    "busy-hands/busy-hands-client/client/defaults",
    "sky/sky/server/file",
  ]);
  expect(model[0].entries[0]).toMatchObject({ path: "speed", locked: true, by: "mod" });
  expect(model[1].entries.map((e) => [e.path, e.locked, e.by])).toEqual([["bloom", true, "mod"], ["radius", false, "entry"]]);
  expect(model[2]).toMatchObject({ modName: "Skyfall" });
  expect(model[2].entries[0]).toMatchObject({ locked: true, by: "synced" });
  expect(model[0].sections[0]).toEqual({ path: "pvp", comment: null, synced: false, personal: "why" });
  // the author's hint comes through from the snapshot
  const p = assembleOffline(NO_RULES, [{ schema: snap("m", "m", "common", [["pvp.x", false]], { entries: [{ path: "pvp.x", type: "int", comment: "c", default: 1, requiresRestart: false, synced: false, personal: "" }] }), hasFile: true }]);
  expect(p[0].entries[0]).toMatchObject({ personal: "", comment: "c" });
});

test("what Use my settings offers: the player's client configs of a mod the server has, missing or only as defaults", () => {
  const server = [
    cfg("busy-hands", "busy-hands", "common", [["a", false]]),
    cfg("busy-hands-client", "busy-hands", "client", [["a", false]], { source: "defaults" }),
    cfg("sky-client", "sky", "client", [["a", false]], { source: "file" }),
    cfg("sync", "kiln", "common", [["a", false]]),
  ];
  const own = [
    { file: "busy-hands-client.json", id: "busy-hands-client", mod: "busy-hands", entries: 2 },
    { file: "sky-client.json", id: "sky-client", mod: "sky", entries: 1 },
    { file: "sky-hud-client.json", id: "sky-hud-client", mod: "SKY", entries: 3 },
    { file: "other-client.json", id: "other-client", mod: "other", entries: 1 },
    { file: "sync.json", id: "sync", mod: "kiln", entries: 1 },
  ];
  const o = ownOffers(own, server);
  expect(o.missing.map((x) => x.id)).toEqual(["sky-hud-client"]);
  expect(o.fill.map((x) => x.id)).toEqual(["busy-hands-client"]);
  // a mod the server has with no config there at all (a client-only mod): offered too; Kiln's own never
  const withMods = ownOffers(own, server, ["Other", "kiln"]);
  expect(withMods.missing.map((x) => x.id)).toEqual(["sky-hud-client", "other-client"]);
});
