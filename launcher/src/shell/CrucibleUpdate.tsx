// An update a Crucible pack offers for a mod with no update source of its own (kiln_manage::crucible::mod_updates;
// docs/kiln/launcher/crucible.md, "Update checks from Crucible packs"). The dialog says where it comes from (the pack,
// its creator, the pack's credit for the mod), installs it into the Library only on the player's Install, and asks a
// second time when the new version names other authors. The profile is not changed: "Use <version>" does that.
import { ExternalLink } from "lucide-react";
import { useEffect, useState } from "react";
import * as api from "../api/commands";
import type { LibraryRef } from "../api/commands";
import * as up from "../api/updates";
import type { ModUpdateStatus } from "../api/updates";
import { useQueryClient } from "@tanstack/react-query";
import { Badge, Banner, Button, KeyValue, Modal, errorText, fmtBytes, toast, waitTask } from "../ui";
import { useT } from "../i18n";

export function CrucibleUpdateModal({ status, onClose, onUse }: { status: ModUpdateStatus; onClose: () => void; onUse?: (ref: LibraryRef) => void }) {
  const t = useT();
  const qc = useQueryClient();
  const c = up.crucibleOf(status);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const [authors, setAuthors] = useState<{ installed: string[]; candidate: string[] } | null>(null);
  const [done, setDone] = useState<up.CrucibleInstallResult | null>(null);
  useEffect(() => { setAuthors(null); setError(null); setDone(null); }, [status.libraryRef.id, status.candidateVersion]);
  if (!c) return null;
  const version = status.candidateVersion ?? "";
  const page = up.pageOf(status);
  const link = up.creditLink(c.credit?.source);
  const install = async (acceptAuthors: boolean) => {
    const req = up.crucibleInstallRequest(status, acceptAuthors);
    if (!req) return;
    setBusy(true); setError(null);
    try {
      const r = await waitTask<up.CrucibleInstallResult>(await up.updatesCrucibleInstall(req));
      setDone(r); setAuthors(null);
      void qc.invalidateQueries({ queryKey: ["library_list"] });
      toast.ok(t("updates.crucible.installed", { name: status.name, version }), onUse ? undefined : t("updates.crucible.installedDetail", { version }));
    } catch (e) {
      const who = up.authorsConflict(e);
      if (who) setAuthors(who);
      else setError(errorText(e));
    } finally { setBusy(false); }
  };
  const names = (l: string[]) => (l.length ? l.join(", ") : t("updates.crucible.nobody"));

  return (
    <Modal open onClose={onClose} width={600} locked={busy} title={t("updates.crucible.title", { name: status.name })} footer={<>
      {page && <Button variant="ghost" icon={<ExternalLink />} onClick={() => void api.appOpenUrl(page).catch((e) => toast.error(e))}>{t("updates.crucible.openPack")}</Button>}
      {done
        ? <>
          {onUse && <Button variant="primary" onClick={() => { onUse(done.libraryRef); onClose(); }}>{t("updates.crucible.use", { version: done.libraryRef.version })}</Button>}
          <Button onClick={onClose}>{t("updates.crucible.close")}</Button>
        </>
        : <Button variant="primary" loading={busy} disabled={!!authors} onClick={() => void install(false)}>{t("updates.crucible.install", { version })}</Button>}
    </>}>
      <div className="k-stack" data-crucible-update={`${status.libraryRef.kind}/${status.libraryRef.id}`}>
        <p className="k-hint">{t("updates.crucible.intro", { name: status.name })}</p>
        <KeyValue rows={[
          [t("updates.crucible.installedVersion"), status.installedVersion],
          [t("updates.crucible.newVersion"), <span key="v">{version} <Badge tone="warn">{t("updates.crucible.badge")}</Badge></span>],
          [t("updates.crucible.pack"), <span key="p" data-crucible-pack>{c.packName}</span>],
          [t("updates.crucible.creator"), c.creator ?? t("updates.crucible.unknownCreator")],
          c.credit && [t("updates.crucible.credit"), <span key="c">{c.credit.author}{link && <> · <button type="button" className="k-link" onClick={() => void api.appOpenUrl(link).catch((e) => toast.error(e))}>{t("updates.crucible.creditLink")}</button></>}</span>],
          [t("updates.crucible.where"), c.installed ? t("updates.crucible.fromInstalled") : t("updates.crucible.fromSearch")],
          c.size > 0 && [t("updates.crucible.download"), fmtBytes(c.size)],
        ]} />
        {!done && (
          <Banner tone="warn" title={t("updates.crucible.trustTitle")}>{t("updates.crucible.trustBody")}</Banner>
        )}
        {authors && (
          <Banner tone="err" title={t("updates.crucible.authorsTitle")} actions={<>
            <Button size="s" onClick={onClose}>{t("updates.crucible.keep")}</Button>
            <Button size="s" variant="danger" loading={busy} onClick={() => void install(true)}>{t("updates.crucible.installAnyway")}</Button>
          </>}>{t("updates.crucible.authorsBody", { installed: names(authors.installed), candidate: names(authors.candidate) })}</Banner>
        )}
        {error && <Banner tone="err" title={t("updates.crucible.failed")}>{error}</Banner>}
        {done && <Banner tone="ok" title={t("updates.crucible.installed", { name: status.name, version: done.libraryRef.version })}>{onUse ? t("updates.crucible.useHint", { version: done.libraryRef.version }) : t("updates.crucible.installedDetail", { version: done.libraryRef.version })}</Banner>}
      </div>
    </Modal>
  );
}
