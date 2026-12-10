// The AI assistants' questions (src-tauri/src/mcp/confirm.rs, docs/kiln/launcher/mcp.md): a destructive tool, a mod or
// pack not built on this PC, or a server-mod change that needs the player's consent waits for the player's Yes here.
// One question at a time, the oldest first (components/McpConfirmDialog.tsx shows it). The questions open when the page
// loads (a reload while one waited) come from mcp_status's `pending`; `kiln://mcp-confirm` adds ("ask") and takes away
// ("gone") the rest. No answer before `expiresAt` is No: the backend decides that, the page only counts down and lets
// the question go. Nothing here says Yes on its own; only the dialog's Yes button does.
import { useEffect } from "react";
import { create } from "zustand";
import * as api from "../api/commands";
import type { KilnEvents, McpAsk, McpStatus } from "../api/commands";
import { hasKey, t } from "../i18n";
import { fmtTime } from "../ui/format";

/** The questions waiting, oldest first. */
export const useMcpAsks = create<{ asks: McpAsk[] }>(() => ({ asks: [] }));

/** Questions that went (answered, timed out, gone): a stale `pending` list read before they went never brings them back. */
const gone = new Set<string>();

export function addAsk(a: McpAsk): void {
  if (gone.has(a.id)) return;
  useMcpAsks.setState((s) => (s.asks.some((x) => x.id === a.id) ? s : { asks: [...s.asks, a] }));
}

export function dropAsk(id: string): void {
  gone.add(id);
  useMcpAsks.setState((s) => ({ asks: s.asks.filter((x) => x.id !== id) }));
}

/** A `kiln://mcp-confirm` payload. */
export function onConfirmEvent(p: KilnEvents["kiln://mcp-confirm"]): void {
  if (p.state === "ask") {
    const { state: _, ...ask } = p;
    addAsk(ask);
  } else if (p.state === "gone") {
    dropAsk(p.id);
  }
}

/** The questions mcp_status lists as open (the page loaded while they waited). */
export async function loadPending(status: () => Promise<McpStatus> = api.mcpStatus): Promise<void> {
  const st = await status().catch(() => null);
  for (const a of st?.pending ?? []) addAsk(a);
}

/** The player's answer: the question leaves the page at once; one the backend no longer has (it timed out) is fine. */
export async function answerAsk(id: string, yes: boolean, send: (id: string, yes: boolean) => Promise<unknown> = api.mcpConfirmAnswer): Promise<void> {
  dropAsk(id);
  await send(id, yes).catch(() => null);
}

/** Whole seconds until the question stops waiting (0: it has). */
export function secondsLeft(a: Pick<McpAsk, "expiresAt">, now = Date.now()): number {
  return Math.max(0, Math.ceil((a.expiresAt - now) / 1000));
}

/** A value as the question shows it: `when` (a backup's time) in the player's own date format. */
function shown(args: Record<string, string> | undefined): Record<string, string> {
  const out: Record<string, string> = { ...(args ?? {}) };
  if (out.when) out.when = fmtTime(out.when);
  return out;
}

/** The question in the player's language: the locale's words for its key and lines (mcpConfirm.title.*,
 *  mcpConfirm.line.*), the backend's English where en.json has no such key (a newer backend). */
export function askText(a: McpAsk): { title: string; lines: string[] } {
  const title = a.key && hasKey(`mcpConfirm.title.${a.key}`) ? t(`mcpConfirm.title.${a.key}`, shown(a.args)) : a.title;
  const lines = (a.lines ?? []).map((l, i) => (hasKey(`mcpConfirm.line.${l.key}`) ? t(`mcpConfirm.line.${l.key}`, shown(l.args)) : a.details[i] ?? ""));
  return { title, lines: a.lines?.length ? lines : a.details };
}

type Listen = (handler: (p: KilnEvents["kiln://mcp-confirm"]) => void) => Promise<() => void>;

let hosts = 0;
let stopListening: (() => void) | null = null;

/** Counts one dialog host (AppShell, DeckApp). The first listens to `kiln://mcp-confirm` and reads the open questions;
 *  the function it returns takes it away again (the last one going stops listening; open questions stay with the
 *  backend, which says No when nobody answers). */
export function mountMcpConfirmHost(listen: Listen = (h) => api.onKilnEvent("kiln://mcp-confirm", h), status = api.mcpStatus): () => void {
  hosts += 1;
  if (hosts === 1) {
    let off = false;
    let unlisten: (() => void) | null = null;
    void listen(onConfirmEvent).then((u) => (off ? u() : (unlisten = u))).catch(() => {});
    void loadPending(status);
    stopListening = () => {
      off = true;
      unlisten?.();
    };
  }
  return () => {
    hosts = Math.max(0, hosts - 1);
    if (hosts === 0) {
      stopListening?.();
      stopListening = null;
    }
  };
}

/** For a dialog host: the question to show now (null: none) and how many more wait after it. */
export function useMcpConfirmHost(): { ask: McpAsk | null; waiting: number } {
  useEffect(() => mountMcpConfirmHost(), []);
  const asks = useMcpAsks((s) => s.asks);
  return { ask: asks[0] ?? null, waiting: Math.max(0, asks.length - 1) };
}

/** Tests: no questions, no hosts. */
export function resetMcpAsksForTests(): void {
  stopListening?.();
  stopListening = null;
  hosts = 0;
  gone.clear();
  useMcpAsks.setState({ asks: [] });
}
