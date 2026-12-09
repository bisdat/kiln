import { expect, test } from "bun:test";
import type { BootJson, BootState, GameStatus, LaunchMode } from "../src/api/commands";
import { playState } from "../src/shell/gameState";

const t0 = Date.parse("2026-11-07T12:00:00Z");
const absent: BootState = { boot: null, mods: null, native: null, stale: true, log: null };
const status = (over: Partial<GameStatus> = {}): GameStatus => ({
  id: "g", running: true, pid: 42, started: new Date(t0).toISOString(), steamUpdating: false,
  runtime: { installed: true } as GameStatus["runtime"], activeProfile: null, playOncePending: false, boot: null, launchOptions: null, ...over,
});
const memo = (mode: LaunchMode = "profile") => ({ at: t0, mode, seen: t0 });

test("the flag grace is 30 seconds and the no-boot grace is 60 seconds", () => {
  const flagged = status({ playOncePending: true });
  expect(playState(flagged, absent, memo("no-mods"), t0 + 29_999).starting).toBe(true);
  expect(playState(flagged, absent, memo("no-mods"), t0 + 30_000).kilnMissing).toBe(true);
  expect(playState(status(), absent, memo(), t0 + 59_999).starting).toBe(true);
  const late = playState(status(), absent, memo(), t0 + 60_000);
  expect(late.kilnMissing).toBe(true);
  expect(late.view.label).toBe("No Kiln");
  expect(late.starting).toBe(false);
});

test("missing, invalid and future process timestamps use observation time for both graces", () => {
  for (const started of [null, undefined, "broken", new Date(t0 + 86_400_000).toISOString()]) {
    const flagged = status({ started, playOncePending: true });
    const m = { ...memo("no-mods"), seen: t0 + 10_000 };
    expect(playState(flagged, absent, m, t0 + 39_999).kilnMissing).toBe(false);
    expect(playState(flagged, absent, m, t0 + 40_000).kilnMissing).toBe(true);
    expect(playState(status({ started }), absent, m, t0 + 69_999).kilnMissing).toBe(false);
    expect(playState(status({ started }), absent, m, t0 + 70_000).kilnMissing).toBe(true);
  }
});

test("a long wait for Steam does not count as time the process has run", () => {
  const m = { ...memo(), seen: t0 + 180_000 };
  const s = status({ started: null });
  expect(playState(s, absent, m, t0 + 190_000).starting).toBe(true);
  expect(playState(s, absent, m, t0 + 190_000).kilnMissing).toBe(false);
  expect(playState(s, absent, { ...m, mode: "vanilla" }, t0 + 190_000).view.phase).toBe("vanilla");
});

test("vanilla is never missing or waiting for Kiln, even with an unconsumed flag", () => {
  for (const seconds of [0, 29, 30, 60, 600]) {
    const v = playState(status({ playOncePending: true }), absent, memo("vanilla"), t0 + seconds * 1000);
    expect(v.kilnMissing).toBe(false);
    expect(v.starting).toBe(false);
    expect(v.view.phase).toBe("vanilla");
  }
});

test("a fresh boot overrides a leftover flag and old launcher mode", () => {
  const boot = { pid: 42, kiln: "0.2.0", profile: { name: "My mods" }, playOnce: { mode: "none", nonce: null } } as BootJson;
  const fresh = { ...absent, boot, stale: false };
  const s = status({ playOncePending: true });
  expect(playState(s, fresh, memo(), t0 + 600_000).kilnMissing).toBe(false);
  expect(playState(s, fresh, memo("vanilla"), t0 + 600_000).view.phase).toBe("running");
  expect(playState(s, { ...fresh, stale: true }, memo(), t0 + 600_000).kilnMissing).toBe(true);
});

test("stopped, updating, uninstalled and unobserved external starts are not missing", () => {
  for (const over of [{ running: false }, { steamUpdating: true }, { runtime: { installed: false } as GameStatus["runtime"] }]) {
    expect(playState(status({ playOncePending: true, ...over }), absent, memo(), t0 + 600_000).kilnMissing).toBe(false);
  }
  expect(playState(status(), absent, {}, t0 + 600_000).kilnMissing).toBe(false);
  expect(playState(undefined, absent, memo(), t0 + 600_000).kilnMissing).toBe(false);
});

test("an update Steam only queued does not hide a missing Kiln, nor say 'updating'", () => {
  const s = playState(status({ playOncePending: true, steamUpdateQueued: true }), absent, memo(), t0 + 600_000);
  expect(s.kilnMissing).toBe(true);
  expect(s.view.phase).not.toBe("updating");
});

test("PreferSystem32 stops boot wait at once instead of hanging on Starting", () => {
  const withSteamFlag: BootState = {
    ...absent,
    preferSystem32: { pid: 42, steamPrefersSystem32: true, launcherPrefersSystem32: false },
  };
  const steamCase = playState(status({ playOncePending: true }), withSteamFlag, memo(), t0);
  expect(steamCase.starting).toBe(false);
  expect(steamCase.kilnMissing).toBe(true);
  expect(steamCase.preferSystem32).toEqual(withSteamFlag.preferSystem32);
  expect(steamCase.view.word).toBe("noKiln");
  expect(steamCase.view.detail).toBe("Windows blocked Kiln's DLL (Prefer System32)");

  const gameOnlyFlag: BootState = {
    ...absent,
    preferSystem32: { pid: 42, steamPrefersSystem32: false, launcherPrefersSystem32: false },
  };
  const gameCase = playState(status(), gameOnlyFlag, memo(), t0 + 1000);
  expect(gameCase.starting).toBe(false);
  expect(gameCase.kilnMissing).toBe(true);
  expect(gameCase.preferSystem32?.steamPrefersSystem32).toBe(false);

  // External Steam start (no launcher memo) still detects PreferSystem32 immediately.
  const external = playState(status(), withSteamFlag, {}, t0);
  expect(external.kilnMissing).toBe(true);
  expect(external.preferSystem32?.pid).toBe(42);

  // Stale PID, absent flag, vanilla mode, and a fresh boot never trigger PreferSystem32 warning.
  const otherPid: BootState = { ...absent, preferSystem32: { pid: 99, steamPrefersSystem32: true, launcherPrefersSystem32: false } };
  expect(playState(status({ pid: 42 }), otherPid, memo(), t0 + 1000).starting).toBe(true);
  expect(playState(status({ pid: 42 }), otherPid, memo(), t0 + 1000).preferSystem32).toBeNull();
  expect(playState(status(), absent, memo(), t0 + 1000).starting).toBe(true);
  expect(playState(status(), absent, memo(), t0 + 1000).preferSystem32).toBeNull();
  expect(playState(status(), withSteamFlag, memo("vanilla"), t0).view.phase).toBe("vanilla");
  expect(playState(status(), withSteamFlag, memo("vanilla"), t0).preferSystem32).toBeNull();

  // Closing the game and relaunching cleanly clears PreferSystem32 and returns to normal boot wait / running.
  const stopped = playState(status({ running: false, pid: null }), withSteamFlag, memo(), t0 + 2000);
  expect(stopped.preferSystem32).toBeNull();
  expect(stopped.kilnMissing).toBe(false);
  const cleanSecondLaunch = playState(status({ pid: 42 }), absent, memo(), t0 + 3000);
  expect(cleanSecondLaunch.starting).toBe(true);
  expect(cleanSecondLaunch.kilnMissing).toBe(false);
  expect(cleanSecondLaunch.preferSystem32).toBeNull();
  const cleanBoot = { pid: 42, kiln: "0.2.0", profile: { name: "My mods" }, playOnce: { mode: "none", nonce: null } } as BootJson;
  const bootedAfter = playState(status({ pid: 42 }), { ...withSteamFlag, boot: cleanBoot, stale: false }, memo(), t0 + 3000);
  expect(bootedAfter.preferSystem32).toBeNull();
  expect(bootedAfter.kilnMissing).toBe(false);
  expect(bootedAfter.view.phase).toBe("running");
});
