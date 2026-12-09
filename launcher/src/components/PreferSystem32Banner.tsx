// Shown on Play when Windows started Enshrouded with PreferSystem32Images, causing dinput8.dll to be skipped (#241).
import type { ReactNode } from "react";
import { useNavigate } from "react-router-dom";
import type { PreferSystem32 } from "../api/commands";
import { SendToSupport } from "../community/parts";
import { useT } from "../i18n";
import { Banner, Button } from "../ui";

export type PreferSystem32FixKey =
  | "play.banner.preferSystem32Steam"
  | "play.banner.preferSystem32Game"
  | "play.banner.preferSystem32Unknown";

export function preferSystem32FixKey(p: Pick<PreferSystem32, "steamPrefersSystem32">): PreferSystem32FixKey {
  if (p.steamPrefersSystem32 === true) return "play.banner.preferSystem32Steam";
  if (p.steamPrefersSystem32 === false) return "play.banner.preferSystem32Game";
  return "play.banner.preferSystem32Unknown";
}

export function PreferSystem32BannerView({ prefer, onLogs, extraActions }: {
  prefer: Pick<PreferSystem32, "steamPrefersSystem32" | "launcherPrefersSystem32">;
  onLogs?: () => void;
  extraActions?: ReactNode;
}) {
  const t = useT();
  const fixKey = preferSystem32FixKey(prefer);
  return (
    <Banner tone="warn" title={t("play.banner.preferSystem32Title")} actions={<>
      {onLogs && <Button size="s" onClick={onLogs}>{t("play.banner.supportReport")}</Button>}
      {extraActions}
    </>}>
      <p>{t("play.banner.preferSystem32Lead")}</p>
      <p>{t(fixKey)}</p>
      {prefer.launcherPrefersSystem32 === true && <p>{t("play.banner.preferSystem32Launcher")}</p>}
    </Banner>
  );
}

export function PreferSystem32Notice({ gameId, prefer }: { gameId: string; prefer: PreferSystem32 }) {
  const nav = useNavigate();
  return (
    <PreferSystem32BannerView
      prefer={prefer}
      onLogs={() => nav("/logs")}
      extraActions={<SendToSupport from="banner" target={{ game: gameId }} kind="noload" />}
    />
  );
}
