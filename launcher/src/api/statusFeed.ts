import { useEffect } from "react";
import { create } from "zustand";
import * as api from "./commands";
import type {
  Distribution,
  FeedAnnouncement,
  NoticeSeverity,
  ReleaseEntry,
  StatusFeedSnapshot,
  UpdateStatus,
} from "./commands";
import { NEXUS_PAGE } from "./distribution";

const DISMISSED_STORAGE_KEY = "kiln.liveNotice.dismissed.v1";
const NEXUS_DISMISSED_KEY = "kiln.liveNotice.nexusDismissed.v1";

interface ParsedKilnVersion {
  major: number;
  minor: number;
  patch: number;
  pre: (string | number)[];
  beta: number | null;
}

function parsePreParts(pre: string): (string | number)[] {
  if (!pre) return [];
  return pre.split(".").map((part) => (/^\d+$/.test(part) ? Number(part) : part));
}

export function parseKilnVersion(raw: string | null | undefined): ParsedKilnVersion | null {
  if (!raw) return null;
  const trimmed = raw.trim().replace(/^v/i, "");
  const plus = trimmed.indexOf("+");
  const withoutBuild = plus >= 0 ? trimmed.slice(0, plus) : trimmed;
  const build = plus >= 0 ? trimmed.slice(plus + 1) : "";
  const dash = withoutBuild.indexOf("-");
  const core = dash >= 0 ? withoutBuild.slice(0, dash) : withoutBuild;
  const preStr = dash >= 0 ? withoutBuild.slice(dash + 1) : "";
  const nums = core.split(".");
  if (nums.length !== 3 || nums.some((n) => !/^\d+$/.test(n))) return null;
  let beta: number | null = null;
  if (build.startsWith("beta.")) {
    const numStr = build.slice("beta.".length);
    if (/^[1-9]\d{0,8}$/.test(numStr)) beta = Number(numStr);
  }
  return {
    major: Number(nums[0]),
    minor: Number(nums[1]),
    patch: Number(nums[2]),
    pre: parsePreParts(preStr),
    beta,
  };
}

/** Compares two Kiln release identifiers matching Rust `selfupdate::feed::Build::order`. */
export function compareKilnVersions(aRaw: string, bRaw: string): number {
  const a = parseKilnVersion(aRaw);
  const b = parseKilnVersion(bRaw);
  if (!a || !b) return aRaw.localeCompare(bRaw);
  if (a.major !== b.major) return a.major - b.major;
  if (a.minor !== b.minor) return a.minor - b.minor;
  if (a.patch !== b.patch) return a.patch - b.patch;

  if (a.pre.length === 0 && b.pre.length > 0) return 1;
  if (a.pre.length > 0 && b.pre.length === 0) return -1;
  const len = Math.max(a.pre.length, b.pre.length);
  for (let i = 0; i < len; i++) {
    if (i >= a.pre.length) return -1;
    if (i >= b.pre.length) return 1;
    const x = a.pre[i];
    const y = b.pre[i];
    if (x === y) continue;
    if (typeof x === "number" && typeof y === "number") return x - y;
    if (typeof x === "number") return -1;
    if (typeof y === "number") return 1;
    return x < y ? -1 : 1;
  }

  // No `+beta.N` metadata means a final build on that version, which sorts above beta builds.
  if (a.beta === null && b.beta !== null) return 1;
  if (a.beta !== null && b.beta === null) return -1;
  if (a.beta !== null && b.beta !== null) return a.beta - b.beta;
  return 0;
}

export function isNewerVersion(remote: string | null | undefined, current: string | null | undefined): boolean {
  if (!parseKilnVersion(remote) || !parseKilnVersion(current)) return false;
  return compareKilnVersions(remote!, current!) > 0;
}

/** Builds the canonical build id (`<version>+beta.<N>` for beta test builds, matching Rust `selfupdate::feed::build_id`). */
export function currentBuildVersion(version: string | null | undefined, beta: number | null | undefined): string {
  const base = version?.trim() ?? "";
  if (!base) return "";
  if (typeof beta === "number" && Number.isInteger(beta) && beta > 0) {
    const core = base.split("+", 1)[0];
    return `${core}+beta.${beta}`;
  }
  return base;
}

const LOCAL_SUFFIXES = [".localhost", ".local", ".internal", ".lan", ".home", ".localdomain"];

/** Strictly allows only external `https://` URLs with a public host and no userinfo/control chars. */
export function isSafeHttpsUrl(url: string | null | undefined): url is string {
  if (!url) return false;
  const trimmed = url.trim();
  if (trimmed !== url || !trimmed.startsWith("https://")) return false;
  if (trimmed.includes("\\")) return false;
  if (/[\p{Cc}\p{Cf}\s]/u.test(trimmed)) return false;
  for (let i = 0; i < trimmed.length; i++) {
    const code = trimmed.charCodeAt(i);
    if (code < 0x21 || code > 0x7e) return false;
  }
  const authority = trimmed.slice("https://".length).split(/[/?#]/, 1)[0];
  if (!authority || authority.includes("@")) return false;
  try {
    const parsed = new URL(trimmed);
    if (parsed.protocol !== "https:") return false;
    if (parsed.username || parsed.password) return false;
    if (parsed.port !== "" && parsed.port !== "443") return false;
    const host = parsed.hostname.toLowerCase();
    if (!host || host === "localhost" || host.startsWith("[") || host.startsWith(".") || host.endsWith(".")) {
      return false;
    }
    const labels = host.split(".");
    if (labels.length < 2) return false;
    const tld = labels[labels.length - 1];
    if (/^\d+$/.test(tld) || tld.startsWith("0x")) return false;
    if (LOCAL_SUFFIXES.some((s) => host.endsWith(s))) return false;
    return true;
  } catch {
    return false;
  }
}

export interface AnnouncementFilterContext {
  nowMs: number;
  channel: string;
  distribution: Distribution | null;
  version: string;
  dismissedIds: ReadonlySet<string>;
}

const SEVERITY_RANK: Record<NoticeSeverity, number> = {
  critical: 3,
  warning: 2,
  info: 1,
};

function parseTimestampMs(iso: string | null | undefined): number | null {
  if (!iso) return null;
  const ms = Date.parse(iso);
  return Number.isFinite(ms) ? ms : null;
}

export function filterAnnouncements(
  announcements: readonly FeedAnnouncement[],
  ctx: AnnouncementFilterContext,
): FeedAnnouncement[] {
  const active = announcements.filter((ann) => {
    if (!ann.id || !ann.title) return false;
    if (ann.startsAt) {
      const startMs = parseTimestampMs(ann.startsAt);
      if (startMs === null || ctx.nowMs < startMs) return false;
    }
    if (ann.expiresAt) {
      const expMs = parseTimestampMs(ann.expiresAt);
      if (expMs === null || ctx.nowMs >= expMs) return false;
    }
    if (ann.channels && ann.channels.length > 0 && !ann.channels.includes(ctx.channel)) {
      return false;
    }
    if (ann.distributions && ann.distributions.length > 0 && (!ctx.distribution || !ann.distributions.includes(ctx.distribution))) {
      return false;
    }
    if (ann.minVersion) {
      if (!parseKilnVersion(ctx.version) || !parseKilnVersion(ann.minVersion)) return false;
      if (compareKilnVersions(ctx.version, ann.minVersion) < 0) return false;
    }
    if (ann.maxVersion) {
      if (!parseKilnVersion(ctx.version) || !parseKilnVersion(ann.maxVersion)) return false;
      if (compareKilnVersions(ctx.version, ann.maxVersion) > 0) return false;
    }
    if (ann.dismissible !== false && ctx.dismissedIds.has(ann.id)) {
      return false;
    }
    return true;
  });

  return [...active].sort((a, b) => {
    const sevDiff = (SEVERITY_RANK[b.severity] ?? 0) - (SEVERITY_RANK[a.severity] ?? 0);
    if (sevDiff !== 0) return sevDiff;
    const aStart = parseTimestampMs(a.startsAt) ?? 0;
    const bStart = parseTimestampMs(b.startsAt) ?? 0;
    if (bStart !== aStart) return bStart - aStart;
    return a.id.localeCompare(b.id);
  });
}

export function partitionAnnouncements(sorted: readonly FeedAnnouncement[]): {
  primary: FeedAnnouncement | null;
  overflow: FeedAnnouncement[];
} {
  if (sorted.length === 0) return { primary: null, overflow: [] };
  return { primary: sorted[0], overflow: sorted.slice(1) };
}

export type ResolvedUpdateStrip =
  | {
      kind: "direct";
      phase: "available" | "downloading" | "ready" | "justUpdated";
      dismissKey: string;
      version: string;
      notes: string | null;
      notesUrl: string | null;
      summary: string | null;
      inPlace: boolean;
      page: string | null;
      progressFraction: number | null;
      progressText: string | null;
    }
  | {
      kind: "nexus";
      version: string;
      summary: string | null;
      notesUrl: string | null;
      nexusUrl: string;
    };

export interface ResolveUpdateStripInput {
  distribution: Distribution | null;
  update: UpdateStatus | null | undefined;
  updateCheckEnabled: boolean;
  manualChecked: boolean;
  statusFeed: StatusFeedSnapshot | null | undefined;
  currentVersion: string | null | undefined;
  effectiveChannel: string;
  dismissedDirectKey: string | null;
  dismissedNexusVersion: string | null;
}

export function channelFeedEntry(
  snapshot: StatusFeedSnapshot | null | undefined,
  channel: string,
): ReleaseEntry | null {
  const latest = snapshot?.feed?.latest;
  if (!latest) return null;
  if (channel === "stable") return latest.stable ?? null;
  if (channel === "dev") return latest.dev ?? null;
  if (channel === "beta") return latest.beta ?? null;
  return null;
}

export function resolveUpdateStrip(input: ResolveUpdateStripInput): ResolvedUpdateStrip | null {
  if (!input.distribution) return null;
  if (input.distribution === "nexus") {
    const entry = channelFeedEntry(input.statusFeed, input.effectiveChannel);
    if (!entry || !isNewerVersion(entry.version, input.currentVersion)) return null;
    if (input.dismissedNexusVersion === entry.version) return null;
    return {
      kind: "nexus",
      version: entry.version,
      summary: entry.summary ?? null,
      notesUrl: isSafeHttpsUrl(entry.notesUrl) ? entry.notesUrl : null,
      nexusUrl: NEXUS_PAGE,
    };
  }

  const u = input.update;
  if (!u) return null;
  if (u.justUpdated) {
    const dismissKey = `justUpdated:${u.justUpdated.to}`;
    if (input.dismissedDirectKey === dismissKey) return null;
    return {
      kind: "direct",
      phase: "justUpdated",
      dismissKey,
      version: u.justUpdated.to,
      notes: u.justUpdated.notes ?? null,
      notesUrl: null,
      summary: null,
      inPlace: u.install.inPlace,
      page: null,
      progressFraction: null,
      progressText: null,
    };
  }
  if (u.phase === "ready" && u.ready) {
    const dismissKey = `ready:${u.ready.version}`;
    if (input.dismissedDirectKey === dismissKey) return null;
    return {
      kind: "direct",
      phase: "ready",
      dismissKey,
      version: u.ready.version,
      notes: null,
      notesUrl: null,
      summary: null,
      inPlace: u.install.inPlace,
      page: null,
      progressFraction: null,
      progressText: null,
    };
  }
  if (u.phase === "downloading") {
    const ver = u.available?.version ?? "";
    const rec = u.progress?.received ?? 0;
    const tot = u.progress?.total ?? null;
    const frac = tot && tot > 0 ? Math.max(0, Math.min(1, rec / tot)) : null;
    const mb = (bytes: number) => `${(bytes / 1_048_576).toFixed(1)} MB`;
    const progressText = tot && tot > 0 ? `${Math.round((rec / tot) * 100)}% (${mb(rec)} / ${mb(tot)})` : mb(rec);
    return {
      kind: "direct",
      phase: "downloading",
      dismissKey: `downloading:${ver}`,
      version: ver,
      notes: null,
      notesUrl: null,
      summary: null,
      inPlace: u.install.inPlace,
      page: null,
      progressFraction: frac,
      progressText,
    };
  }
  if (u.phase === "available" && u.available) {
    if (!input.updateCheckEnabled && !input.manualChecked) return null;
    const dismissKey = `available:${u.available.version}`;
    if (input.dismissedDirectKey === dismissKey) return null;
    const feedEntry = channelFeedEntry(input.statusFeed, input.effectiveChannel);
    const matchingEntry = feedEntry?.version === u.available.version ? feedEntry : null;
    return {
      kind: "direct",
      phase: "available",
      dismissKey,
      version: u.available.version,
      notes: u.available.notes ?? null,
      notesUrl: isSafeHttpsUrl(matchingEntry?.notesUrl) ? matchingEntry.notesUrl : null,
      summary: matchingEntry?.summary ?? null,
      inPlace: u.install.inPlace,
      page: isSafeHttpsUrl(u.available.page) ? u.available.page : isSafeHttpsUrl(u.page) ? u.page : null,
      progressFraction: null,
      progressText: null,
    };
  }
  return null;
}

function readDismissedSet(): Set<string> {
  try {
    const raw = globalThis.localStorage?.getItem(DISMISSED_STORAGE_KEY);
    if (!raw) return new Set();
    const parsed = JSON.parse(raw);
    if (Array.isArray(parsed)) {
      return new Set(parsed.filter((x): x is string => typeof x === "string"));
    }
  } catch {
    // ignore storage errors in tests / restricted contexts
  }
  return new Set();
}

function writeDismissedSet(set: ReadonlySet<string>) {
  try {
    globalThis.localStorage?.setItem(DISMISSED_STORAGE_KEY, JSON.stringify([...set]));
  } catch {
    // ignore storage errors
  }
}

function readDismissedNexus(): string | null {
  try {
    const v = globalThis.localStorage?.getItem(NEXUS_DISMISSED_KEY);
    return v && v.trim() ? v : null;
  } catch {
    return null;
  }
}

function writeDismissedNexus(version: string | null) {
  try {
    if (version) globalThis.localStorage?.setItem(NEXUS_DISMISSED_KEY, version);
    else globalThis.localStorage?.removeItem(NEXUS_DISMISSED_KEY);
  } catch {
    // ignore storage errors
  }
}

interface StatusFeedStore {
  snapshot: StatusFeedSnapshot | null;
  loaded: boolean;
  dismissedIds: Set<string>;
  dismissedNexusVersion: string | null;
  dismissedDirectKey: string | null;
  manualUpdateChecked: boolean;
  setSnapshot: (snapshot: StatusFeedSnapshot) => void;
  dismissAnnouncement: (id: string) => void;
  dismissNexusUpdate: (version: string) => void;
  dismissDirectStrip: (key: string) => void;
  markManualUpdateCheck: () => void;
  clearManualUpdateCheck: () => void;
  refresh: () => Promise<StatusFeedSnapshot>;
}

export const useStatusFeedStore = create<StatusFeedStore>((set, get) => ({
  snapshot: null,
  loaded: false,
  dismissedIds: readDismissedSet(),
  dismissedNexusVersion: readDismissedNexus(),
  dismissedDirectKey: null,
  manualUpdateChecked: false,
  setSnapshot: (snapshot) => set({ snapshot, loaded: true }),
  dismissAnnouncement: (id) => {
    const next = new Set(get().dismissedIds);
    next.add(id);
    writeDismissedSet(next);
    set({ dismissedIds: next });
  },
  dismissNexusUpdate: (version) => {
    writeDismissedNexus(version);
    set({ dismissedNexusVersion: version });
  },
  dismissDirectStrip: (key) => set({ dismissedDirectKey: key }),
  markManualUpdateCheck: () => set({ manualUpdateChecked: true }),
  clearManualUpdateCheck: () => set({ manualUpdateChecked: false }),
  refresh: async () => {
    const snapshot = await api.statusFeedRefresh();
    set({ snapshot, loaded: true });
    return snapshot;
  },
}));

/** Mount once in the shell: fetches initial cached feed and subscribes to `kiln://status-feed`. */
export function useStatusFeed() {
  useEffect(() => {
    let live = true;
    let off = () => {};
    api.statusFeedGet()
      .then((snap) => {
        if (live) useStatusFeedStore.getState().setSnapshot(snap);
      })
      .catch(() => {});
    api.onKilnEvent("kiln://status-feed", (snap) => {
      if (live) useStatusFeedStore.getState().setSnapshot(snap);
    }).then((unlisten) => (live ? (off = unlisten) : unlisten()));
    const unhook = api.onManualUpdateCheck((active) => {
      const store = useStatusFeedStore.getState();
      if (active) store.markManualUpdateCheck();
      else store.clearManualUpdateCheck();
    });
    return () => {
      live = false;
      off();
      unhook();
    };
  }, []);
}

export const useStatusFeedSnapshot = () => useStatusFeedStore((s) => s.snapshot);
