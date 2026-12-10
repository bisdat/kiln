//! What the MCP server needs from the running launcher: its version, and the events it sends the page (the confirm popup,
//! `kiln://mod-updates` after a check). The desktop app's is [`AppHost`]; tests give their own (no Tauri app).

/// The launcher the MCP server runs in.
pub trait Host: Send + Sync + 'static {
    /// The release version (what About shows).
    fn version(&self) -> String;
    /// Sends an event to the page (as `AppHandle::emit`).
    fn emit(&self, event: &str, payload: serde_json::Value);
    /// The Tauri app, for the work that runs as a launcher task (`commands::app::spawn_task`; the change tools). None in
    /// tests.
    fn app(&self) -> Option<tauri::AppHandle> {
        None
    }
}

/// The desktop app.
pub struct AppHost(pub tauri::AppHandle);

impl Host for AppHost {
    fn version(&self) -> String {
        self.0.package_info().version.to_string()
    }
    fn emit(&self, event: &str, payload: serde_json::Value) {
        use tauri::Emitter;
        let _ = self.0.emit(event, payload);
    }
    fn app(&self) -> Option<tauri::AppHandle> {
        Some(self.0.clone())
    }
}
