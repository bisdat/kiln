//! Tauri commands for reading and refreshing the launcher live status feed (`crate::status_feed`).

use crate::status_feed::{self, StatusFeedSnapshot};
use kiln_manage::{Error, ErrorCode};
use tauri::AppHandle;

#[tauri::command]
pub fn status_feed_get() -> StatusFeedSnapshot {
    status_feed::snapshot()
}

#[tauri::command]
pub async fn status_feed_refresh(app: AppHandle) -> Result<StatusFeedSnapshot, Error> {
    tauri::async_runtime::spawn_blocking(move || status_feed::refresh_now(&app))
        .await
        .map_err(|e| Error::new(ErrorCode::Internal, format!("status feed refresh failed: {e}")))
}

#[tauri::command]
pub fn status_feed_wake() {
    status_feed::wake();
}
