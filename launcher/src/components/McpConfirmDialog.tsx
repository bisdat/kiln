// The AI assistants' question (shell/mcpConfirm.ts holds the queue; src-tauri/src/mcp/confirm.rs asks): what the
// player's own AI assistant wants to do, in plain words (what goes or gets installed, and from where), with a
// countdown; no answer in time is No. No has the first focus, so Enter or the Deck's A on a question that just appeared
// says No; Escape, a click beside the dialog and the Deck's B say No as well. Yes is only ever pressed on purpose: it
// never has the first focus, and it works only once the question has been on screen a moment (ARM_MS), so a click or
// a key meant for the page under it can't say Yes.
import { useEffect, useState } from "react";
import type { McpAsk } from "../api/commands";
import { DeckButton, Dialog } from "../deck/ui";
import { useT } from "../i18n";
import { answerAsk, askText, dropAsk, secondsLeft, useMcpConfirmHost } from "../shell/mcpConfirm";
import { Button, Modal } from "../ui";

/** How long Yes waits before it can be pressed. */
export const ARM_MS = 1000;

/** The time now, again every `ms`. */
function useNow(ms = 1000): number {
  const [now, setNow] = useState(() => Date.now());
  useEffect(() => {
    const id = setInterval(() => setNow(Date.now()), ms);
    return () => clearInterval(id);
  }, [ms]);
  return now;
}

/** False until the question has been on screen ARM_MS (exported for its test). */
export function useArmed(): boolean {
  const [armed, setArmed] = useState(false);
  useEffect(() => {
    const id = setTimeout(() => setArmed(true), ARM_MS);
    return () => clearTimeout(id);
  }, []);
  return armed;
}

/** The question the page shows: counts down, and lets it go when its time is up (the backend has said No then). */
function useQuestion(ask: McpAsk) {
  const now = useNow();
  const armed = useArmed();
  const left = secondsLeft(ask, now);
  useEffect(() => {
    if (left === 0) dropAsk(ask.id);
  }, [left, ask.id]);
  return { now, armed, answer: (yes: boolean) => void answerAsk(ask.id, yes) };
}

/** What the question says: the lead, the question itself, what it touches, the tool, the time left, how many wait. */
export function McpAskBody({ ask, waiting, now }: { ask: McpAsk; waiting: number; now: number }) {
  const t = useT();
  const { title, lines } = askText(ask);
  return (
    <div className="k-col" style={{ gap: 10 }} data-testid="mcp-confirm" data-tool={ask.tool}>
      <div className="k-hint">{t("mcpConfirm.lead")}</div>
      <strong data-testid="mcp-confirm-title" style={{ overflowWrap: "anywhere" }}>{title}</strong>
      {lines.length > 0 && (
        <ul data-testid="mcp-confirm-lines" aria-label={t("mcpConfirm.listAria")} tabIndex={0}
          style={{ maxHeight: 260, overflowY: "auto", margin: 0, paddingLeft: 18, display: "flex", flexDirection: "column", gap: 4 }}>
          {lines.map((l, i) => <li key={i} style={{ overflowWrap: "anywhere" }}>{l}</li>)}
        </ul>
      )}
      <div className="k-hint" data-testid="mcp-confirm-tool">{t("mcpConfirm.tool", { tool: ask.tool })}</div>
      <div className="k-hint" role="timer" data-testid="mcp-confirm-countdown">{t("mcpConfirm.countdown", { seconds: secondsLeft(ask, now) })}</div>
      {waiting > 0 && <div className="k-hint" data-testid="mcp-confirm-waiting">{t("mcpConfirm.waiting", { count: waiting })}</div>}
    </div>
  );
}

/** The desktop dialog's buttons: No first and focused, Yes (danger) never focused first and off until armed. */
export function McpButtons({ armed, answer }: { armed: boolean; answer: (yes: boolean) => void }) {
  const t = useT();
  return (
    <>
      <Button data-autofocus="" onClick={() => answer(false)} data-testid="mcp-confirm-no">{t("mcpConfirm.no")}</Button>
      <Button variant="danger" disabled={!armed} onClick={() => answer(true)} data-testid="mcp-confirm-yes">{t("mcpConfirm.yes")}</Button>
    </>
  );
}

/** The Deck dialog's buttons: No has the first focus (A says No), Yes is danger, never primary, off until armed. */
export function DeckMcpButtons({ armed, answer }: { armed: boolean; answer: (yes: boolean) => void }) {
  const t = useT();
  return (
    <>
      <DeckButton autoFocus onClick={() => answer(false)}>{t("mcpConfirm.no")}</DeckButton>
      <DeckButton danger disabled={!armed} onClick={() => answer(true)}>{t("mcpConfirm.yes")}</DeckButton>
    </>
  );
}

function DesktopQuestion({ ask, waiting }: { ask: McpAsk; waiting: number }) {
  const t = useT();
  const { now, armed, answer } = useQuestion(ask);
  return (
    <Modal open title={t("mcpConfirm.heading")} onClose={() => answer(false)} width={560} footer={<McpButtons armed={armed} answer={answer} />}>
      <McpAskBody ask={ask} waiting={waiting} now={now} />
    </Modal>
  );
}

function DeckQuestion({ ask, waiting }: { ask: McpAsk; waiting: number }) {
  const t = useT();
  const { now, armed, answer } = useQuestion(ask);
  return (
    <Dialog name="mcp-confirm" title={t("mcpConfirm.heading")} onClose={() => answer(false)} backLabel={t("mcpConfirm.no")} wide
      buttons={<DeckMcpButtons armed={armed} answer={answer} />}>
      <McpAskBody ask={ask} waiting={waiting} now={now} />
    </Dialog>
  );
}

/** The desktop dialog (mounted once in the shell). */
export function McpConfirmHost() {
  const { ask, waiting } = useMcpConfirmHost();
  return ask ? <DesktopQuestion key={ask.id} ask={ask} waiting={waiting} /> : null;
}

/** The Deck's dialog (mounted once in DeckApp). */
export function DeckMcpConfirmHost() {
  const { ask, waiting } = useMcpConfirmHost();
  return ask ? <DeckQuestion key={ask.id} ask={ask} waiting={waiting} /> : null;
}
