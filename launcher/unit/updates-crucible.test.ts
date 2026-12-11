// api/updates.ts, updates from Crucible packs (kiln_manage::crucible::mod_updates): which statuses are a pack's
// candidate, the install request built from one, the authors a refused install names, and which links may open.
import { describe, expect, test } from "bun:test";
import { authorsConflict, creditLink, crucibleFromWords, crucibleInstallRequest, crucibleOf, hasUpdate, pageOf, type CrucibleSource, type ModUpdateStatus } from "../src/api/updates";
import { updatesMockHandlers } from "../src/api/mockUpdates";

const SHA = "ab".repeat(32);
const pack: CrucibleSource = { packId: "pck_1", packName: "Ember run", versionId: "pv_7x", packVersion: "1.0.1", creator: "Emberfox",
  credit: { author: "Ember", source: "https://example.com/alpha" }, installed: false, size: 1234 };

const status = (patch: Partial<ModUpdateStatus> = {}): ModUpdateStatus => ({
  libraryRef: { kind: "kiln", id: "alpha", version: "1.0.0", hash: "kdh1:0" }, name: "Alpha",
  source: { provider: "crucible", destination: "Ember run", origin: "crucible", authenticated: false, crucible: pack },
  installedVersion: "1.0.0", candidateVersion: "1.1.0",
  candidateIdentity: { releaseId: "pv_7x", tag: null, assetId: null, assetName: "Alpha", artifactSha256: SHA, fileVersionId: null },
  state: "available", compatibility: "unknown", coverage: "incomplete", checkedAt: "2026-12-10T10:00:00Z", stale: false, reason: null,
  pageUrl: "https://frostdev.io/kiln/crucible/p/H7QK3MZP", ...patch,
});

describe("updates from Crucible packs", () => {
  test("a status is a pack's candidate only with provider crucible and its pack", () => {
    expect(crucibleOf(status())).toEqual(pack);
    expect(crucibleOf(status({ source: { provider: "github", destination: "a/b", origin: "manifest", authenticated: false } }))).toBeNull();
    expect(crucibleOf(status({ source: { provider: "crucible", destination: "x", origin: "crucible", authenticated: false } }))).toBeNull();
    expect(crucibleOf(undefined)).toBeNull();
    expect(hasUpdate(status())).toBe(true);
  });

  test("the install request names the version and the archive the notice showed; the second yes is explicit", () => {
    expect(crucibleInstallRequest(status())).toEqual({ kind: "kiln", id: "alpha", versionId: "pv_7x", sha256: SHA });
    expect(crucibleInstallRequest(status(), true)).toEqual({ kind: "kiln", id: "alpha", versionId: "pv_7x", sha256: SHA, acceptAuthors: true });
    // nothing to install: no archive digest, a version id of another shape, no update, someone else's provider
    expect(crucibleInstallRequest(status({ candidateIdentity: null }))).toBeNull();
    expect(crucibleInstallRequest(status({ source: { provider: "crucible", destination: "x", origin: "crucible", authenticated: false, crucible: { ...pack, versionId: "../x" } } }))).toBeNull();
    expect(crucibleInstallRequest(status({ state: "unsupported", source: null }))).toBeNull();
    expect(crucibleInstallRequest(status({ candidateVersion: "1.0.0" }))).toBeNull();
    expect(crucibleInstallRequest(status({ source: { provider: "github", destination: "a/b", origin: "manifest", authenticated: false } }))).toBeNull();
  });

  test("a refusal for the second yes gives both lists and the reason; any other error none", () => {
    expect(authorsConflict({ code: "conflict", message: "m", detail: { installed: ["ember"], candidate: ["mallory"], reason: "authors" } }))
      .toEqual({ installed: ["ember"], candidate: ["mallory"], reason: "authors" });
    expect(authorsConflict({ code: "conflict", message: "m", detail: { installed: null, candidate: ["mallory", 3], reason: "unknown" } }))
      .toEqual({ installed: [], candidate: ["mallory"], reason: "unknown" });
    // a stranger's pack that copies the authors: the lists match, the reason says why it still asks
    expect(authorsConflict({ code: "conflict", message: "m", detail: { installed: ["ember"], candidate: ["ember"], reason: "not-installed" } }))
      .toEqual({ installed: ["ember"], candidate: ["ember"], reason: "not-installed" });
    // no reason (or one this launcher doesn't know): read from the lists
    expect(authorsConflict({ code: "conflict", message: "m", detail: { installed: ["ember"], candidate: ["mallory"] } })?.reason).toBe("authors");
    expect(authorsConflict({ code: "conflict", message: "m", detail: { installed: ["ember"], candidate: null, reason: "later" } })?.reason).toBe("unknown");
    expect(authorsConflict({ code: "conflict", message: "m" })).toBeNull();
    expect(authorsConflict({ code: "conflict", message: "m", detail: { other: 1 } })).toBeNull();
    expect(authorsConflict({ code: "not_found", message: "m", detail: { installed: [], candidate: [] } })).toBeNull();
    expect(authorsConflict(null)).toBeNull();
  });

  test("only Crucible's own pack pages and plain https credits are links", () => {
    expect(pageOf(status())).toBe("https://frostdev.io/kiln/crucible/p/H7QK3MZP");
    expect(pageOf(status({ pageUrl: "https://frostdev.io.evil.example/kiln/crucible/p/x" }))).toBeNull();
    expect(pageOf(status({ pageUrl: "https://frostdev.io/kiln/crucible/p/x\"><script>" }))).toBeNull();
    expect(creditLink("https://example.com/alpha")).toBe("https://example.com/alpha");
    expect(creditLink("http://example.com/alpha")).toBeNull();
    expect(creditLink("javascript:alert(1)")).toBeNull();
    expect(creditLink("https://example.com/a b")).toBeNull();
    expect(creditLink(null)).toBeNull();
  });

  test("where from, in words", () => {
    expect(crucibleFromWords(pack)).toContain("Ember run");
    expect(crucibleFromWords(pack)).toContain("Emberfox");
    expect(crucibleFromWords({ ...pack, creator: null })).not.toContain("by");
  });
});

describe("the browser mock", () => {
  const entry = (id: string, version: string) => ({ kind: "kiln", id, name: id, versions: [{ version, hash: `kdh1:${id}` }] });
  test("no candidate until a test sets one; online it is found, a lower version is none", () => {
    const h = updatesMockHandlers({ library_list: () => [entry("big-stacks", "0.3.1")] }, () => {});
    const mock = (globalThis as unknown as { window?: { __kilnUpdatesMock?: { crucible: (id: string, o: unknown) => void } } }).window?.__kilnUpdatesMock;
    const report = (offline: boolean) => (h.updates_check({ request: { offline } }) as { mods: ModUpdateStatus[] }).mods[0];
    expect(report(false).state).toBe("unsupported");
    if (!mock) return; // no window in this runner: the hook is the browser's
    mock.crucible("big-stacks", { version: "0.4.0" });
    expect(report(true).state).toBe("unsupported");
    const s = report(false);
    expect([s.state, s.source?.provider, crucibleOf(s)?.packName]).toEqual(["available", "crucible", "Ember run"]);
    expect(report(true).state).toBe("available");
    mock.crucible("big-stacks", { version: "0.3.0" });
    expect(report(false).state).toBe("unsupported");
  });
});
