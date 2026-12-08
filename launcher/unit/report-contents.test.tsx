import { expect, test } from "bun:test";
import { renderToStaticMarkup } from "react-dom/server";
import { t } from "../src/i18n";
import { mockReportContents } from "../src/api/mockReport";
import { ReportContentsBody, ReportContentsFooter, previewWithTimeout } from "../src/components/ReportContents";

const noop = () => {};

test("previewWithTimeout rejects with a clear error if report_preview hangs", async () => {
  const stalled = () => new Promise<string>(() => {});
  await expect(previewWithTimeout(stalled, 20, "Report preview timed out while checking the game folder."))
    .rejects.toThrow("Report preview timed out while checking the game folder.");
});

test("previewWithTimeout resolves normally when report_preview completes in time", async () => {
  await expect(previewWithTimeout(async () => "ok", 1000)).resolves.toBe("ok");
});

const saveButtonTag = (html: string) => html.match(/<button[^>]*data-testid="krc-save"[^>]*>/)?.[0] ?? "";

test("ReportContents shows loading feedback while waiting, then enables Save and Retry on error/timeout", () => {
  const loadingHtml = renderToStaticMarkup(
    <>
      <ReportContentsBody contents={undefined} error={null} exclude={[]} onExclude={noop} onView={noop} onRetry={noop} />
      <ReportContentsFooter contents={undefined} error={null} onClose={noop} onSave={noop} />
    </>,
  );
  expect(loadingHtml).toContain(t("reportContents.loading"));
  expect(saveButtonTag(loadingHtml)).toContain("disabled");

  const err = new Error(t("reportContents.timedOut"));
  const failedHtml = renderToStaticMarkup(
    <>
      <ReportContentsBody contents={undefined} error={err} exclude={[]} onExclude={noop} onView={noop} onRetry={noop} />
      <ReportContentsFooter contents={undefined} error={err} onClose={noop} onSave={noop} />
    </>,
  );
  expect(failedHtml).toContain(t("reportContents.failed"));
  expect(failedHtml).toContain(t("reportContents.timedOut"));
  expect(failedHtml).toContain(t("common.retry"));
  expect(saveButtonTag(failedHtml)).not.toContain("disabled");

  const c = mockReportContents([]);
  const readyHtml = renderToStaticMarkup(
    <>
      <ReportContentsBody contents={c} error={null} exclude={[]} onExclude={noop} onView={noop} onRetry={noop} />
      <ReportContentsFooter contents={c} error={null} onClose={noop} onSave={noop} />
    </>,
  );
  expect(readyHtml).toContain("game/kiln/logs/kiln.log");
  expect(saveButtonTag(readyHtml)).not.toContain("disabled");
});
