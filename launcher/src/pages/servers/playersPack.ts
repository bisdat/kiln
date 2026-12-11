// (0.2.0-dev.32.37) The players' pack picker's rules (ServerPlayersPack.tsx; tested in unit/players-pack.test.ts).
import type { LibraryEntry } from "../../api/commands";
import { SERVER_KINDS } from "./serverModsModel";

/** A Library entry only players need: a kind no server folder takes, or a copy made for the game client. */
export function clientOnly(e: LibraryEntry): boolean {
  return !SERVER_KINDS.includes(e.kind) || e.versions.some((v) => v.side === "client");
}

/** The picker's rows: Library mods the server does not run (no pack layers or player layers), client-only ones first,
 *  then by name; `q` filters by name or id. */
export function pickRows(library: LibraryEntry[], onServer: { kind: string; id: string }[], q = ""): LibraryEntry[] {
  const needle = q.trim().toLowerCase();
  return library
    .filter((e) => e.versions.length > 0 && !e.id.startsWith("pack.") && !e.id.startsWith("local."))
    .filter((e) => !onServer.some((m) => m.kind === e.kind && m.id === e.id))
    .filter((e) => !needle || `${e.name} ${e.id}`.toLowerCase().includes(needle))
    .sort((a, b) => Number(clientOnly(b)) - Number(clientOnly(a)) || a.name.localeCompare(b.name, undefined, { sensitivity: "base" }));
}
