// UpdateSourceModal and useModUpdates recovery: transient startup failures retry instead of leaving every mod's
// GitHub URL blank, errored reports show an error banner with Retry, and background refreshes with identical source
// data do not reset form edits.
import { afterEach, beforeEach, expect, spyOn, test } from "bun:test";
import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import * as dom from "react-dom";
import { renderToStaticMarkup } from "react-dom/server";
import type { CheckReport, UpdateSourceInfo } from "../src/api/updates";
import * as up from "../src/api/updates";
import { resetLocalesForTests, setLanguage } from "../src/i18n";
import { modUpdatesQueryOptions, sourceSignature, UpdateSourceModal } from "../src/shell/modUpdates";

let portalSpy: ReturnType<typeof spyOn> | null = null;
let patchedDocument = false;
let hadDocument = false;
let prevDocumentDesc: PropertyDescriptor | undefined;

beforeEach(() => setLanguage("en"));
afterEach(() => {
  portalSpy?.mockRestore();
  portalSpy = null;
  if (patchedDocument) {
    if (hadDocument) {
      if (prevDocumentDesc) Object.defineProperty(globalThis, "document", prevDocumentDesc);
    } else {
      Reflect.deleteProperty(globalThis, "document");
    }
    patchedDocument = false;
    hadDocument = false;
    prevDocumentDesc = undefined;
  }
  resetLocalesForTests();
  setLanguage("en");
});

const sampleReport: CheckReport = {
  format: 1,
  checkedAt: "2026-12-10T10:00:00Z",
  offline: true,
  mods: [
    {
      libraryRef: { kind: "eml", id: "custom-mod", version: "1.0.0", hash: "kdh1:1" },
      name: "Custom Mod",
      source: {
        provider: "github",
        destination: "Owner/Custom-Mod",
        origin: "manual",
        authenticated: false,
        spec: { provider: "github", repository: "Owner/Custom-Mod", tagPattern: "v{version}", channel: "stable" },
      },
      installedVersion: "1.0.0",
      candidateVersion: null,
      candidateIdentity: null,
      state: "unknown",
      compatibility: "unknown",
      coverage: "incomplete",
      checkedAt: null,
      stale: false,
      reason: "not_checked",
      pageUrl: "https://github.com/Owner/Custom-Mod/releases",
    },
  ],
};

test("modUpdatesQueryOptions retries transient startup failures and does not treat errors as fresh forever", async () => {
  const qc = new QueryClient();
  try {
    let attempts = 0;
    const opts = modUpdatesQueryOptions(async () => {
      attempts += 1;
      if (attempts === 1) throw { code: "io", message: "receipts.json temporarily locked" };
      return sampleReport;
    }, 5);
    const got = await qc.fetchQuery(opts);
    expect(attempts).toBe(2);
    expect(got.mods[0].source?.destination).toBe("Owner/Custom-Mod");

    const okQuery = qc.getQueryCache().find({ queryKey: up.uk.report })!;
    expect(typeof opts.staleTime === "function" ? opts.staleTime(okQuery as never) : opts.staleTime).toBe(Infinity);
  } finally {
    qc.clear();
  }

  const qcFail = new QueryClient();
  try {
    const opts = modUpdatesQueryOptions(async () => {
      throw { code: "io", message: "still locked" };
    }, 1);
    await expect(qcFail.fetchQuery(opts)).rejects.toBeTruthy();
    const errQuery = qcFail.getQueryCache().find({ queryKey: up.uk.report })!;
    expect(errQuery.state.status).toBe("error");
    expect(typeof opts.staleTime === "function" ? opts.staleTime(errQuery as never) : opts.staleTime).toBe(0);
  } finally {
    qcFail.clear();
  }
});

test("sourceSignature stays stable across distinct objects with identical source data and changes when fields change", () => {
  const a: UpdateSourceInfo = {
    provider: "github",
    destination: "Owner/Mod",
    origin: "manual",
    authenticated: false,
    spec: { provider: "github", repository: "Owner/Mod", tagPattern: "v{version}", asset: "mod-{version}.zip", channel: "stable" },
  };
  const b: UpdateSourceInfo = {
    ...a,
    spec: { ...a.spec! },
  };
  expect(sourceSignature(a)).toBe(sourceSignature(b));
  expect(sourceSignature(null)).toBe("");
  expect(sourceSignature(undefined)).toBe("");
  expect(sourceSignature({ ...a, destination: "Other/Mod" })).not.toBe(sourceSignature(a));
  expect(sourceSignature({ ...a, spec: { provider: "github", repository: "Owner/Mod", tagPattern: "r{version}", channel: "stable" } })).not.toBe(sourceSignature(a));
});

test("UpdateSourceModal shows an error banner with Retry instead of a silently blank form when offline load failed", async () => {
  prevDocumentDesc = Object.getOwnPropertyDescriptor(globalThis, "document");
  hadDocument = prevDocumentDesc !== undefined;
  patchedDocument = true;
  Object.defineProperty(globalThis, "document", {
    value: { querySelector: () => null, body: {}, documentElement: { lang: "en" } },
    configurable: true,
  });
  portalSpy = spyOn(dom, "createPortal").mockImplementation((node) => node as never);

  const qc = new QueryClient({ defaultOptions: { queries: { retry: false, retryOnMount: false, refetchOnMount: false } } });
  try {
    // Put the shared updates_check query into a settled error state (as after retries exhaust while mounted in MainList).
    await qc.fetchQuery({
      queryKey: up.uk.report,
      queryFn: async () => {
        throw { code: "io", message: "receipts.json could not be read" };
      },
      retry: false,
    }).catch(() => {});

    const html = renderToStaticMarkup(
      <QueryClientProvider client={qc}>
        <UpdateSourceModal target={{ kind: "eml", id: "custom-mod", name: "Custom Mod" }} onClose={() => {}} />
      </QueryClientProvider>,
    );
    expect(html).toContain("The update check failed");
    expect(html).toContain("receipts.json could not be read");
    expect(html).toContain("Retry");
  } finally {
    qc.clear();
  }
});

test("UpdateSourceModal shows a loading placeholder, not an empty editable form, while the first read runs", () => {
  prevDocumentDesc = Object.getOwnPropertyDescriptor(globalThis, "document");
  hadDocument = prevDocumentDesc !== undefined;
  patchedDocument = true;
  Object.defineProperty(globalThis, "document", {
    value: { querySelector: () => null, body: {}, documentElement: { lang: "en" } },
    configurable: true,
  });
  portalSpy = spyOn(dom, "createPortal").mockImplementation((node) => node as never);

  const qc = new QueryClient();
  try {
    expect(modUpdatesQueryOptions().refetchOnWindowFocus).toBe(false);
    const html = renderToStaticMarkup(
      <QueryClientProvider client={qc}>
        <UpdateSourceModal target={{ kind: "eml", id: "custom-mod", name: "Custom Mod" }} onClose={() => {}} />
      </QueryClientProvider>,
    );
    expect(html).toContain("aria-busy");
    expect(html).not.toContain('id="us-repo"');
    expect(html).not.toContain("The update check failed");
  } finally {
    qc.clear();
  }
});
