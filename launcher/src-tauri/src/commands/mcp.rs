//! Tauri commands: Settings > Advanced > AI assistants (0.2.0-dev.32.35; crate::mcp, docs/kiln/launcher/mcp.md). The
//! switch itself is `LauncherSettings.mcpEnabled` (app_settings_set starts or stops the server). Names and arguments:
//! docs/kiln/launcher/contracts.md section 9.

use crate::state::{blocking, dirs, read_settings};
use kiln_manage::Error;

/// The switch, whether the server listens (its URL and token), the program an MCP client starts, the questions waiting.
#[tauri::command]
pub async fn mcp_status() -> Result<crate::mcp::McpStatus, Error> {
    blocking(|| Ok(crate::mcp::status(&dirs()?, read_settings()?.mcp_enabled))).await
}

/// A new token: clients that send the old one are refused (the stdio bridge reads the new one by itself).
#[tauri::command]
pub async fn mcp_rotate() -> Result<crate::mcp::McpStatus, Error> {
    blocking(|| crate::mcp::rotate(&dirs()?)).await
}

/// The player's Yes or No to a question a destructive tool asked (`kiln://mcp-confirm`).
#[tauri::command]
pub async fn mcp_confirm_answer(id: String, yes: bool) -> Result<(), Error> {
    crate::mcp::confirm::answer(&id, yes)
}
