// (0.2.0-dev.32.9) What needs the player while the launcher is out of sight, said as desktop notifications (the owner,
// 12-01: a launcher that is hidden, minimised or closed to the tray while the game runs must still offer its updates).
// The page decides what an event is and its words; the backend decides whether it shows (src-tauri/src/notify.rs: once
// per key for the whole run, only while the window is out of sight, never more than a few a minute, Settings' switch).
// Four kinds:
// - a Kiln update: the launcher's own update (it brings the Kiln runtime) found, or downloaded and waiting for a restart;
// - mod updates: mods the last check found a new version for; one notification for the new ones together, each mod and
//   version once (a later check that finds one more names that one, never the ones before);
// - mods that did not start at the last start: the Play page's strip, its own data and rules (shell/startFailures.ts)
//   never while the game runs (32.11: its own toast at the main menu says it; startEvent's `quiet`);
// - a game version Kiln has not verified (Steam updated the game; the Play page's banner);
// - (0.2.0-dev.32.35) a question from the player's AI assistant (mcpAskEvent; it waits 2 minutes for the player's Yes).
// A click brings the launcher forward on the page that says it (routeOf; shell/TrayHost.tsx).
import type { BuildCheck, FeedAnnouncement, McpAsk, NotifyTarget, StartFailure, TrayNote, UpdateStatus } from "../api/commands";
import { buildLabel } from "../api/channel";
import { hasUpdate, type CheckReport } from "../api/updates";
import { currentLocale, t } from "../i18n";
import { askText } from "./mcpConfirm";

/** The tray_status query. */
export const trayKey = ["tray_status"] as const;

/** One event, with its words in the launcher's language. */
export interface NotifyEvent {
  key: string;
  target: NotifyTarget;
  title: string;
  body: string;
  /** Decided without a notification by the backend ledger too: the game shows it itself. */
  quiet?: boolean;
}

/** At most this many names in a notification; the rest are counted. */
export const NAMES_SHOWN = 3;

/** "Vein Miner, Auto Loot and 2 more", in the launcher's language. */
export function nameList(names: string[], max = NAMES_SHOWN): string {
  const shown = names.slice(0, max);
  const more = names.length - shown.length;
  const parts = more > 0 ? [...shown, t("shell.tray.notify.more", { count: more })] : shown;
  try {
    return new Intl.ListFormat(currentLocale(), { style: "long", type: "conjunction" }).format(parts);
  } catch {
    return parts.join(", ");
  }
}

/** The launcher's update: found (not skipped), or downloaded and waiting for its restart (not a channel switch: its
 *  dialog says that one). Direct builds only (the caller passes null in the Nexus build). */
export function kilnUpdateEvent(s: UpdateStatus | null | undefined): NotifyEvent | null {
  if (!s) return null;
  if (s.phase === "available" && s.available) {
    const v = s.available.version;
    return { key: `kiln-update:available:${v}`, target: "update", title: t("shell.tray.notify.updateTitle"), body: t("shell.tray.notify.updateBody", { build: buildLabel(v) }) };
  }
  if (s.phase === "ready" && s.ready && !s.switching) {
    const v = s.ready.version;
    return { key: `kiln-update:ready:${v}`, target: "update", title: t("shell.tray.notify.readyTitle"), body: t("shell.tray.notify.readyBody", { build: buildLabel(v) }) };
  }
  return null;
}

/** The mods with an update in a check's result, each as "<kind>/<id>@<new version>" and its name, in a stable order.
 *  Only mods with a source (a status without one is never an update). */
export function modUpdateItems(r: CheckReport | null | undefined): { item: string; name: string }[] {
  return (r?.mods ?? [])
    .filter((m) => !!m.source && hasUpdate(m))
    .map((m) => ({ item: `${m.libraryRef.kind}/${m.libraryRef.id}@${m.candidateVersion ?? ""}`, name: m.name || m.libraryRef.id }))
    .sort((a, b) => (a.item < b.item ? -1 : a.item > b.item ? 1 : 0));
}

/** One notification for the updates not told before (`told`: items already sent, whatever came of them); null: none new. */
export function modUpdatesEvent(items: { item: string; name: string }[], told: ReadonlySet<string>): NotifyEvent | null {
  const fresh = items.filter((i) => !told.has(i.item));
  if (!fresh.length) return null;
  return {
    key: `mod-updates:${fresh.map((i) => i.item).join(",")}`, target: "mods",
    title: t("shell.tray.notify.modsTitle", { count: fresh.length }), body: nameList(fresh.map((i) => i.name)),
  };
}

/** The last start's mods that did not start (`failed`: shell/startFailures.ts noticeFailures, so the strip's rules: not
 *  while a new start is on its way, not after the player dismissed it); `key`: that start's (startKey). */
export function startEvent(key: string | null, failed: StartFailure[], ctx: { gameRunning?: boolean } = {}): NotifyEvent | null {
  if (!key || !failed.length) return null;
  return {
    key: `mod-start:${key}`, target: "start", title: t("play.modStart.title", { count: failed.length }), body: nameList(failed.map((f) => f.name || f.id)),
    // (notice-dup, 32.11) the running game says it itself (Kiln's toast at its main menu, Kiln.Ui ModStartNotice): a
    // desktop notification beside it was the same news twice, bottom right with the system's sound. Decided, not shown:
    // that start is never notified later either (the game closed, the strip still lists it)
    ...(ctx.gameRunning ? { quiet: true } : {}),
  };
}

/** A game version Kiln has not verified (the exe as it is now: GameStatus.build), not while Steam still changes the
 *  game's files. One per game and exe.
 *  (review) Only after the game was updated while this page ran ("Enshrouded was updated"): the exe's build differs from
 *  the one this page first saw for the game (`first`, NotifyMemory.firstBuild). A build first seen unverified is the
 *  Play page's banner (in sight at the start), and a moment where Kiln's own install leaves the game's build records
 *  half written, or a Steam verify that rewrites the same exe, is the same build: no game update. */
export function buildEvent(gameId: string | null | undefined, status: { build?: BuildCheck; steamUpdating?: boolean } | null | undefined,
  first: string | undefined): NotifyEvent | null {
  const b = status?.build;
  if (!gameId || !b || b.known || status?.steamUpdating || !first || first === b.sha256) return null;
  return { key: `game-build:${gameId}:${b.sha256}`, target: "build", title: t("shell.tray.notify.buildTitle"), body: t("shell.tray.notify.buildBody") };
}

/** (0.2.0-dev.32.35) A question from the player's AI assistant (shell/mcpConfirm.ts), one notification each: asked while
 *  the launcher is in the tray, minimised or behind the game, the player learns of it before its time is up (no answer
 *  is No). The question itself in the player's language; a click brings the launcher forward, where the popup is. */
export function mcpAskEvent(a: McpAsk): NotifyEvent {
  return { key: `mcp-ask:${a.id}`, target: "ask", title: t("mcpConfirm.heading"), body: askText(a).title };
}

/** What this page sent: each event once (the backend decides each key once per run as well: a page loaded again sends
 *  again and nothing shows twice), and the mod updates told, so a later check names only new ones. */
export class NotifyMemory {
  readonly sent = new Set<string>();
  readonly modItems = new Set<string>();
  /** The exe build this page first saw, per game (buildEvent's `first`). */
  readonly builds = new Map<string, string>();

  /** The build this page first saw for `gameId`; `sha` (the status's now) is it when none was seen before. */
  firstBuild(gameId: string | null | undefined, sha: string | null | undefined): string | undefined {
    if (!gameId) return undefined;
    if (sha && !this.builds.has(gameId)) this.builds.set(gameId, sha);
    return this.builds.get(gameId);
  }

  /** The events to send now (each key once); `items`: the mod updates the result has now, told from here on. */
  take(events: (NotifyEvent | null)[], items: { item: string }[] = []): NotifyEvent[] {
    const out: NotifyEvent[] = [];
    for (const e of events) {
      if (!e || this.sent.has(e.key)) continue;
      this.sent.add(e.key);
      // Quiet events also reach the backend ledger: this page's memory is lost on a frontend reload.
      out.push(e);
    }
    for (const i of items) this.modItems.add(i.item);
    return out;
  }
}

/** The request for one event: the button's word, and what the page knows of being in sight. */
export function toNote(e: NotifyEvent, ctx: { pageVisible: boolean; gameRunning: boolean }): TrayNote {
  return { ...e, action: t("shell.tray.menu.open"), pageVisible: ctx.pageVisible, gameRunning: ctx.gameRunning };
}

export function announcementEvents(announcements: readonly FeedAnnouncement[]): NotifyEvent[] {
  return announcements
    .filter((a) => a.severity === "critical" || a.notify === true)
    .map((ann) => ({
      key: `announcement:${ann.id}`,
      target: "notice" as const,
      title: ann.title,
      body: ann.body?.trim() || ann.title,
    }));
}

export function announcementEvent(announcements: readonly FeedAnnouncement[]): NotifyEvent | null {
  return announcementEvents(announcements)[0] ?? null;
}

/** The page a notification opens: Play says every kind (the update's notice opens over it, the main list has the mods'
 *  update links, the strip of mods that did not start, the banner of an unverified game version, and live feed notices).
 *  null: the page as it is (an AI assistant's question: its popup shows on every page). */
export function routeOf(target: NotifyTarget | undefined): string | null {
  switch (target) {
    case "ask":
      return null;
    case "notice":
    case "update":
    case "mods":
    case "start":
    case "build":
    case undefined:
      return "/";
  }
}
