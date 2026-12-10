//! The MCP server itself (rmcp's `ServerHandler`): the tool list with its annotations, and each call through
//! [`super::tools::call`]. Tools only: no prompts, no resources.

use super::tools::{self, Ctx, Kind, ToolDef};
use rmcp::model::{
    CallToolRequestParams, CallToolResponse, CallToolResult, ContentBlock, Implementation, ListToolsResult, PaginatedRequestParams,
    ServerCapabilities, ServerConfig, Tool, ToolAnnotations,
};
use rmcp::service::RequestContext;
use rmcp::{ErrorData, RoleServer, ServerHandler};
use serde_json::Value;
use std::sync::Arc;

#[derive(Clone)]
pub struct LauncherMcp {
    pub ctx: Arc<Ctx>,
    pub tools: Arc<Vec<ToolDef>>,
}

pub const INSTRUCTIONS: &str = "Tools for the player's own Kiln Launcher (Kiln: the mod framework for Enshrouded) on this PC: its games, \
    profiles, mods, logs, crash reports, support report summary, local dedicated servers, saves and mod updates: to read them and \
    to change them as the launcher's buttons do. Start with `status`. Answers carry the launcher's real data as the player's own pages \
    show it: folders and file paths, the user name, Steam ids, addresses, links and logs as they are on disk (passwords, tokens and keys \
    show as <secret>). Long jobs answer with a task id: poll `task_get`. Tools that remove or overwrite need \"confirm\": true and the player's Yes in the \
    launcher; mods and packages not built on this PC need the player's Yes there too (it may take them a moment to answer). This server \
    never launches the game, never reads account sign-ins or keys, and never reaches remote or rented servers.";

impl LauncherMcp {
    pub fn tool_list(&self) -> Vec<Tool> {
        self.tools
            .iter()
            .map(|t| {
                let schema = match &t.schema {
                    Value::Object(m) => m.clone(),
                    _ => Default::default(),
                };
                let read = t.kind == Kind::Read;
                Tool::new(t.name, t.description, Arc::new(schema)).with_title(t.title).with_annotations(
                    ToolAnnotations::with_title(t.title)
                        .read_only(read)
                        .destructive(t.kind == Kind::Destructive || tools::MAY_REMOVE.contains(&t.name))
                        .idempotent(read)
                        .open_world(t.open_world),
                )
            })
            .collect()
    }

    pub fn info(&self) -> ServerConfig {
        let version = self.ctx.host.version();
        let mut imp = Implementation::new("kiln-launcher", &version);
        imp.title = Some(format!("Kiln Launcher {version}"));
        imp.description = Some("The player's Kiln Launcher: games, mods, logs and local servers.".into());
        imp.website_url = Some("https://frostdev.io/kiln".into());
        ServerConfig::new(ServerCapabilities::builder().enable_tools().build()).with_server_info(imp).with_instructions(INSTRUCTIONS)
    }
}

impl ServerHandler for LauncherMcp {
    fn get_info(&self) -> ServerConfig {
        self.info()
    }

    async fn list_tools(&self, _request: Option<PaginatedRequestParams>, _context: RequestContext<RoleServer>) -> Result<ListToolsResult, ErrorData> {
        Ok(ListToolsResult::with_all_items(self.tool_list()))
    }

    fn get_tool(&self, name: &str) -> Option<Tool> {
        self.tool_list().into_iter().find(|t| t.name == name)
    }

    async fn call_tool(&self, request: CallToolRequestParams, context: RequestContext<RoleServer>) -> Result<CallToolResponse, ErrorData> {
        let args = request.arguments.map(Value::Object).unwrap_or(Value::Object(Default::default()));
        // rmcp runs a handler to its end on its own task and only cancels its token (the client went away, the server
        // stops): the call's questions watch it (a question whose call has ended must not wait for a Yes that does nothing)
        let ctx = Arc::new(Ctx { host: self.ctx.host.clone(), cancel: context.ct.clone() });
        match tools::call(ctx, &self.tools, &request.name, args).await {
            None => Err(ErrorData::invalid_params(format!("unknown tool: {}", request.name), None)),
            Some((text, is_error)) => {
                let content = vec![ContentBlock::text(text)];
                Ok(if is_error { CallToolResult::error(content) } else { CallToolResult::success(content) }.into())
            }
        }
    }
}
