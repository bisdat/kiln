// Red-first unit tests for per-profile worlds & characters and archive-to-free-slots.
import { expect, test } from "bun:test";
import { readdirSync, readFileSync } from "node:fs";
import { renderToStaticMarkup } from "react-dom/server";
import type {
  ArchiveSlotResult,
  LogicalSaveSlot,
  ProfileSavesStatus,
  RestoreArchiveResult,
  SaveArchive,
  SaveBackup,
  SetIsolationResult,
  SlotOccupancy,
} from "../src/api/commands";
import { backupReasonText } from "../src/components/SaveBackups";
import { ProfileSavesBanner, SteamCloudFreeWarning, formatSlotLabel } from "../src/components/SaveArchives";
import { t } from "../src/i18n";
import en from "../src/i18n/en.json";
import { flatten } from "../src/i18n/format";

function ensureStorage() {
  const store = new Map<string, string>();
  (globalThis as { localStorage?: unknown }).localStorage ??= {
    getItem: (k: string) => store.get(k) ?? null,
    setItem: (k: string, v: string) => void store.set(k, v),
    removeItem: (k: string) => void store.delete(k),
  };
}

const backup = (o: Partial<SaveBackup>): SaveBackup => ({
  id: "x",
  created: "2026-12-08T00:00:00Z",
  reason: "launch",
  profileId: null,
  fingerprint: null,
  note: null,
  files: 1,
  bytes: 1,
  ...o,
});

test("profile-swap backup reason has a translated label", () => {
  expect(backupReasonText(backup({ reason: "profile-swap" }))).toBe(t("saveBackups.reason.profileSwap"));
});

test("slot label helper formats ksd, legacy hex, and legacy characters clearly", () => {
  expect(formatSlotLabel("world", "ksd", "world0", 0)).toContain("1");
  expect(formatSlotLabel("character", "ksd", "character2", 2)).toContain("3");
  expect(formatSlotLabel("world", "legacy-hex", "3ad85aea", 0)).toContain("3ad85aea");
  expect(formatSlotLabel("character", "legacy-characters", "characters", null)).toBeTruthy();
});

test("Steam Cloud warning and profile save status banner render clear safety guidance", () => {
  const cloudHtml = renderToStaticMarkup(<SteamCloudFreeWarning />);
  expect(cloudHtml).toContain("Steam Cloud");
  expect(cloudHtml).toContain("data-testid=\"steam-cloud-free-warning\"");

  const isolatedStatus: ProfileSavesStatus = {
    gameId: "client-steam",
    activeProfileId: "creative",
    activeProfileName: "Creative",
    isolated: true,
    liveOwner: { kind: "profile", profileId: "creative" },
    steamCloud: true,
    recoveryNote: "Recovered an interrupted swap.",
    pendingRecovery: false,
    stashedProfiles: [],
  };
  const isoHtml = renderToStaticMarkup(<ProfileSavesBanner status={isolatedStatus} />);
  expect(isoHtml).toContain("Creative");
  expect(isoHtml).toContain("Recovered an interrupted swap.");
  expect(isoHtml).toContain("data-testid=\"profile-saves-status\"");

  const sharedStatus: ProfileSavesStatus = {
    ...isolatedStatus,
    isolated: false,
    liveOwner: { kind: "shared" },
    recoveryNote: null,
  };
  const sharedHtml = renderToStaticMarkup(<ProfileSavesBanner status={sharedStatus} />);
  expect(sharedHtml.replace(/&amp;/g, "&")).toContain(t("profileSaves.sharedTitle"));
});

test("mock archive, free-slot, game-running refusal, slot-remapping restore, and delete work end to end", async () => {
  ensureStorage();
  const { mockInvoke, mockStartOutside, mockStopGame } = await import("../src/api/mock");
  const gid = "client-steam";

  const beforeSlots = await mockInvoke<LogicalSaveSlot[]>("saves_slots", { gameId: gid });
  const world = beforeSlots.find((s) => s.kind === "world");
  expect(world).toBeDefined();

  // Game running must refuse archiving with freeSlot: true
  mockStartOutside(0, gid);
  await expect(
    mockInvoke("saves_archive", {
      gameId: gid,
      path: world!.primaryPath,
      name: "Blocked While Running",
      note: null,
      freeSlot: true,
    }),
  ).rejects.toThrow();
  mockStopGame(gid);

  // Archive & free slot while stopped
  const arch = await mockInvoke<ArchiveSlotResult>("saves_archive", {
    gameId: gid,
    path: world!.primaryPath,
    name: "Main Realm",
    note: "need slot",
    freeSlot: true,
  });
  expect(arch.archive.name).toBe("Main Realm");
  expect(arch.archive.freedSlot).toBe(true);
  expect(arch.steamCloudWarning).toBe(true);
  expect(arch.freedFiles.length).toBeGreaterThan(0);

  const afterFree = await mockInvoke<LogicalSaveSlot[]>("saves_slots", { gameId: gid });
  expect(afterFree.some((s) => s.slotKey === world!.slotKey)).toBe(false);

  const archives = await mockInvoke<SaveArchive[]>("saves_archives", { gameId: gid });
  expect(archives.some((a) => a.id === arch.archive.id)).toBe(true);

  const opts = await mockInvoke<SlotOccupancy[]>("saves_archive_slots", {
    gameId: gid,
    archiveId: arch.archive.id,
  });
  expect(opts.length).toBeGreaterThan(0);
  const altFree = opts.find((o) => !o.occupied && o.slotKey !== world!.slotKey);
  expect(altFree).toBeDefined();

  // Game running must refuse restore
  mockStartOutside(0, gid);
  await expect(
    mockInvoke("saves_archive_restore", {
      gameId: gid,
      archiveId: arch.archive.id,
      targetSlot: altFree!.slotKey,
      allowOverwrite: false,
    }),
  ).rejects.toThrow();
  mockStopGame(gid);

  // Restore into a DIFFERENT slot (slot remapping!)
  const restored = await mockInvoke<RestoreArchiveResult>("saves_archive_restore", {
    gameId: gid,
    archiveId: arch.archive.id,
    targetSlot: altFree!.slotKey,
    allowOverwrite: false,
  });
  expect(restored.restoredSlot).toBe(altFree!.slotKey);
  expect(restored.steamCloudWarning).toBe(true);

  // Occupied slot without allowOverwrite is refused
  await expect(
    mockInvoke("saves_archive_restore", {
      gameId: gid,
      archiveId: arch.archive.id,
      targetSlot: altFree!.slotKey,
      allowOverwrite: false,
    }),
  ).rejects.toThrow();

  // Occupied slot WITH allowOverwrite succeeds and makes a safety backup
  const overwritten = await mockInvoke<RestoreArchiveResult>("saves_archive_restore", {
    gameId: gid,
    archiveId: arch.archive.id,
    targetSlot: altFree!.slotKey,
    allowOverwrite: true,
  });
  expect(overwritten.backupId).toBeTruthy();

  // Delete archive
  await mockInvoke("saves_archive_delete", { gameId: gid, archiveId: arch.archive.id });
  const afterDel = await mockInvoke<SaveArchive[]>("saves_archives", { gameId: gid });
  expect(afterDel.some((a) => a.id === arch.archive.id)).toBe(false);
});

test("mock per-profile save isolation defaults OFF, seeds empty/copy, and swaps on profile activation", async () => {
  ensureStorage();
  const { mockInvoke, mockStartOutside, mockStopGame } = await import("../src/api/mock");
  const gid = "client-steam";

  const st0 = await mockInvoke<ProfileSavesStatus>("saves_profile_status", { gameId: gid });
  expect(st0.isolated).toBe(false);
  expect(st0.liveOwner.kind).toBe("shared");

  // Create a new profile "Creative Test" (defaults to isolatedSaves = false)
  const created = await mockInvoke<{ id: string; isolatedSaves?: boolean }>("profile_create", {
    name: "Creative Test",
    copyFrom: null,
  });
  expect(created.isolatedSaves ?? false).toBe(false);

  // Activate it, then enable isolated saves with seedMode = "empty"
  await mockInvoke("profile_activate", { profileId: created.id, gameId: gid });

  // Refused while game is running
  mockStartOutside(0, gid);
  await expect(
    mockInvoke("saves_profile_set_isolation", {
      profileId: created.id,
      gameId: gid,
      isolated: true,
      seedMode: "empty",
    }),
  ).rejects.toThrow();
  mockStopGame(gid);

  const iso = await mockInvoke<SetIsolationResult>("saves_profile_set_isolation", {
    profileId: created.id,
    gameId: gid,
    isolated: true,
    seedMode: "empty",
  });
  expect(iso.profile.isolatedSaves).toBe(true);
  expect(iso.status?.isolated).toBe(true);
  expect(iso.status?.liveOwner).toEqual({ kind: "profile", profileId: created.id });

  const creativeSlots = await mockInvoke<LogicalSaveSlot[]>("saves_slots", { gameId: gid });
  expect(creativeSlots.length).toBe(0);

  // Switch back to a shared profile -> shared worlds return!
  await mockInvoke("profile_activate", { profileId: "ember-run", gameId: gid });
  const backShared = await mockInvoke<ProfileSavesStatus>("saves_profile_status", { gameId: gid });
  expect(backShared.isolated).toBe(false);
  expect(backShared.liveOwner.kind).toBe("shared");
  const sharedSlots = await mockInvoke<LogicalSaveSlot[]>("saves_slots", { gameId: gid });
  expect(sharedSlots.length).toBeGreaterThan(0);

  // Clean up: disable isolation on Creative Test
  const off = await mockInvoke<SetIsolationResult>("saves_profile_set_isolation", {
    profileId: created.id,
    gameId: gid,
    isolated: false,
    seedMode: null,
  });
  expect(off.profile.isolatedSaves ?? false).toBe(false);

  // CopyCurrent on an INACTIVE profile while game is running must refuse!
  const inactive = await mockInvoke<{ id: string }>("profile_create", {
    name: "Inactive Copy Test",
    copyFrom: null,
  });
  mockStartOutside(0, gid);
  await expect(
    mockInvoke("saves_profile_set_isolation", {
      profileId: inactive.id,
      gameId: gid,
      isolated: true,
      seedMode: "copy-current",
    }),
  ).rejects.toThrow();
  mockStopGame(gid);
});

test("mock profile_save preserves isolatedSaves, gameId=null rules, and profile_delete clears stashes", async () => {
  ensureStorage();
  const { mockInvoke } = await import("../src/api/mock");
  const gid = "client-steam";
  const p2 = await mockInvoke<{ id: string }>("profile_create", {
    name: "Delete Guard Test",
    copyFrom: null,
  });

  // CopyCurrent without a gameId must refuse!
  await expect(
    mockInvoke("saves_profile_set_isolation", {
      profileId: p2.id,
      gameId: null,
      isolated: true,
      seedMode: "copy-current",
    }),
  ).rejects.toThrow();

  // Disable without gameId restores live saves owned by this profile back to shared
  await mockInvoke("saves_profile_set_isolation", {
    profileId: p2.id,
    gameId: gid,
    isolated: true,
    seedMode: "empty",
  });
  await mockInvoke("profile_activate", { profileId: p2.id, gameId: gid });
  await expect(mockInvoke("profile_delete", { profileId: p2.id })).rejects.toThrow();
  const offNoGame = await mockInvoke<SetIsolationResult>("saves_profile_set_isolation", {
    profileId: p2.id,
    gameId: null,
    isolated: false,
    seedMode: null,
  });
  expect(offNoGame.profile.isolatedSaves ?? false).toBe(false);
  expect((await mockInvoke<ProfileSavesStatus>("saves_profile_status", { gameId: gid })).liveOwner.kind).toBe("shared");
  await mockInvoke("profile_activate", { profileId: "ember-run", gameId: gid });

  // profile_save preserves isolatedSaves, and deleting an isolated profile clears stashedProfiles
  await mockInvoke("saves_profile_set_isolation", {
    profileId: p2.id,
    gameId: gid,
    isolated: true,
    seedMode: "empty",
  });
  const loadedProf = await mockInvoke<Record<string, unknown>>("profile_get", { profileId: p2.id });
  const savedProf = await mockInvoke<Record<string, unknown>>("profile_save", {
    profile: { ...loadedProf, isolatedSaves: false },
  });
  expect(savedProf.isolatedSaves).toBe(true);
  await mockInvoke("profile_delete", { profileId: p2.id });
  const stAfterDel = await mockInvoke<ProfileSavesStatus>("saves_profile_status", { gameId: gid });
  expect(stAfterDel.stashedProfiles.some((s) => s.profileId === p2.id)).toBe(false);
});

test("every locale translates all new save archive and per-profile save keys", () => {
  const keys = [
    "saveBackups.reason.profileSwap",
    "profilesSettings.ownSaves",
    "profilesSettings.savesIsolation",
    "saveArchives.title",
    "saveArchives.archiveSlot",
    "saveArchives.freeSlot",
    "saveArchives.steamCloudFreeWarning",
    "saveArchives.restoreTitle",
    "profileSaves.sharedTitle",
    "profileSaves.isolatedTitle",
    "profileSaves.enableAction",
    "profileSaves.disableAction",
    "profileSaves.seedCopy",
    "profileSaves.seedEmpty",
  ];
  const english = flatten(en as never) as Record<string, string>;
  const dir = new URL("../src/i18n/", import.meta.url).pathname;
  const files = readdirSync(dir).filter((f) => f.endsWith(".json") && f !== "en.json");
  expect(files.length).toBe(10);
  for (const f of files) {
    const table = flatten(JSON.parse(readFileSync(dir + f, "utf8"))) as Record<string, string>;
    for (const k of keys) {
      expect(typeof english[k], `en.json missing ${k}`).toBe("string");
      expect(typeof table[k], `${f} missing ${k}`).toBe("string");
      expect(table[k], `${f} ${k} still English`).not.toBe(english[k]);
    }
  }
});
