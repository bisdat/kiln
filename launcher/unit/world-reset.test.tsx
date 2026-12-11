// Reset world (0.2.0-dev.32.37): the flow's steps (stop only when it runs, start only when chosen), who resets which
// server (the launcher, the game host's panel, that machine), the card on the World rules page for each, and the reset in
// the Servers list's "Recent". Clicks, the dialog and the flow on a mock server: tests/server-world-reset.spec.ts.
//   bun test unit/world-reset.test.tsx
import { afterEach, expect, test } from "bun:test";
import { renderToStaticMarkup } from "react-dom/server";
import { configureAdmin, type AdminWorldReset } from "../src/api/admin";
import type { ServerStatus } from "../src/api/commands";
import { WorldResetCardView } from "../src/admin/pages/WorldResetCard";
import { t } from "../src/i18n";
import { activitySentence, validEntry } from "../src/pages/servers/activityLog";
import { runsNow, worldResetFlow, worldResetKind } from "../src/pages/servers/worldReset";

afterEach(() => configureAdmin({ transport: null }));

const keys = (running: boolean, startAfter: boolean) => worldResetFlow({ id: "lab", name: "Lab server", running, startAfter }).steps.map((s) => s.key);

test("the flow: a stop only when the server runs, the backup and reset, a start only when chosen", () => {
  expect(keys(true, true)).toEqual(["stop", "reset", "start"]);
  expect(keys(true, false)).toEqual(["stop", "reset"]);
  expect(keys(false, true)).toEqual(["reset", "start"]);
  expect(keys(false, false)).toEqual(["reset"]);
  const f = worldResetFlow({ id: "lab", name: "Lab server", running: true, startAfter: true });
  expect(f.kind).toBe("reset");
  expect(f.title).toBe("Resetting the world of Lab server");
  // the reset step's result is the flow's: the done line names the backup
  expect(f.steps.find((s) => s.result)?.key).toBe("reset");
  expect(f.detail?.({ backup: { name: "lab-savegame-x.tar.gz", created: "", bytes: 1, source: "kilnctl" }, removed: ["savegame"], files: 3 }))
    .toBe("The old world is in Backups: lab-savegame-x.tar.gz");
  // a running server starts "again"
  expect(f.steps[2].label).toBe(t("servers.activity.stepStartAgain"));
});

test("who resets the world: the launcher for a folder on this PC, the host's panel for a rented one, that machine for a remote one", () => {
  expect(worldResetKind({ kind: "local", dir: "/srv/lab", runner: "kilnctl" })).toBe("local");
  expect(worldResetKind({ kind: "local", dir: "C:\\srv\\lab", runner: "windows" })).toBe("local");
  expect(worldResetKind({ kind: "remote", dir: null, runner: "rented" })).toBe("rented");
  expect(worldResetKind({ kind: "remote", dir: null, runner: "remote" })).toBe("remote");
  expect(worldResetKind({ kind: "local", dir: null, runner: "steam" })).toBe("remote");
});

test("a server that runs, starts or stops is stopped first", () => {
  const st = (state: ServerStatus["state"], pid: number | null) => ({ id: "lab", state, pid } as ServerStatus);
  expect(runsNow(st("running", 1))).toBe(true);
  expect(runsNow(st("starting", null))).toBe(true);
  expect(runsNow(st("stopping", null))).toBe(true);
  expect(runsNow(st("stopped", null))).toBe(false);
  expect(runsNow(st("unknown", null))).toBe(false);
  expect(runsNow(undefined)).toBe(false);
});

const local = (o: Partial<AdminWorldReset> = {}): AdminWorldReset => ({ kind: "local", name: "Lab server", running: false, busy: false, reset: async () => true, ...o });

test("the card: a red button for a server on this PC, the host's panel for a rented one, words only for a remote one, nothing without the host", () => {
  expect(renderToStaticMarkup(<WorldResetCardView reset={undefined} />)).toBe("");
  const h = renderToStaticMarkup(<WorldResetCardView reset={local()} />);
  expect(h).toContain("Reset the world");
  expect(h).toContain("The current world goes into Backups first.");
  expect(h).toMatch(/<button[^>]*k-btn-danger[^>]*>Reset the world…<\/button>/);
  // busy: the button waits
  expect(renderToStaticMarkup(<WorldResetCardView reset={local({ busy: true })} />)).toMatch(/<button[^>]*disabled=""[^>]*>Reset the world…/);
  const rented = renderToStaticMarkup(<WorldResetCardView reset={local({ kind: "rented", openPanel: () => {} })} />);
  expect(rented).toContain("reset its world from the host&#x27;s panel");
  expect(rented).toContain("Open the host&#x27;s panel");
  expect(rented).not.toContain("Reset the world…");
  expect(renderToStaticMarkup(<WorldResetCardView reset={local({ kind: "rented" })} />)).not.toContain("Open the host");
  const remote = renderToStaticMarkup(<WorldResetCardView reset={local({ kind: "remote" })} />);
  expect(remote).toContain("This server runs on another machine");
  expect(remote).not.toContain("<button");
});

test("a reset in the Servers list's Recent", () => {
  const e = { at: Date.now(), serverId: "lab", kind: "reset" as const, state: "done" as const, ms: 4_000, steps: ["stop", "reset", "start"] };
  expect(validEntry(e)).toBe(true);
  expect(activitySentence(e, t)).toMatch(/^World reset in /);
  expect(activitySentence({ ...e, state: "failed", reason: "no world yet" }, t)).toContain("World reset");
});
