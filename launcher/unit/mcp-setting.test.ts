// Settings > Advanced > AI assistants (0.2.0-dev.32.35, src-tauri/src/mcp, docs/kiln/launcher/mcp.md): ONE switch, "Let
// AI assistants manage Kiln", off by default; the access token with Rotate; the setup Claude Code and Claude Desktop
// take, copied. The rows are in the search, the mock answers as the backend does, the setup texts start the launcher
// with --mcp and hold no token.
import { expect, test } from "bun:test";
import type { AppInfo, LauncherSettings, McpStatus } from "../src/api/commands";
import { COMMANDS } from "../src/api/commands";
import { mockInvoke } from "../src/api/mock";
import { claudeCodeSetup, claudeDesktopSetup, shellWord } from "../src/pages/settings/mcpSetup";
import { GROUPS, groupsOf, type SettingsCtx } from "../src/pages/settings/model";
import { buildIndex } from "../src/pages/settings/searchIndex";
import { readFileSync } from "node:fs";
import { join } from "node:path";

const ctx = (over: Partial<SettingsCtx> = {}) => ({ info: { version: "0.2.0-dev", mock: true } as AppInfo, schema: null, values: {}, client: true,
  nexus: false, crucible: false, dist: "direct", tauri: false, festive: false, ...over }) as unknown as SettingsCtx;

test("Advanced has an AI assistants group in the desktop app (and the mock), not in a plain browser", () => {
  const g = GROUPS.find((x) => x.id === "assistants");
  expect(g?.section).toBe("advanced");
  expect(g!.title()).toBe("AI assistants");
  expect(groupsOf("advanced", ctx()).map((x) => x.id)).toContain("assistants");
  expect(groupsOf("advanced", ctx({ tauri: true, info: { version: "0.2.0" } as AppInfo })).map((x) => x.id)).toContain("assistants");
  expect(groupsOf("advanced", ctx({ info: { version: "0.2.0" } as AppInfo })).map((x) => x.id)).not.toContain("assistants");
});

test("the switch, the token and the setup are found by their words", () => {
  const rows = buildIndex(ctx()).filter((i) => i.group === "assistants");
  expect(rows.map((r) => r.id)).toEqual(["mcpEnabled", "mcpToken", "mcpConnect"]);
  const on = rows[0];
  expect(on).toMatchObject({ section: "advanced", label: "Let AI assistants manage Kiln" });
  expect(on.words).toEqual(expect.arrayContaining(["MCP", "Claude", "AI", "assistant"]));
  expect(on.more).toContain("never");
  // (0.2.0-dev.32.36) no promise of hiding: the assistant sees the launcher's data as it is; saved or sent reports still hide it
  expect(on.more).toContain("are not hidden from it");
  expect(on.more).toContain("support reports you save or send still hide them");
  expect(on.more).not.toContain("addresses hidden");
  expect(rows[1].label).toBe("Access token");
  expect(rows[1].words).toEqual(expect.arrayContaining(["Rotate"]));
  expect(rows[2].label).toBe("Connect an assistant");
  expect(rows[2].words).toEqual(expect.arrayContaining(["Claude Code", "Claude Desktop"]));
  expect(buildIndex(ctx({ info: { version: "0.2.0" } as AppInfo })).some((i) => i.group === "assistants")).toBe(false);
});

test("Advanced draws the switch from settings.mcpEnabled and the token and setup only while it listens", () => {
  const src = readFileSync(join(import.meta.dirname, "..", "src", "pages", "settings", "sections", "Advanced.tsx"), "utf8");
  expect(src).toContain("<AssistantsGroup />");
  expect(src).toContain(`<Group id="assistants" items={["mcpEnabled", "mcpToken", "mcpConnect"]}`);
  expect(src).toMatch(/<SettingRow id="mcpEnabled"[\s\S]*?<Toggle id="st-mcp" checked=\{on\}/);
  expect(src).toMatch(/\{st\?\.listening && \(/);
  expect(src).toContain("api.mcpRotate()");
  expect(src).toContain("claudeCodeSetup(st)");
  expect(src).toContain("claudeDesktopSetup(st)");
});

test("the mcp commands are in the contract list", () => {
  for (const c of ["mcp_status", "mcp_rotate", "mcp_confirm_answer"]) expect(COMMANDS as readonly string[]).toContain(c);
});

test("off by default; on listens with a token; Rotate gives a new one; off forgets it", async () => {
  const cur = await mockInvoke<LauncherSettings>("app_settings_get", {});
  expect(cur.mcpEnabled).toBe(false);
  const off = await mockInvoke<McpStatus>("mcp_status", {});
  expect(off).toMatchObject({ enabled: false, listening: false, url: null, token: null, args: ["--mcp"] });
  await expect(mockInvoke("mcp_rotate", {})).rejects.toMatchObject({ code: "unsupported" });
  const set = (mcpEnabled: boolean) => mockInvoke<LauncherSettings>("app_settings_set", { settings: { ...cur, mcpEnabled } });
  expect((await set(true)).mcpEnabled).toBe(true);
  const on = await mockInvoke<McpStatus>("mcp_status", {});
  expect(on.listening).toBe(true);
  expect(on.url).toMatch(/^http:\/\/127\.0\.0\.1:\d+\/mcp$/);
  expect(on.token!.length).toBeGreaterThanOrEqual(32);
  const rotated = await mockInvoke<McpStatus>("mcp_rotate", {});
  expect(rotated.token).not.toBe(on.token);
  expect((await set(false)).mcpEnabled).toBe(false);
  expect((await mockInvoke<McpStatus>("mcp_status", {})).token).toBeNull();
  await expect(mockInvoke("mcp_confirm_answer", { id: "x", yes: true })).rejects.toMatchObject({ code: "not_found" });
});

test("the setup starts this launcher with --mcp, quoted for the shell, and holds no token", () => {
  const win = { command: "C:\\Users\\Ana Lima\\AppData\\Local\\Kiln Launcher\\kiln-launcher.exe", args: ["--mcp"] };
  expect(claudeCodeSetup(win)).toBe(`claude mcp add --scope user kiln-launcher -- "C:\\Users\\Ana Lima\\AppData\\Local\\Kiln Launcher\\kiln-launcher.exe" --mcp`);
  const app = { command: "/home/ana/Apps/Kiln Launcher's.AppImage", args: ["--mcp"] };
  expect(claudeCodeSetup(app)).toBe(`claude mcp add --scope user kiln-launcher -- '/home/ana/Apps/Kiln Launcher'\\''s.AppImage' --mcp`);
  expect(shellWord("/usr/bin/kiln-launcher")).toBe("/usr/bin/kiln-launcher");
  expect(shellWord("/opt/$HOME/x")).toBe("'/opt/$HOME/x'");
  const desktop = JSON.parse(claudeDesktopSetup(win));
  expect(desktop).toEqual({ mcpServers: { "kiln-launcher": { command: win.command, args: ["--mcp"] } } });
  for (const text of [claudeCodeSetup(win), claudeDesktopSetup(win)]) expect(text).not.toContain("kiln-mcp-");
});
