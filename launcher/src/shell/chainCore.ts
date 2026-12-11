// The kiln-core.dll step of Runtime's load chain (0.2.0-dev.32.37). 32.36 showed the last start's boot.json version
// there ("Kiln 0.2.0-dev.32.32") beside the proxy's version read from the file now in the game ("Kiln proxy
// 0.2.0-dev.32.36"): after an update that had not been started yet the two looked like a stale core. Both now come from
// the files (InstallState.proxy.version, InstallState.coreVersion); the last start's version is said only when it differs.
import type { BootJson, InstallState } from "../api/commands";
import { t } from "../i18n";

export interface CoreStep {
  /** The step's line: the core file's version, and the last start's when that was another. */
  what: string;
  /** The proxy and the core in the game say different versions: Runtime warns and offers Repair. */
  differs: boolean;
}

/** A version without its "+build" metadata: the DLLs' markers carry none, a bundle's version (a receipt's) does. */
export function withoutBuild(v: string): string {
  const i = v.indexOf("+");
  return i < 0 ? v : v.slice(0, i);
}

export function coreStep(st: InstallState | undefined, boot: BootJson | null): CoreStep {
  const file = st?.coreVersion ?? null;
  const proxy = st?.proxy?.version ?? null;
  // kiln_manage::install::versions_differ: build metadata does not count (a dev build's receipt has it)
  const differs = !!file && !!proxy && withoutBuild(file) !== withoutBuild(proxy);
  // an older backend has no coreVersion: the last start's, as before
  if (!file) return { what: boot ? `Kiln ${boot.kiln}` : "Kiln", differs };
  if (boot && withoutBuild(boot.kiln) !== withoutBuild(file)) return { what: t("runtime.chain.coreLastStart", { version: file, last: boot.kiln }), differs };
  return { what: `Kiln ${file}`, differs };
}
