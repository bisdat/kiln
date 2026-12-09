// Client PreferSystem32Images warning banner on Play (#241).
import { expect, test } from "bun:test";
import { renderToStaticMarkup } from "react-dom/server";
import en from "../src/i18n/en.json";
import { PreferSystem32BannerView, preferSystem32FixKey } from "../src/components/PreferSystem32Banner";

const text = (html: string) =>
  html
    .replace(/<[^>]+>/g, " ")
    .replace(/&#x27;/g, "'")
    .replace(/&quot;/g, '"')
    .replace(/&gt;/g, ">")
    .replace(/&amp;/g, "&")
    .replace(/\s+/g, " ");

test("routes banner guidance by whether steam.exe also carries PreferSystem32", () => {
  expect(preferSystem32FixKey({ steamPrefersSystem32: true })).toBe("play.banner.preferSystem32Steam");
  expect(preferSystem32FixKey({ steamPrefersSystem32: false })).toBe("play.banner.preferSystem32Game");
  expect(preferSystem32FixKey({ steamPrefersSystem32: null })).toBe("play.banner.preferSystem32Unknown");
});

test("when steam.exe inherited PreferSystem32, shows exact Steam > Exit cure and Support report button", () => {
  const html = renderToStaticMarkup(
    <PreferSystem32BannerView
      prefer={{ steamPrefersSystem32: true, launcherPrefersSystem32: false }}
      onLogs={() => {}}
    />,
  );
  expect(html).toContain('role="status"');
  expect(html).toContain("k-tone-warn");
  expect(html).toContain(">Support report</button>");
  const words = text(html);
  expect(words).toContain(en.play.banner.preferSystem32Title);
  expect(words).toContain("Prefer System32");
  expect(words).toContain("dinput8.dll");
  expect(words).toContain("Close Enshrouded, quit Steam completely via Steam > Exit");
  expect(words).toContain("start Steam fresh from the Start menu, and press Play again");
  expect(words).not.toContain("Kiln Launcher also inherited this flag");
  expect(words).not.toContain("\u2014");
});

test("when Kiln Launcher also carries PreferSystem32, advises reopening launcher from Start menu too", () => {
  const html = renderToStaticMarkup(
    <PreferSystem32BannerView
      prefer={{ steamPrefersSystem32: true, launcherPrefersSystem32: true }}
      onLogs={() => {}}
    />,
  );
  const words = text(html);
  expect(words).toContain("Close and reopen Kiln Launcher from the Start menu");
  expect(words).not.toContain("\u2014");
});

test("when only enshrouded.exe carries PreferSystem32, mentions Steam > Exit cure and Exploit protection safely", () => {
  const html = renderToStaticMarkup(
    <PreferSystem32BannerView
      prefer={{ steamPrefersSystem32: false, launcherPrefersSystem32: false }}
      onLogs={() => {}}
    />,
  );
  const words = text(html);
  expect(words).toContain("Close Enshrouded, quit Steam completely via Steam > Exit, start Steam fresh from the Start menu, and press Play again");
  expect(words).toContain("Exploit protection");
  expect(words.toLowerCase()).not.toContain("disable windows defender");
  expect(words).not.toContain("\u2014");
});

test("when steam.exe status is unknown, still shows the exact Steam > Exit cure", () => {
  const html = renderToStaticMarkup(
    <PreferSystem32BannerView
      prefer={{ steamPrefersSystem32: null, launcherPrefersSystem32: null }}
      onLogs={() => {}}
    />,
  );
  const words = text(html);
  expect(words).toContain("Close Enshrouded, quit Steam completely via Steam > Exit");
  expect(words).toContain("start Steam fresh from the Start menu, and press Play again");
  expect(words).not.toContain("\u2014");
});
