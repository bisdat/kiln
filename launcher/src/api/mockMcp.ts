// Mock answers for the mcp_* commands (browser mock mode; src/api/mock.ts registers them), as src-tauri/src/mcp answers:
// listening on a fixed port while settings.mcpEnabled is on, a token Rotate replaces, no questions waiting.
import type { LauncherSettings, McpStatus } from "./commands";

type Handler = (args: Record<string, unknown>) => unknown;
type Reject = (code: "unsupported" | "not_found", message: string) => never;

const PORT = 47613;
const TOOLS = ["status", "profiles_list", "profile_get", "mods_list", "logs_list", "logs_read", "crash_reports", "diagnose", "servers_list",
  "server_status", "server_mods", "server_backups", "saves_list", "updates_check", "task_get"];

export function mcpMockHandlers(settings: () => LauncherSettings, reject: Reject): Record<string, Handler> {
  let rotations = 0;
  const token = () => `kiln-mcp-${String(rotations).padStart(4, "0")}${"5f".repeat(30)}`;
  const status = (): McpStatus => {
    const on = settings().mcpEnabled === true;
    return {
      enabled: on, listening: on, url: on ? `http://127.0.0.1:${PORT}/mcp` : null, port: on ? PORT : null, token: on ? token() : null,
      endpointFile: "/home/player/.local/share/kiln/state/mcp-endpoint.json", command: "/home/player/Applications/Kiln Launcher.AppImage",
      args: ["--mcp"], error: null, tools: TOOLS, pending: [],
    };
  };
  return {
    mcp_status: () => status(),
    mcp_rotate: () => {
      if (settings().mcpEnabled !== true) reject("unsupported", "Turn on \"Let AI assistants manage Kiln\" first.");
      rotations += 1;
      return status();
    },
    mcp_confirm_answer: () => reject("not_found", "That question is no longer open."),
  };
}
