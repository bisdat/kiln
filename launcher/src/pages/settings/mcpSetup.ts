// Settings > Advanced > AI assistants: what "Copy for Claude Code" and "Copy for Claude Desktop" copy (src-tauri/src/mcp,
// docs/kiln/launcher/mcp.md). The assistant starts this launcher with `--mcp` (the stdio bridge), which finds the open
// launcher through its endpoint file: the setup holds no token, so a Rotate needs no new setup.
import type { McpStatus } from "../../api/commands";

/** The name an assistant lists Kiln's tools under. */
export const MCP_NAME = "kiln-launcher";

type Program = Pick<McpStatus, "command" | "args">;

/** `word` as one shell word: as it is when it needs no quotes, a Windows path in double quotes (cmd and PowerShell),
 *  anything else in single quotes (sh). */
export function shellWord(word: string): string {
  if (/^[A-Za-z0-9_./:\\=+-]+$/.test(word)) return word;
  if (/^[A-Za-z]:[\\/]/.test(word)) return `"${word}"`;
  return `'${word.replaceAll("'", `'\\''`)}'`;
}

/** The Claude Code command that adds the launcher for every project of this user. */
export const claudeCodeSetup = (p: Program) => `claude mcp add --scope user ${MCP_NAME} -- ${[p.command, ...p.args].map(shellWord).join(" ")}`;

/** The `mcpServers` entry for Claude Desktop's claude_desktop_config.json. */
export const claudeDesktopSetup = (p: Program) => JSON.stringify({ mcpServers: { [MCP_NAME]: { command: p.command, args: p.args } } }, null, 2);
