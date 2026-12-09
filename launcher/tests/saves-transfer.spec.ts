// Portable save & Kiln mod-data export/import flow on /saves at 1280x800 (Steam Deck viewport).
import { expect, test, type Page } from "@playwright/test";

async function openSaves(page: Page) {
  await page.setViewportSize({ width: 1280, height: 800 });
  await page.goto("/#/saves");
  await page.locator(".k-splash").waitFor({ state: "detached" });
  await expect(page.getByTestId("save-transfer-card")).toBeVisible();
}

test("portable export and import modals work end-to-end with dry-run inspect, security refusal, and safety backup", async ({ page }) => {
  await openSaves(page);

  // Fits 1280x800 without horizontal overflow
  const overflowX = await page.evaluate(() => document.documentElement.scrollWidth > innerWidth + 1);
  expect(overflowX).toBe(false);

  // 1. Export Kiln mod data only (default scope)
  await page.getByTestId("save-transfer-export-btn").click();
  const exportDlg = page.getByRole("dialog", { name: "Export portable save bundle" });
  await expect(exportDlg).toBeVisible();
  const kilnRadio = exportDlg.getByRole("radio", { name: "Kiln mod data only" });
  const fullRadio = exportDlg.getByRole("radio", { name: "Full saves + Kiln mod data" });
  await expect(kilnRadio).toHaveAttribute("aria-checked", "true");
  await expect(exportDlg).not.toContainText("Vanilla saves");

  // Keyboard navigation switches between scopes (ArrowRight) and back (ArrowLeft)
  await kilnRadio.focus();
  await page.keyboard.press("ArrowRight");
  await expect(fullRadio).toHaveAttribute("aria-checked", "true");
  await expect(exportDlg).toContainText("Vanilla saves");
  await page.keyboard.press("ArrowLeft");
  await expect(kilnRadio).toHaveAttribute("aria-checked", "true");

  await exportDlg.getByTestId("save-transfer-export-submit").click();
  await expect(page.locator(".k-toasts")).toContainText(/Exported \d+ file/);
  await expect(page.locator(".k-toasts")).toContainText(/kiln-mod-data-\d{4}-\d{2}-\d{2}\.zip/);

  // 2. Export Full saves + Kiln mod data
  await page.getByTestId("save-transfer-export-btn").click();
  await expect(exportDlg).toBeVisible();
  await fullRadio.click();
  await expect(exportDlg).toContainText("Vanilla saves");
  await exportDlg.getByTestId("save-transfer-export-submit").click();
  await expect(page.locator(".k-toasts")).toContainText(/kiln-full-saves-\d{4}-\d{2}-\d{2}\.zip/);

  // 3. Import refuses unsafe archive with clear error banner and disabled Import button
  await page.getByTestId("save-transfer-import-btn").click();
  const importDlg = page.getByRole("dialog", { name: "Import portable save bundle" });
  await expect(importDlg).toBeVisible();
  const pathInput = importDlg.locator("#save-transfer-path-input");
  await pathInput.fill("bad-dll.zip");
  await importDlg.getByTestId("save-transfer-inspect-btn").click();
  await expect(importDlg.getByTestId("save-transfer-inspect-error")).toContainText("Transfer archive refused");
  await expect(importDlg.getByTestId("save-transfer-inspect-error")).toContainText("evil.dll");
  await expect(importDlg.getByTestId("save-transfer-import-submit")).toBeDisabled();

  // 4. Switch to valid Windows cross-platform bundle -> dry-run preview + overwrite confirmation + safety backup
  await importDlg.getByTestId("save-transfer-pick-another").click();
  await importDlg.locator("#save-transfer-path-input").fill("cross-win-kiln.zip");
  await importDlg.getByTestId("save-transfer-inspect-btn").click();

  const preview = importDlg.getByTestId("save-transfer-preview");
  await expect(preview).toBeVisible();
  await expect(preview).toContainText("v1");
  await expect(preview).toContainText("windows");
  await expect(preview).toContainText("Kiln mod data only");
  await expect(importDlg.getByTestId("save-transfer-overwrite-section")).toBeVisible();
  await expect(importDlg.getByTestId("save-transfer-overwrite-list")).toContainText("kiln/data/worlds/3ad85aea/manifests/7.json");

  // Import stays disabled until overwrite confirmation switch is checked
  const submitImport = importDlg.getByTestId("save-transfer-import-submit");
  await expect(submitImport).toBeDisabled();
  await importDlg.getByText("Back up existing files and overwrite them during import", { exact: true }).click();
  await expect(importDlg.getByRole("switch", { name: /Back up existing files and overwrite/i })).toBeChecked();
  await expect(submitImport).toBeEnabled();

  await submitImport.click();
  await expect(importDlg).toHaveCount(0);
  await expect(page.locator(".k-toasts")).toContainText(/Imported \d+ file/);
  await expect(page.locator(".k-toasts")).toContainText("Pre-import safety backup:");

  // Safety backup appears in Save backups table
  await expect(page.getByRole("table", { name: /backups/i })).toContainText("before importing save transfer");
});

test("clean import with no overwrites enables Import immediately without confirmation toggle", async ({ page }) => {
  await openSaves(page);
  await page.evaluate(() => {
    const m = (window as unknown as {
      __kilnMock: { seedTransferBundle: (p: string, b: unknown) => void; pickTransfer: (p: string) => void };
    }).__kilnMock;
    m.seedTransferBundle("clean-deck-import.zip", {
      format: 1,
      scope: "kiln-only",
      created: "2026-12-09T10:00:00Z",
      sourceOs: "windows",
      sourcePlatform: "windows",
      sourceGameId: "win-pc",
      kilnVersion: "0.2.0-dev",
      profile: null,
      kilnFiles: [
        { category: "kiln-characters", path: "kiln/data/characters/clean-new-char.json", size: 640 },
      ],
      saveFiles: [],
    });
    m.pickTransfer("clean-deck-import.zip");
  });

  await page.getByTestId("save-transfer-import-btn").click();
  const importDlg = page.getByRole("dialog", { name: "Import portable save bundle" });
  await expect(importDlg.getByTestId("save-transfer-clean-banner")).toBeVisible();
  const submitImport = importDlg.getByTestId("save-transfer-import-submit");
  await expect(submitImport).toBeEnabled();
  await submitImport.click();
  await expect(importDlg).toHaveCount(0);
  await expect(page.locator(".k-toasts")).toContainText("Imported 1 file");
});

test("export and import controls disable while Enshrouded is running", async ({ page }) => {
  await openSaves(page);
  await page.evaluate(() => (window as unknown as { __kilnMock: { startOutside: (s: number) => void } }).__kilnMock.startOutside(0));
  await expect(page.getByTestId("save-transfer-export-btn")).toBeDisabled();
  await expect(page.getByTestId("save-transfer-import-btn")).toBeDisabled();
});
