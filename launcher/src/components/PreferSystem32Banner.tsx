// Shown on Play when Windows started Enshrouded with PreferSystem32Images, causing dinput8.dll to be skipped (#241).
import type { ReactNode } from "react";
import { useNavigate } from "react-router-dom";
import { create } from "zustand";
import type { PreferSystem32 } from "../api/commands";
import { SendToSupport } from "../community/parts";
import { useT } from "../i18n";
import { Banner, Button } from "../ui";

const useDismissedPreferSystem32 = create<{ dismissed: Record<string, number> }>(() => ({ dismissed: {} }));

export function clearPreferSystem32Dismissed(gameId: string) {
  useDismissedPreferSystem32.setState((s) => {
    if (!(gameId in s.dismissed)) return s;
    const { [gameId]: _, ...rest } = s.dismissed;
    return { dismissed: rest };
  });
}

export type PreferSystem32FixKey =
  | "play.banner.preferSystem32Steam"
  | "play.banner.preferSystem32Game"
  | "play.banner.preferSystem32Unknown";

export function preferSystem32FixKey(p: Pick<PreferSystem32, "steamPrefersSystem32">): PreferSystem32FixKey {
  if (p.steamPrefersSystem32 === true) return "play.banner.preferSystem32Steam";
  if (p.steamPrefersSystem32 === false) return "play.banner.preferSystem32Game";
  return "play.banner.preferSystem32Unknown";
}

export function PreferSystem32BannerView({ prefer, onLogs, onDismiss, extraActions }: {
  prefer: Pick<PreferSystem32, "steamPrefersSystem32" | "launcherPrefersSystem32">;
  onLogs?: () => void;
  onDismiss?: () => void;
  extraActions?: ReactNode;
}) {
  const t = useT();
  const fixKey = preferSystem32FixKey(prefer);
  return (
    <Banner tone="warn" title={t("play.banner.preferSystem32Title")} actions={<>
      {onLogs && <Button size="s" onClick={onLogs}>{t("play.banner.supportReport")}</Button>}
      {extraActions}
      {onDismiss && <button type="button" className="k-link" onClick={onDismiss}>{t("common.dismiss")}</button>}
    </>}>
      <div className="k-stack">
        <p>{t("play.banner.preferSystem32Lead")}</p>
        <p>{t(fixKey)}</p>
        {prefer.launcherPrefersSystem32 === true && <p>{t("play.banner.preferSystem32Launcher")}</p>}
      </div>
    </Banner>
  );
}

export function PreferSystem32Notice({ gameId, prefer }: { gameId: string; prefer: PreferSystem32 }) {
  const nav = useNavigate();
  const dismissedPid = useDismissedPreferSystem32((s) => s.dismissed[gameId]);
  if (dismissedPid === prefer.pid) return null;
  return (
    <PreferSystem32BannerView
      prefer={prefer}
      onLogs={() => nav("/logs")}
      onDismiss={() => useDismissedPreferSystem32.setState((s) => ({ dismissed: { ...s.dismissed, [gameId]: prefer.pid } }))}
      extraActions={<SendToSupport from="banner" target={{ game: gameId }} kind="noload" />}
    />
  );
}
