import { beforeEach, describe, expect, test } from "bun:test";
import type { FeedAnnouncement, StatusFeedSnapshot, UpdateStatus } from "../src/api/commands";
import { NEXUS_PAGE } from "../src/api/distribution";
import { emptyStatusFeed } from "../src/api/mockStatusFeed";
import {
  compareKilnVersions,
  currentBuildVersion,
  filterAnnouncements,
  isNewerVersion,
  isSafeHttpsUrl,
  partitionAnnouncements,
  resolveUpdateStrip,
  useStatusFeedStore,
} from "../src/api/statusFeed";
import { NotifyMemory, announcementEvent, announcementEvents, routeOf } from "../src/shell/trayNotify";

function makeAnnouncement(overrides: Partial<FeedAnnouncement> = {}): FeedAnnouncement {
  return {
    id: "notice-1",
    severity: "info",
    title: "Test headline",
    body: "Test detail",
    actionLabel: null,
    actionUrl: null,
    channels: ["stable", "dev", "beta"],
    distributions: ["direct", "nexus"],
    minVersion: null,
    maxVersion: null,
    dismissible: true,
    notify: false,
    startsAt: "2026-12-09T10:00:00Z",
    expiresAt: "2026-12-10T10:00:00Z",
    ...overrides,
  };
}

function makeSnapshot(overrides: Partial<StatusFeedSnapshot> = {}): StatusFeedSnapshot {
  return {
    feed: emptyStatusFeed(),
    lastCheckedAt: "2026-12-09T12:00:00Z",
    lastSuccessAt: "2026-12-09T12:00:00Z",
    lastError: null,
    etag: "\"v1\"",
    effectiveChannel: "dev",
    distribution: "direct",
    checking: false,
    ...overrides,
  };
}

function makeDirectUpdate(overrides: Partial<UpdateStatus> = {}): UpdateStatus {
  return {
    phase: "idle",
    channel: "dev",
    current: "0.2.0-dev.32.32",
    auto: true,
    page: "https://frostdev.io/kiln/download",
    checked: null,
    available: null,
    progress: null,
    ready: null,
    justUpdated: null,
    error: null,
    failures: [],
    skipped: null,
    install: { kind: "appimage", inPlace: true, reason: null },
    ...overrides,
  };
}

describe("status feed filtering, sorting, stacking, URL safety, and strip logic", () => {
  beforeEach(() => {
    globalThis.localStorage?.clear?.();
    useStatusFeedStore.setState({
      snapshot: null,
      loaded: false,
      dismissedIds: new Set(),
      dismissedNexusVersion: null,
      dismissedDirectKey: null,
      manualUpdateChecked: false,
    });
  });

  test("version comparisons match Kiln SemVersion and beta ordering", () => {
    expect(compareKilnVersions("0.2.0-dev.32.33", "0.2.0-dev.32.32")).toBeGreaterThan(0);
    expect(compareKilnVersions("0.2.0", "0.2.0-dev.32.99")).toBeGreaterThan(0);
    expect(compareKilnVersions("0.2.0-dev.32.32", "0.2.0-dev.32.32+beta.2")).toBeGreaterThan(0);
    expect(compareKilnVersions("0.2.0-dev.32.32+beta.3", "0.2.0-dev.32.32+beta.2")).toBeGreaterThan(0);
    expect(isNewerVersion("0.2.0-dev.32.33", "0.2.0-dev.32.32")).toBe(true);
    expect(isNewerVersion("0.2.0-dev.32.32", "0.2.0-dev.32.32")).toBe(false);
    expect(isNewerVersion("0.2.0-dev.32.31", "0.2.0-dev.32.32")).toBe(false);
    expect(isNewerVersion("0.2.0-dev.32", "0.2.0-dev.32+beta.2")).toBe(true);
    expect(isNewerVersion("0.2.0-dev.32+beta.4", "0.2.0-dev.32+beta.3")).toBe(true);
    expect(isNewerVersion("z-not-a-version", "0.2.0-dev.32.32")).toBe(false);
    expect(isNewerVersion("0.2.0-dev.32.33", "bad-current")).toBe(false);
  });

  test("announcement filtering enforces time windows, channel, distribution, version bounds, and dismissible flag", () => {
    const nowMs = Date.parse("2026-12-09T16:00:00Z");
    const list: FeedAnnouncement[] = [
      makeAnnouncement({ id: "future", startsAt: "2026-12-09T17:00:00Z" }),
      makeAnnouncement({ id: "expired", expiresAt: "2026-12-09T16:00:00Z" }),
      makeAnnouncement({ id: "wrong-ch", channels: ["stable"] }),
      makeAnnouncement({ id: "wrong-dist", distributions: ["nexus"] }),
      makeAnnouncement({ id: "too-new", maxVersion: "0.2.0-dev.32.31" }),
      makeAnnouncement({ id: "too-old", minVersion: "0.2.0-dev.32.33" }),
      makeAnnouncement({ id: "dismissed-ok", dismissible: true }),
      makeAnnouncement({ id: "pinned-non-dismissible", dismissible: false }),
      makeAnnouncement({ id: "bad-bound", minVersion: "not-a-version" }),
      makeAnnouncement({ id: "active-dev", channels: ["dev"], distributions: ["direct"], minVersion: "0.2.0-dev.32.30", maxVersion: "0.2.0-dev.32.40" }),
    ];

    const got = filterAnnouncements(list, {
      nowMs,
      channel: "dev",
      distribution: "direct",
      version: "0.2.0-dev.32.32",
      dismissedIds: new Set(["dismissed-ok", "pinned-non-dismissible"]),
    });

    expect(got.map((a) => a.id)).toEqual(["active-dev", "pinned-non-dismissible"]);

    // Unknown current version fails closed on version-bounded announcements.
    expect(
      filterAnnouncements([makeAnnouncement({ id: "bounded", minVersion: "0.2.0-dev.32.30" })], {
        nowMs,
        channel: "dev",
        distribution: "direct",
        version: "",
        dismissedIds: new Set(),
      }),
    ).toEqual([]);
  });

  test("announcements sort by critical > warning > info and newest startsAt, and cap to 1+1 with overflow", () => {
    const nowMs = Date.parse("2026-12-09T18:00:00Z");
    const list: FeedAnnouncement[] = [
      makeAnnouncement({ id: "info-old", severity: "info", startsAt: "2026-12-09T12:00:00Z" }),
      makeAnnouncement({ id: "warn-older", severity: "warning", startsAt: "2026-12-09T13:00:00Z" }),
      makeAnnouncement({ id: "warn-newer", severity: "warning", startsAt: "2026-12-09T15:00:00Z" }),
      makeAnnouncement({ id: "crit", severity: "critical", startsAt: "2026-12-09T10:00:00Z" }),
    ];

    const sorted = filterAnnouncements(list, {
      nowMs,
      channel: "dev",
      distribution: "direct",
      version: "0.2.0-dev.32.32",
      dismissedIds: new Set(),
    });
    expect(sorted.map((a) => a.id)).toEqual(["crit", "warn-newer", "warn-older", "info-old"]);

    const { primary, overflow } = partitionAnnouncements(sorted);
    expect(primary?.id).toBe("crit");
    expect(overflow.map((a) => a.id)).toEqual(["warn-newer", "warn-older", "info-old"]);
  });

  test("strictly allows only https:// external URLs without userinfo or control chars", () => {
    expect(isSafeHttpsUrl("https://frostdev.io/kiln")).toBe(true);
    expect(isSafeHttpsUrl("https://frostdev.io/kiln#faq")).toBe(true);
    expect(isSafeHttpsUrl(NEXUS_PAGE)).toBe(true);

    expect(isSafeHttpsUrl(null)).toBe(false);
    expect(isSafeHttpsUrl("")).toBe(false);
    expect(isSafeHttpsUrl("http://frostdev.io/kiln")).toBe(false);
    expect(isSafeHttpsUrl("javascript:alert(1)")).toBe(false);
    expect(isSafeHttpsUrl("file:///etc/passwd")).toBe(false);
    expect(isSafeHttpsUrl("data:text/html,hi")).toBe(false);
    expect(isSafeHttpsUrl("https://localhost/feed.json")).toBe(false);
    expect(isSafeHttpsUrl("https://foo.localhost/feed.json")).toBe(false);
    expect(isSafeHttpsUrl("https://127.0.0.1/feed.json")).toBe(false);
    expect(isSafeHttpsUrl("https://frostdev.io:8443/kiln")).toBe(false);
    expect(isSafeHttpsUrl("https://frostdev.io./kiln")).toBe(false);
    expect(isSafeHttpsUrl("https://@frostdev.io/kiln")).toBe(false);
    expect(isSafeHttpsUrl("https://evil.com\\@frostdev.io/kiln")).toBe(false);
    expect(isSafeHttpsUrl("https://user:pass@frostdev.io/kiln")).toBe(false);
    expect(isSafeHttpsUrl("https://frostdev.io/kiln\nSet-Cookie:a=1")).toBe(false);
    expect(isSafeHttpsUrl("https://frostdev.io/kiln\u202E")).toBe(false);
  });

  test("Nexus update strip shows passive Nexus Mods link only when feed latest is newer and not dismissed", () => {
    const feedSnap = makeSnapshot({
      distribution: "nexus",
      effectiveChannel: "dev",
      feed: {
        ...emptyStatusFeed(),
        latest: {
          stable: null,
          dev: { version: "0.2.0-dev.32.35", summary: "New modpacks", notesUrl: "https://frostdev.io/kiln" },
          beta: null,
        },
      },
    });

    const shown = resolveUpdateStrip({
      distribution: "nexus",
      // Even if a stale self-update payload appeared, Nexus ignores direct updater objects.
      update: makeDirectUpdate({ phase: "available", available: { version: "0.2.0-dev.99", notes: null, date: null, source: "x", page: null, runtime: null } }),
      updateCheckEnabled: true,
      manualChecked: false,
      statusFeed: feedSnap,
      currentVersion: "0.2.0-dev.32.32",
      effectiveChannel: "dev",
      dismissedDirectKey: null,
      dismissedNexusVersion: null,
    });
    expect(shown).toEqual({
      kind: "nexus",
      version: "0.2.0-dev.32.35",
      summary: "New modpacks",
      notesUrl: "https://frostdev.io/kiln",
      nexusUrl: NEXUS_PAGE,
    });

    const hiddenDismissed = resolveUpdateStrip({
      distribution: "nexus",
      update: null,
      updateCheckEnabled: true,
      manualChecked: false,
      statusFeed: feedSnap,
      currentVersion: "0.2.0-dev.32.32",
      effectiveChannel: "dev",
      dismissedDirectKey: null,
      dismissedNexusVersion: "0.2.0-dev.32.35",
    });
    expect(hiddenDismissed).toBeNull();
  });

  test("Direct update strip hides available when updateCheck is disabled unless manually checked, while keeping downloading/ready", () => {
    const availableUpdate = makeDirectUpdate({
      phase: "available",
      available: { version: "0.2.0-dev.32.40", notes: "Fix", date: null, source: "frostdev.io", page: "https://frostdev.io/kiln", runtime: null },
    });

    expect(
      resolveUpdateStrip({
        distribution: "direct",
        update: availableUpdate,
        updateCheckEnabled: false,
        manualChecked: false,
        statusFeed: null,
        currentVersion: "0.2.0-dev.32.32",
        effectiveChannel: "dev",
        dismissedDirectKey: null,
        dismissedNexusVersion: null,
      }),
    ).toBeNull();

    const manualShown = resolveUpdateStrip({
      distribution: "direct",
      update: availableUpdate,
      updateCheckEnabled: false,
      manualChecked: true,
      statusFeed: null,
      currentVersion: "0.2.0-dev.32.32",
      effectiveChannel: "dev",
      dismissedDirectKey: null,
      dismissedNexusVersion: null,
    });
    expect(manualShown?.kind).toBe("direct");
    expect(manualShown && manualShown.kind === "direct" ? manualShown.phase : null).toBe("available");

    const readyUpdate = makeDirectUpdate({
      phase: "ready",
      ready: { version: "0.2.0-dev.32.40", source: "frostdev.io", installed: true },
    });
    const readyShown = resolveUpdateStrip({
      distribution: "direct",
      update: readyUpdate,
      updateCheckEnabled: false,
      manualChecked: false,
      statusFeed: null,
      currentVersion: "0.2.0-dev.32.32",
      effectiveChannel: "dev",
      dismissedDirectKey: null,
      dismissedNexusVersion: null,
    });
    expect(readyShown?.kind).toBe("direct");
    expect(readyShown && readyShown.kind === "direct" ? readyShown.phase : null).toBe("ready");

    const justUpdated = makeDirectUpdate({
      phase: "idle",
      justUpdated: { from: "0.2.0-dev.32.32", to: "0.2.0-dev.32.40", at: "2026-12-09T16:50:00Z", source: "frostdev.io", notes: "Fixed" },
    });
    const justShown = resolveUpdateStrip({
      distribution: "direct",
      update: justUpdated,
      updateCheckEnabled: false,
      manualChecked: false,
      statusFeed: null,
      currentVersion: "0.2.0-dev.32.40",
      effectiveChannel: "dev",
      dismissedDirectKey: null,
      dismissedNexusVersion: null,
    });
    expect(justShown?.kind).toBe("direct");
    expect(justShown && justShown.kind === "direct" ? justShown.phase : null).toBe("justUpdated");

    // Non-in-place direct install falls back to UpdateStatus.page when available.page is empty.
    const fallbackPageUpdate = makeDirectUpdate({
      install: { kind: "deb", inPlace: false, reason: "Package install" },
      page: "https://frostdev.io/kiln",
      phase: "available",
      available: {
        version: "0.2.0-dev.32.40",
        notes: null,
        date: null,
        source: "frostdev.io",
        page: "",
        runtime: null,
      },
    });
    const fallbackShown = resolveUpdateStrip({
      distribution: "direct",
      update: fallbackPageUpdate,
      updateCheckEnabled: true,
      manualChecked: false,
      statusFeed: null,
      currentVersion: "0.2.0-dev.32.32",
      effectiveChannel: "dev",
      dismissedDirectKey: null,
      dismissedNexusVersion: null,
    });
    expect(fallbackShown?.kind).toBe("direct");
    expect(fallbackShown && fallbackShown.kind === "direct" ? fallbackShown.page : null).toBe("https://frostdev.io/kiln");
  });

  test("currentBuildVersion appends +beta.N so beta announcements match version bounds", () => {
    expect(currentBuildVersion("0.2.0-dev.32.33", 2)).toBe("0.2.0-dev.32.33+beta.2");
    expect(currentBuildVersion("0.2.0-dev.32.33+beta.1", 2)).toBe("0.2.0-dev.32.33+beta.2");
    expect(currentBuildVersion("0.2.0-dev.32.33", null)).toBe("0.2.0-dev.32.33");
    expect(currentBuildVersion("", 1)).toBe("");

    const betaOnly = makeAnnouncement({
      id: "beta-1-bug",
      maxVersion: "0.2.0-dev.32.33+beta.1",
    });
    const onBeta1 = filterAnnouncements([betaOnly], {
      nowMs: Date.parse("2026-12-09T12:00:00Z"),
      channel: "beta",
      distribution: "direct",
      version: currentBuildVersion("0.2.0-dev.32.33", 1),
      dismissedIds: new Set(),
    });
    const onFinal = filterAnnouncements([betaOnly], {
      nowMs: Date.parse("2026-12-09T12:00:00Z"),
      channel: "beta",
      distribution: "direct",
      version: currentBuildVersion("0.2.0-dev.32.33", null),
      dismissedIds: new Set(),
    });
    expect(onBeta1.map((a) => a.id)).toEqual(["beta-1-bug"]);
    expect(onFinal).toEqual([]);
  });

  test("dismissal store actions update state cleanly and prevent re-display", () => {
    const store = useStatusFeedStore.getState();
    store.dismissAnnouncement("ann-1");
    store.dismissNexusUpdate("0.2.0-dev.32.33");
    expect(useStatusFeedStore.getState().dismissedIds.has("ann-1")).toBe(true);
    expect(useStatusFeedStore.getState().dismissedNexusVersion).toBe("0.2.0-dev.32.33");
  });

  test("tray notification integration creates deduped notice events for critical/notify announcements and routes notice to Play", () => {
    expect(routeOf("notice")).toBe("/");
    expect(announcementEvent([makeAnnouncement({ id: "passive", severity: "warning", notify: false })])).toBeNull();

    const critNote = announcementEvent([makeAnnouncement({ id: "outage", severity: "critical", title: "Servers offline", body: "Maintenance." })]);
    expect(critNote).toEqual({
      key: "announcement:outage",
      target: "notice",
      title: "Servers offline",
      body: "Maintenance.",
    });

    const mem = new NotifyMemory();
    const first = mem.take([critNote], []);
    const repeat = mem.take([critNote], []);
    expect(first).toHaveLength(1);
    expect(repeat).toHaveLength(0);

    // Multiple active critical / notify announcements each emit once.
    const multi = announcementEvents([
      makeAnnouncement({ id: "crit-a", severity: "critical", title: "Outage" }),
      makeAnnouncement({ id: "passive-b", severity: "warning", notify: false, title: "Quiet" }),
      makeAnnouncement({ id: "warn-c", severity: "warning", notify: true, title: "Patch Ready" }),
    ]);
    expect(multi.map((n) => n.key)).toEqual(["announcement:crit-a", "announcement:warn-c"]);
    expect(multi.every((n) => n.target === "notice")).toBe(true);
  });

  test("localStorage dismissal actions do not throw when storage is corrupt or unavailable", () => {
    const prev = globalThis.localStorage;
    Object.defineProperty(globalThis, "localStorage", {
      configurable: true,
      get() {
        throw new Error("SecurityError: storage disabled");
      },
    });
    try {
      const store = useStatusFeedStore.getState();
      expect(() => store.dismissAnnouncement("ann-err")).not.toThrow();
      expect(() => store.dismissNexusUpdate("0.2.0-dev.99")).not.toThrow();
      expect(useStatusFeedStore.getState().dismissedIds.has("ann-err")).toBe(true);
      expect(useStatusFeedStore.getState().dismissedNexusVersion).toBe("0.2.0-dev.99");
    } finally {
      Object.defineProperty(globalThis, "localStorage", {
        configurable: true,
        writable: true,
        value: prev,
      });
    }
  });
});
