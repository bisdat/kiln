// /servers/:id/configs: the server's mod configs. While it runs: live, through Kiln.Admin (each change checked by Kiln
// and applied at once, except entries marked Restart). While it is stopped: the files (comments kept), applied at the
// next start. (0.2.0-dev.32.25) `?mod=<id>` (the Mods page's "Open its settings"): that mod's file first.
// (0.2.0-dev.32.37) "Locked for players": which mod settings players have to take from the server (`?view=locks` opens it
// first); live it is AdminConfigsPage's second view, stopped it is ServerConfigLocks, built from the files.
import { useState } from "react";
import { useParams, useSearchParams } from "react-router-dom";
import AdminConfigsPage from "../../admin/pages/AdminConfigsPage";
import { ConfigEditor } from "../../components/ConfigEditor";
import { Page, PageHeader, Segmented } from "../../ui";
import { useServerStatus } from "./serverApi";
import { useT } from "../../i18n";
import { ServerConfigLocks } from "./ServerConfigLocks";

export default function ServerConfigsPage() {
  const t = useT();
  const { id = "" } = useParams();
  const st = useServerStatus(id);
  const [params] = useSearchParams();
  const mod = params.get("mod") ?? undefined;
  const first = params.get("view") === "locks" ? "locks" : "settings";
  const [view, setView] = useState<"settings" | "locks">(first);
  if (st.data?.state === "running") return <AdminConfigsPage initial={mod} view={first} />;
  return (
    <Page>
      <PageHeader title={t("servers.configs.title")} sub={view === "locks" ? t("admin.locks.subStopped") : t("servers.configs.sub")}
        actions={<Segmented aria-label={t("admin.locks.view")} value={view} onChange={setView}
          options={[{ id: "settings", label: t("admin.locks.tabSettings") }, { id: "locks", label: t("admin.locks.tabLocks") }]} />} />
      {view === "locks" ? <ServerConfigLocks id={id} /> : <ConfigEditor target={{ server: id }} initial={mod} />}
    </Page>
  );
}
