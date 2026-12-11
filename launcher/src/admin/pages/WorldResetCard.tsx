// "Reset the world" on the World rules page (0.2.0-dev.32.37, Pawz's ask for modpack testing): the host's (AdminHost
// .useWorldReset: the launcher stops the server, backs the world up, deletes it and starts the server again), so it shows
// while the server is stopped too, and nowhere in a host without it (Kilnwarden). A rented server: the game host's panel
// does it; a remote one: on that machine. The dialog names the server, says what happens in order, asks for the name typed
// (as Kill does) and whether to start the server again.
import { useState } from "react";
import { adminHost, type AdminWorldReset } from "../../api/admin";
import { useT } from "../../i18n";
import { useServerId } from "../common";
import { Button, Card, ConfirmDanger, Toggle } from "../ui";

const noReset = (): AdminWorldReset | undefined => undefined;

export function WorldResetCard() {
  const id = useServerId();
  const reset = (adminHost().useWorldReset ?? noReset)(id);
  return <WorldResetCardView reset={reset} />;
}

/** The card for what the host says (nothing when it says nothing). */
export function WorldResetCardView({ reset, open: openAtFirst = false }: { reset: AdminWorldReset | undefined; open?: boolean }) {
  const t = useT();
  const [open, setOpen] = useState(openAtFirst);
  const [startAfter, setStartAfter] = useState(true);
  if (!reset) return null;
  if (reset.kind !== "local")
    return (
      <Card title={t("admin.world.reset.title")} data-testid="world-reset" data-kind={reset.kind}
        actions={reset.kind === "rented" && reset.openPanel ? <Button size="s" onClick={reset.openPanel}>{t("admin.world.reset.openPanel")}</Button> : undefined}>
        <p className="k-hint">{reset.kind === "rented" ? t("admin.world.reset.rentedText") : t("admin.world.reset.remoteText")}</p>
      </Card>
    );
  return (
    <Card title={t("admin.world.reset.title")} data-testid="world-reset" data-kind="local"
      actions={<Button size="s" variant="danger" disabled={reset.busy} title={reset.busy ? t("admin.world.reset.busy") : undefined}
        onClick={() => { setStartAfter(true); setOpen(true); }}>{t("admin.world.reset.button")}</Button>}>
      <p className="k-hint">{t("admin.world.reset.text")}</p>
      <ConfirmDanger open={open} onClose={() => setOpen(false)} title={t("admin.world.reset.dialogTitle", { name: reset.name })}
        word={reset.name} action={t("admin.world.reset.action")} disabled={reset.busy}
        onConfirm={() => { void reset.reset({ startAfter }); }}
        message={
          <div className="k-stack" data-testid="world-reset-dialog">
            <p>{t("admin.world.reset.dialogIntro")}</p>
            <ol>
              {reset.running && <li>{t("admin.world.reset.stepStop")}</li>}
              <li>{t("admin.world.reset.stepBackup")}</li>
              <li>{t("admin.world.reset.stepDelete")}</li>
            </ol>
            <Toggle checked={startAfter} onChange={setStartAfter} label={t("admin.world.reset.startAfter")} />
          </div>
        } />
    </Card>
  );
}
