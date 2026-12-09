import type { Distribution, LauncherSettings, StatusFeed, StatusFeedSnapshot } from "./commands";

type Handler = (args: Record<string, unknown>) => unknown;
type Emit = (name: string, payload: unknown) => void;

export function emptyStatusFeed(): StatusFeed {
  return {
    format: 1,
    updatedAt: null,
    pollSeconds: { min: 60, max: 180 },
    latest: { stable: null, dev: null, beta: null },
    packs: null,
    announcements: [],
  };
}

let customFeed: Partial<StatusFeed> | null = null;
let lastCheckedAt: string | null = null;
let lastSuccessAt: string | null = null;
let lastError: string | null = null;
let etag: string | null = null;
let refreshes = 0;

function channelFromSettings(settings: LauncherSettings, distribution: Distribution, version: string): string {
  if (distribution === "direct") {
    const s = settings.updateChannel;
    if (s === "stable" || s === "dev" || s === "beta") return s;
  }
  return version.includes("-") ? "dev" : "stable";
}

function buildSnapshot(settings: LauncherSettings, distribution: Distribution, version: string): StatusFeedSnapshot {
  const base = emptyStatusFeed();
  const feed: StatusFeed = customFeed
    ? {
        ...base,
        ...customFeed,
        pollSeconds: customFeed.pollSeconds ?? base.pollSeconds,
        latest: { ...base.latest, ...(customFeed.latest ?? {}) },
        packs: customFeed.packs ?? null,
        announcements: customFeed.announcements ?? [],
      }
    : base;
  return {
    feed,
    lastCheckedAt,
    lastSuccessAt,
    lastError,
    etag,
    effectiveChannel: channelFromSettings(settings, distribution, version),
    distribution,
    checking: false,
  };
}

export function statusFeedMockHandlers(
  emit: Emit,
  getSettings: () => LauncherSettings,
  distribution: Distribution,
  version: string,
): Record<string, Handler> {
  return {
    status_feed_get: () => buildSnapshot(getSettings(), distribution, version),
    status_feed_refresh: () => {
      refreshes++;
      const now = new Date().toISOString();
      lastCheckedAt = now;
      if (!lastError) lastSuccessAt = now;
      const snap = buildSnapshot(getSettings(), distribution, version);
      emit("kiln://status-feed", snap);
      return snap;
    },
    status_feed_wake: () => null,
  };
}

export function statusFeedMockHooks(
  emit: Emit,
  getSettings: () => LauncherSettings,
  distribution: Distribution,
  version: string,
) {
  return {
    set: (next: Partial<StatusFeed> | null, meta?: { etag?: string | null; lastError?: string | null }) => {
      customFeed = next;
      const now = new Date().toISOString();
      lastCheckedAt = now;
      if (meta && "etag" in meta) etag = meta.etag ?? null;
      if (meta && "lastError" in meta) lastError = meta.lastError ?? null;
      if (!lastError) lastSuccessAt = now;
      const snap = buildSnapshot(getSettings(), distribution, version);
      emit("kiln://status-feed", snap);
      return snap;
    },
    reset: () => {
      customFeed = null;
      lastCheckedAt = null;
      lastSuccessAt = null;
      lastError = null;
      etag = null;
      refreshes = 0;
      const snap = buildSnapshot(getSettings(), distribution, version);
      emit("kiln://status-feed", snap);
      return snap;
    },
    refreshes: () => refreshes,
    snapshot: () => buildSnapshot(getSettings(), distribution, version),
  };
}
