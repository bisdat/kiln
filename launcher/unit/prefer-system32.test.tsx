// Client PreferSystem32Images warning banner on Play (#241).
import { readdirSync, readFileSync } from "node:fs";
import { join } from "node:path";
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
      onDismiss={() => {}}
    />,
  );
  expect(html).toContain('role="status"');
  expect(html).toContain("k-tone-warn");
  expect(html).toContain('class="k-stack"');
  expect(html).toContain(">Support report</button>");
  expect(html).toContain(">Dismiss</button>");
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

test("all 11 locale files ship safe PreferSystem32 copy without em dashes or Defender-disabling advice", () => {
  const dir = join(import.meta.dirname, "..", "src", "i18n");
  const files = readdirSync(dir).filter((f) => f.endsWith(".json")).sort();
  expect(files.length).toBe(11);
  for (const file of files) {
    const d = JSON.parse(readFileSync(join(dir, file), "utf8"));
    const strings = [
      d.play?.run?.kilnMissingPreferSystem32,
      d.play?.banner?.preferSystem32Title,
      d.play?.banner?.preferSystem32Lead,
      d.play?.banner?.preferSystem32Steam,
      d.play?.banner?.preferSystem32Game,
      d.play?.banner?.preferSystem32Unknown,
      d.play?.banner?.preferSystem32Launcher,
      d.shell?.gameState?.noKilnDetailPreferSystem32,
    ];
    for (const s of strings) {
      expect(typeof s, `${file}`).toBe("string");
      expect(s.trim().length, `${file}`).toBeGreaterThan(0);
      expect(s, `${file}: em dash`).not.toContain("\u2014");
      expect(s.toLowerCase(), `${file}: defender`).not.toContain("defender");
    }
    expect(d.play.banner.preferSystem32Steam, file).toContain("Steam >");
  }
});
