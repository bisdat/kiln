//! Remembers the launcher's desktop window size and maximized state across restarts (`<data>/state/window.json`).
//!
//! - Stores logical (DPI-independent) dimensions and `maximized: bool` atomically.
//! - Keeps the last normal (non-maximized, non-minimized, non-fullscreen) dimensions separate from maximized bounds so
//!   unmaximizing after a restart returns to the user's normal size.
//! - Ignores minimized (`0x0` / minimized flag), fullscreen, and hidden-in-tray sizes.
//! - Clamps restored dimensions to `[minWidth/minHeight, target monitor work area]` in logical pixels.
//! - Bypasses restore and persistence in Steam Deck mode or while Deck fullscreen / gamescope is active.

use crate::deck::DeckInfo;
use kiln_manage::paths::DataDirs;
use kiln_manage::Error;
use serde::{Deserialize, Serialize};
use std::path::{Path, PathBuf};
use std::sync::{Condvar, LazyLock, Mutex};
use std::time::{Duration, Instant};

pub const FORMAT: u32 = 1;
pub const DEFAULT_WIDTH: u32 = 1280;
pub const DEFAULT_HEIGHT: u32 = 800;
pub const DEFAULT_MIN_WIDTH: u32 = 1024;
pub const DEFAULT_MIN_HEIGHT: u32 = 640;

/// Rejects absurd overflow values (such as `1e30` or `u32::MAX`) so corrupt inputs fall back cleanly to defaults.
pub const MAX_LOGICAL_PX: u32 = 65_536;
/// Rejects transient OS/minimized stub sizes (such as `0x0`, `1x1`, or `160x28`) even before `minimized` flags settle.
pub const MIN_SAMPLE_LOGICAL_PX: u32 = 200;

const DEBOUNCE_DELAY: Duration = Duration::from_millis(400);

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct WindowState {
    pub format: u32,
    pub width: u32,
    pub height: u32,
    #[serde(default)]
    pub maximized: bool,
}

impl WindowState {
    pub const fn default_with(bounds: WindowBounds) -> Self {
        Self {
            format: FORMAT,
            width: bounds.default_width,
            height: bounds.default_height,
            maximized: false,
        }
    }
}

impl Default for WindowState {
    fn default() -> Self {
        Self::default_with(WindowBounds::default())
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct WindowBounds {
    pub default_width: u32,
    pub default_height: u32,
    pub min_width: u32,
    pub min_height: u32,
}

impl Default for WindowBounds {
    fn default() -> Self {
        Self {
            default_width: DEFAULT_WIDTH,
            default_height: DEFAULT_HEIGHT,
            min_width: DEFAULT_MIN_WIDTH,
            min_height: DEFAULT_MIN_HEIGHT,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq)]
pub struct MonitorWorkArea {
    pub physical_width: u32,
    pub physical_height: u32,
    pub scale_factor: f64,
}

#[derive(Debug, Clone, Copy, PartialEq)]
pub struct WindowSample {
    pub physical_width: u32,
    pub physical_height: u32,
    pub scale_factor: f64,
    pub maximized: bool,
    pub minimized: bool,
    pub fullscreen: bool,
    pub visible: bool,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct StartupPlan {
    pub width: u32,
    pub height: u32,
    pub min_width: u32,
    pub min_height: u32,
    pub maximized: bool,
    pub center: bool,
    pub prevent_overflow: bool,
    pub initial_state: WindowState,
    pub deck_mode: bool,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum LoadOutcome {
    Missing,
    Valid(WindowState),
    Invalid,
}

/// `<data>/state/window.json`
pub fn state_path(d: &DataDirs) -> PathBuf {
    d.root.join("state").join("window.json")
}

fn sanitize_dim(v: f64) -> Option<u32> {
    if !v.is_finite() || v <= 0.0 {
        return None;
    }
    let rounded = v.round();
    if !rounded.is_finite() || rounded < 1.0 || rounded > f64::from(MAX_LOGICAL_PX) {
        return None;
    }
    Some(rounded as u32)
}

pub fn bounds_from_config(cfg: &tauri::utils::config::WindowConfig) -> WindowBounds {
    WindowBounds {
        default_width: sanitize_dim(cfg.width).unwrap_or(DEFAULT_WIDTH),
        default_height: sanitize_dim(cfg.height).unwrap_or(DEFAULT_HEIGHT),
        min_width: cfg.min_width.and_then(sanitize_dim).unwrap_or(DEFAULT_MIN_WIDTH),
        min_height: cfg.min_height.and_then(sanitize_dim).unwrap_or(DEFAULT_MIN_HEIGHT),
    }
}

pub fn sanitize_logical_size(width: f64, height: f64) -> Option<(u32, u32)> {
    Some((sanitize_dim(width)?, sanitize_dim(height)?))
}

pub fn physical_to_logical(physical_width: u32, physical_height: u32, scale_factor: f64) -> Option<(u32, u32)> {
    if !scale_factor.is_finite() || scale_factor <= 0.0 || physical_width == 0 || physical_height == 0 {
        return None;
    }
    sanitize_logical_size(
        f64::from(physical_width) / scale_factor,
        f64::from(physical_height) / scale_factor,
    )
}

impl MonitorWorkArea {
    pub fn logical_size(&self) -> Option<(u32, u32)> {
        if !self.scale_factor.is_finite()
            || self.scale_factor <= 0.0
            || self.physical_width == 0
            || self.physical_height == 0
        {
            return None;
        }
        let w = (f64::from(self.physical_width) / self.scale_factor).floor();
        let h = (f64::from(self.physical_height) / self.scale_factor).floor();
        if !w.is_finite() || !h.is_finite() || w < 1.0 || h < 1.0 {
            return None;
        }
        Some((
            w.min(f64::from(MAX_LOGICAL_PX)) as u32,
            h.min(f64::from(MAX_LOGICAL_PX)) as u32,
        ))
    }
}

pub fn parse_window_json(bytes: &[u8]) -> Option<WindowState> {
    let bytes = bytes.strip_prefix(b"\xef\xbb\xbf").unwrap_or(bytes);
    let serde_json::Value::Object(obj) = serde_json::from_slice(bytes).ok()? else {
        return None;
    };
    if let Some(fmt) = obj.get("format")
        && fmt.as_u64() != Some(u64::from(FORMAT))
    {
        return None;
    }
    let width = obj.get("width").and_then(|v| v.as_f64())?;
    let height = obj.get("height").and_then(|v| v.as_f64())?;
    let (width, height) = sanitize_logical_size(width, height)?;
    let maximized = match obj.get("maximized") {
        None | Some(serde_json::Value::Null) => false,
        Some(serde_json::Value::Bool(b)) => *b,
        Some(_) => return None,
    };
    Some(WindowState {
        format: FORMAT,
        width,
        height,
        maximized,
    })
}

pub fn read_window_state(path: &Path) -> LoadOutcome {
    match std::fs::read(path) {
        Ok(bytes) => match parse_window_json(&bytes) {
            Some(state) => LoadOutcome::Valid(state),
            None => LoadOutcome::Invalid,
        },
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => LoadOutcome::Missing,
        Err(_) => LoadOutcome::Invalid,
    }
}

pub fn write_window_state(path: &Path, state: WindowState) -> Result<(), Error> {
    let mut text = serde_json::to_string_pretty(&state)?;
    text.push('\n');
    kiln_manage::util::write_atomic_exclusive(path, text.as_bytes())
}

pub fn clamp_to_bounds(
    width: u32,
    height: u32,
    bounds: WindowBounds,
    work_area: Option<MonitorWorkArea>,
) -> (u32, u32, u32, u32) {
    if let Some((max_w, max_h)) = work_area.and_then(|m| m.logical_size()) {
        // When the target monitor's logical work area is smaller than minWidth/minHeight (e.g. high DPI on 1080p),
        // lower the effective minimum to the work area so tao/Tauri does not push the window off-screen.
        let eff_min_w = bounds.min_width.min(max_w);
        let eff_min_h = bounds.min_height.min(max_h);
        (
            width.clamp(eff_min_w, max_w),
            height.clamp(eff_min_h, max_h),
            eff_min_w,
            eff_min_h,
        )
    } else {
        (
            width.max(bounds.min_width),
            height.max(bounds.min_height),
            bounds.min_width,
            bounds.min_height,
        )
    }
}

/// Precedence matches `launcher/src/deck/mode.tsx` `chooseUi`: CLI/env forced > `settings.json` `uiMode` > detected.
pub fn is_deck_startup(deck: &DeckInfo, ui_mode: Option<&str>) -> bool {
    match deck.forced.as_deref() {
        Some("deck") => return true,
        Some("desktop") => return false,
        _ => {}
    }
    match ui_mode {
        Some("deck") => return true,
        Some("desktop") => return false,
        _ => {}
    }
    deck.detected
}

pub fn plan_startup_window(
    loaded: Option<WindowState>,
    bounds: WindowBounds,
    work_area: Option<MonitorWorkArea>,
    deck: &DeckInfo,
    ui_mode: Option<&str>,
) -> StartupPlan {
    let deck_mode = is_deck_startup(deck, ui_mode);
    if deck_mode {
        return StartupPlan {
            width: bounds.default_width,
            height: bounds.default_height,
            min_width: bounds.min_width,
            min_height: bounds.min_height,
            maximized: false,
            center: false,
            prevent_overflow: false,
            initial_state: loaded.unwrap_or_else(|| WindowState::default_with(bounds)),
            deck_mode: true,
        };
    }
    let raw = loaded.unwrap_or_else(|| WindowState::default_with(bounds));
    let (width, height, min_width, min_height) = clamp_to_bounds(raw.width, raw.height, bounds, work_area);
    let has_work_area = work_area.and_then(|m| m.logical_size()).is_some();
    StartupPlan {
        width,
        height,
        min_width,
        min_height,
        maximized: raw.maximized,
        center: has_work_area,
        prevent_overflow: has_work_area,
        initial_state: WindowState {
            format: FORMAT,
            width,
            height,
            maximized: raw.maximized,
        },
        deck_mode: false,
    }
}

pub fn apply_sample(current: WindowState, sample: WindowSample) -> Option<WindowState> {
    if !sample.visible || sample.minimized || sample.fullscreen {
        return None;
    }
    if sample.maximized {
        if current.maximized {
            return None;
        }
        return Some(WindowState {
            format: FORMAT,
            width: current.width,
            height: current.height,
            maximized: true,
        });
    }
    let (w, h) = physical_to_logical(sample.physical_width, sample.physical_height, sample.scale_factor)?;
    if w < MIN_SAMPLE_LOGICAL_PX || h < MIN_SAMPLE_LOGICAL_PX {
        return None;
    }
    let next = WindowState {
        format: FORMAT,
        width: w,
        height: h,
        maximized: false,
    };
    (next != current).then_some(next)
}

// ---------------------------------------------------------------- runtime tracker & Tauri hooks

struct Tracker {
    enabled: bool,
    deck_fullscreen: bool,
    current: WindowState,
    persisted: Option<WindowState>,
    dirty: bool,
    pending_deadline: Option<Instant>,
    worker_spawned: bool,
    worker_gen: u64,
    save_requested: bool,
    exiting: bool,
}

struct TrackerHandle {
    state: Mutex<Tracker>,
    cvar: Condvar,
}

static TRACKER: LazyLock<TrackerHandle> = LazyLock::new(|| TrackerHandle {
    state: Mutex::new(Tracker {
        enabled: false,
        deck_fullscreen: false,
        current: WindowState::default(),
        persisted: None,
        dirty: false,
        pending_deadline: None,
        worker_spawned: false,
        worker_gen: 0,
        save_requested: false,
        exiting: false,
    }),
    cvar: Condvar::new(),
});

static WRITE_LOCK: Mutex<()> = Mutex::new(());

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct UiModeSetting {
    #[serde(default)]
    ui_mode: Option<String>,
}

fn read_startup_ui_mode(dirs: Option<&DataDirs>) -> Option<String> {
    let d = dirs?;
    let setting = kiln_manage::util::read_json::<UiModeSetting>(&d.settings()).ok().flatten()?;
    setting.ui_mode.filter(|m| m == "deck" || m == "desktop")
}

fn monitor_work_area_of(m: &tauri::Monitor) -> MonitorWorkArea {
    let work = m.work_area().size;
    let size = if work.width > 0 && work.height > 0 { work } else { *m.size() };
    MonitorWorkArea {
        physical_width: size.width,
        physical_height: size.height,
        scale_factor: m.scale_factor(),
    }
}

fn target_monitor_work_area<R: tauri::Runtime>(app: &tauri::App<R>) -> Option<MonitorWorkArea> {
    let m = app
        .primary_monitor()
        .ok()
        .flatten()
        .or_else(|| app.available_monitors().ok().and_then(|mut v| v.drain(..).next()))?;
    Some(monitor_work_area_of(&m))
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct PostBuildClamp {
    min_size: Option<(u32, u32)>,
    size: Option<(u32, u32)>,
    center: bool,
}

fn plan_post_build_clamp(plan: &StartupPlan, bounds: WindowBounds, post_area: MonitorWorkArea) -> Option<PostBuildClamp> {
    post_area.logical_size()?;
    let (cw, ch, mw, mh) = clamp_to_bounds(plan.width, plan.height, bounds, Some(post_area));
    let min_size = (mw != plan.min_width || mh != plan.min_height).then_some((mw, mh));
    let size = (!plan.maximized && (cw != plan.width || ch != plan.height)).then_some((cw, ch));
    let center = !plan.maximized;
    (min_size.is_some() || size.is_some() || center).then_some(PostBuildClamp { min_size, size, center })
}

/// Creates the `"main"` window in Tauri's `setup` hook with restored, bounds-clamped geometry before first paint.
pub fn create_main_window<R: tauri::Runtime>(app: &mut tauri::App<R>) -> tauri::Result<()> {
    let base = app
        .config()
        .app
        .windows
        .iter()
        .find(|w| w.label == "main")
        .or_else(|| app.config().app.windows.first())
        .cloned()
        .ok_or_else(|| tauri::Error::AssetNotFound("main window config missing".into()))?;
    let bounds = bounds_from_config(&base);
    let dirs = crate::folder::found_dirs();
    let ui_mode = read_startup_ui_mode(dirs.as_ref());
    let outcome = dirs
        .as_ref()
        .map(|d| read_window_state(&state_path(d)))
        .unwrap_or(LoadOutcome::Missing);
    let loaded = match outcome {
        LoadOutcome::Valid(s) => Some(s),
        LoadOutcome::Missing | LoadOutcome::Invalid => None,
    };
    let work_area = target_monitor_work_area(app);
    let deck = crate::deck::detect::current();
    let plan = plan_startup_window(loaded, bounds, work_area, &deck, ui_mode.as_deref());

    {
        let mut t = TRACKER.state.lock().unwrap_or_else(|e| e.into_inner());
        t.enabled = !plan.deck_mode && !deck.gamescope;
        t.deck_fullscreen = false;
        t.current = plan.initial_state;
        t.persisted = match outcome {
            LoadOutcome::Valid(s) => Some(s),
            LoadOutcome::Missing => Some(WindowState::default_with(bounds)),
            LoadOutcome::Invalid => None,
        };
        t.dirty = outcome == LoadOutcome::Invalid && t.enabled;
        t.pending_deadline = None;
        t.save_requested = false;
        t.exiting = false;
    }

    let mut cfg = base;
    cfg.create = true;
    cfg.width = f64::from(plan.width);
    cfg.height = f64::from(plan.height);
    cfg.min_width = Some(f64::from(plan.min_width));
    cfg.min_height = Some(f64::from(plan.min_height));
    cfg.maximized = plan.maximized;
    cfg.center = plan.center;
    if plan.prevent_overflow {
        cfg.prevent_overflow = Some(tauri::utils::config::PreventOverflowConfig::Enable(true));
    }

    let w = tauri::WebviewWindowBuilder::from_config(app.handle(), &cfg)?.build()?;
    if !plan.deck_mode
        && work_area.is_none()
        && let Ok(Some(m)) = w.current_monitor()
    {
        let post_area = monitor_work_area_of(&m);
        if let Some(adjust) = plan_post_build_clamp(&plan, bounds, post_area) {
            if let Some((mw, mh)) = adjust.min_size {
                let _ = w.set_min_size(Some(tauri::LogicalSize::new(f64::from(mw), f64::from(mh))));
            }
            if let Some((cw, ch)) = adjust.size {
                let _ = w.set_size(tauri::LogicalSize::new(f64::from(cw), f64::from(ch)));
                let mut t = TRACKER.state.lock().unwrap_or_else(|e| e.into_inner());
                t.current.width = cw;
                t.current.height = ch;
            }
            if adjust.center {
                let _ = w.center();
            }
        }
    }
    Ok(())
}

fn build_sample<E>(
    size: Result<tauri::PhysicalSize<u32>, E>,
    scale: Result<f64, E>,
    maximized: Result<bool, E>,
    minimized: Result<bool, E>,
    fullscreen: Result<bool, E>,
    visible: Result<bool, E>,
) -> Option<WindowSample> {
    let size = size.ok()?;
    Some(WindowSample {
        physical_width: size.width,
        physical_height: size.height,
        scale_factor: scale.ok()?,
        maximized: maximized.ok()?,
        minimized: minimized.ok()?,
        fullscreen: fullscreen.ok()?,
        visible: visible.ok()?,
    })
}

fn read_sample<R: tauri::Runtime>(window: &tauri::Window<R>) -> Option<WindowSample> {
    build_sample(
        window.inner_size(),
        window.scale_factor(),
        window.is_maximized(),
        window.is_minimized(),
        window.is_fullscreen(),
        window.is_visible(),
    )
}

fn sample_window<R: tauri::Runtime>(window: &tauri::Window<R>) -> bool {
    let Some(sample) = read_sample(window) else {
        return false;
    };
    let mut t = TRACKER.state.lock().unwrap_or_else(|e| e.into_inner());
    if !t.enabled || t.deck_fullscreen || t.exiting {
        return false;
    }
    if let Some(next) = apply_sample(t.current, sample) {
        t.current = next;
        t.dirty = t.persisted != Some(next);
        return t.dirty;
    }
    false
}

fn flush_sync() {
    let _write_guard = WRITE_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let to_write = {
        let t = TRACKER.state.lock().unwrap_or_else(|e| e.into_inner());
        if !t.enabled || !t.dirty {
            return;
        }
        t.current
    };
    let _writing = crate::state::writing();
    let Ok(dirs) = crate::state::dirs() else { return };
    let path = state_path(&dirs);
    if let Err(e) = write_window_state(&path, to_write) {
        crate::commands::app::launcher_log("window", &format!("could not save window state: {}", e.message));
        return;
    }
    let mut t = TRACKER.state.lock().unwrap_or_else(|e| e.into_inner());
    t.persisted = Some(to_write);
    if t.current == to_write {
        t.dirty = false;
    }
}

fn schedule_debounce<R: tauri::Runtime>(app: &tauri::AppHandle<R>) {
    let spawn = {
        let mut t = TRACKER.state.lock().unwrap_or_else(|e| e.into_inner());
        if !t.enabled || t.deck_fullscreen || t.exiting {
            return;
        }
        t.pending_deadline = Some(Instant::now() + DEBOUNCE_DELAY);
        if t.worker_spawned {
            None
        } else {
            t.worker_spawned = true;
            t.worker_gen = t.worker_gen.wrapping_add(1);
            Some(t.worker_gen)
        }
    };
    if let Some(gen_id) = spawn {
        let app = app.clone();
        if std::thread::Builder::new()
            .name("kiln-window-save".into())
            .spawn(move || worker_loop(app, gen_id))
            .is_err()
        {
            let mut t = TRACKER.state.lock().unwrap_or_else(|e| e.into_inner());
            if t.worker_gen == gen_id {
                t.worker_spawned = false;
            }
        }
    }
    TRACKER.cvar.notify_all();
}

struct WorkerReset(u64);

impl Drop for WorkerReset {
    fn drop(&mut self) {
        let mut t = TRACKER.state.lock().unwrap_or_else(|e| e.into_inner());
        if t.worker_gen == self.0 {
            t.worker_spawned = false;
        }
    }
}

fn worker_loop<R: tauri::Runtime>(app: tauri::AppHandle<R>, gen_id: u64) {
    use tauri::Manager;
    let _reset = WorkerReset(gen_id);
    loop {
        enum Action {
            Sample,
            Flush,
            Exit,
        }
        let action = {
            let mut t = TRACKER.state.lock().unwrap_or_else(|e| e.into_inner());
            loop {
                if t.exiting {
                    if t.worker_gen == gen_id {
                        t.worker_spawned = false;
                    }
                    break Action::Exit;
                }
                if t.save_requested {
                    t.save_requested = false;
                    break Action::Flush;
                }
                if let Some(deadline) = t.pending_deadline {
                    let now = Instant::now();
                    if now >= deadline {
                        t.pending_deadline = None;
                        break Action::Sample;
                    }
                    let (g, _) = TRACKER
                        .cvar
                        .wait_timeout(t, deadline - now)
                        .unwrap_or_else(|e| e.into_inner());
                    t = g;
                } else {
                    t = TRACKER.cvar.wait(t).unwrap_or_else(|e| e.into_inner());
                }
            }
        };
        match action {
            Action::Exit => return,
            Action::Flush => flush_sync(),
            Action::Sample => {
                let a = app.clone();
                let _ = app.run_on_main_thread(move || {
                    if let Some(w) = a.get_webview_window("main")
                        && sample_window(&w.as_ref().window())
                    {
                        let mut t = TRACKER.state.lock().unwrap_or_else(|e| e.into_inner());
                        if !t.exiting {
                            t.save_requested = true;
                        }
                        drop(t);
                        TRACKER.cvar.notify_all();
                    }
                });
            }
        }
    }
}

pub fn on_window_event<R: tauri::Runtime>(window: &tauri::Window<R>, event: &tauri::WindowEvent) {
    if window.label() != "main" {
        return;
    }
    match event {
        tauri::WindowEvent::Resized(_) | tauri::WindowEvent::ScaleFactorChanged { .. } => {
            use tauri::Manager;
            schedule_debounce(window.app_handle());
        }
        tauri::WindowEvent::CloseRequested { .. } => {
            {
                let mut t = TRACKER.state.lock().unwrap_or_else(|e| e.into_inner());
                t.pending_deadline = None;
                t.save_requested = false;
            }
            sample_window(window);
            flush_sync();
        }
        _ => {}
    }
}

pub fn on_exit_requested<R: tauri::Runtime>(app: &tauri::AppHandle<R>) {
    use tauri::Manager;
    {
        let mut t = TRACKER.state.lock().unwrap_or_else(|e| e.into_inner());
        t.pending_deadline = None;
        t.save_requested = false;
    }
    if let Some(w) = app.get_webview_window("main") {
        sample_window(&w.as_ref().window());
    }
    flush_sync();
}

pub fn on_exit() {
    {
        let mut t = TRACKER.state.lock().unwrap_or_else(|e| e.into_inner());
        t.exiting = true;
        t.pending_deadline = None;
        t.save_requested = false;
    }
    TRACKER.cvar.notify_all();
    flush_sync();
}

/// Captures any pending non-fullscreen desktop resize before Deck mode enters fullscreen.
pub fn before_deck_fullscreen<R: tauri::Runtime>(window: &tauri::Window<R>) {
    {
        let mut t = TRACKER.state.lock().unwrap_or_else(|e| e.into_inner());
        t.pending_deadline = None;
        t.save_requested = false;
    }
    sample_window(window);
    flush_sync();
    set_deck_fullscreen(true);
}

pub fn set_deck_fullscreen(on: bool) {
    let mut t = TRACKER.state.lock().unwrap_or_else(|e| e.into_inner());
    t.deck_fullscreen = on;
    if on {
        t.pending_deadline = None;
        t.save_requested = false;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    struct Tmp(PathBuf);
    impl Tmp {
        fn new(tag: &str) -> Self {
            let p = std::env::temp_dir().join(format!(
                "kiln-window-test-{tag}-{}-{:?}",
                std::process::id(),
                std::thread::current().id()
            ));
            let _ = std::fs::remove_dir_all(&p);
            std::fs::create_dir_all(&p).unwrap();
            Self(p)
        }
    }
    impl Drop for Tmp {
        fn drop(&mut self) {
            let _ = std::fs::remove_dir_all(&self.0);
        }
    }

    fn desktop_info() -> DeckInfo {
        DeckInfo::default()
    }

    fn deck_detected() -> DeckInfo {
        DeckInfo {
            detected: true,
            signals: vec!["SteamDeck=1".into()],
            gamescope: false,
            device: Some("galileo".into()),
            forced: None,
        }
    }

    fn sample_normal(w: u32, h: u32, scale: f64) -> WindowSample {
        WindowSample {
            physical_width: w,
            physical_height: h,
            scale_factor: scale,
            maximized: false,
            minimized: false,
            fullscreen: false,
            visible: true,
        }
    }

    #[test]
    fn normal_resize_and_reload_round_trips() {
        let t = Tmp::new("round-trip");
        let dirs = DataDirs::at(t.0.join("data"));
        let path = state_path(&dirs);
        assert_eq!(read_window_state(&path), LoadOutcome::Missing);

        let initial = WindowState::default();
        let resized = apply_sample(initial, sample_normal(1440, 900, 1.0)).expect("normal resize updates state");
        assert_eq!(
            resized,
            WindowState { format: FORMAT, width: 1440, height: 900, maximized: false }
        );

        write_window_state(&path, resized).unwrap();
        assert_eq!(read_window_state(&path), LoadOutcome::Valid(resized));

        // Atomic write leaves no stray temporary files behind.
        let names: Vec<String> = std::fs::read_dir(path.parent().unwrap())
            .unwrap()
            .flatten()
            .map(|e| e.file_name().to_string_lossy().into_owned())
            .collect();
        assert_eq!(names, ["window.json"]);

        let plan = plan_startup_window(
            Some(resized),
            WindowBounds::default(),
            Some(MonitorWorkArea { physical_width: 1920, physical_height: 1040, scale_factor: 1.0 }),
            &desktop_info(),
            None,
        );
        assert_eq!(plan.width, 1440);
        assert_eq!(plan.height, 900);
        assert!(!plan.maximized);
        assert!(plan.center);
        assert!(plan.prevent_overflow);
        assert!(!plan.deck_mode);
    }

    #[test]
    fn maximize_preserves_unmaximized_size_and_unmaximize_updates_it() {
        let normal = WindowState { format: FORMAT, width: 1360, height: 840, maximized: false };
        let maxed = apply_sample(
            normal,
            WindowSample {
                physical_width: 1920,
                physical_height: 1040,
                scale_factor: 1.0,
                maximized: true,
                minimized: false,
                fullscreen: false,
                visible: true,
            },
        )
        .expect("maximizing updates maximized flag");
        assert_eq!(
            maxed,
            WindowState { format: FORMAT, width: 1360, height: 840, maximized: true },
            "maximized work-area dimensions must never overwrite the saved normal size"
        );

        // Further resize reports while still maximized are no-ops.
        assert_eq!(
            apply_sample(
                maxed,
                WindowSample {
                    physical_width: 2560,
                    physical_height: 1400,
                    scale_factor: 1.0,
                    maximized: true,
                    minimized: false,
                    fullscreen: false,
                    visible: true,
                },
            ),
            None
        );

        // Startup plan while maximized applies saved normal size AND maximized=true so unmaximizing restores 1360x840.
        let plan = plan_startup_window(
            Some(maxed),
            WindowBounds::default(),
            Some(MonitorWorkArea { physical_width: 1920, physical_height: 1040, scale_factor: 1.0 }),
            &desktop_info(),
            None,
        );
        assert_eq!((plan.width, plan.height, plan.maximized), (1360, 840, true));

        // Unmaximizing to a new normal size updates width, height, and maximized=false.
        let unmaxed = apply_sample(maxed, sample_normal(1500, 920, 1.0)).expect("unmaximize updates normal size");
        assert_eq!(
            unmaxed,
            WindowState { format: FORMAT, width: 1500, height: 920, maximized: false }
        );
    }

    #[test]
    fn minimize_zero_fullscreen_and_hidden_samples_are_ignored() {
        let base_maxed = WindowState { format: FORMAT, width: 1400, height: 880, maximized: true };
        // Windows tao reports 0x0 and clears WindowFlags::MAXIMIZED during minimize: minimized=true must preserve everything.
        for sample in [
            WindowSample { physical_width: 0, physical_height: 0, scale_factor: 1.0, maximized: false, minimized: true, fullscreen: false, visible: true },
            WindowSample { physical_width: 160, physical_height: 28, scale_factor: 1.0, maximized: false, minimized: true, fullscreen: false, visible: true },
            WindowSample { physical_width: 1280, physical_height: 800, scale_factor: 1.0, maximized: false, minimized: true, fullscreen: false, visible: true },
            WindowSample { physical_width: 0, physical_height: 0, scale_factor: 1.0, maximized: false, minimized: false, fullscreen: false, visible: true },
            WindowSample { physical_width: 120, physical_height: 90, scale_factor: 1.0, maximized: false, minimized: false, fullscreen: false, visible: true },
            WindowSample { physical_width: 1920, physical_height: 1080, scale_factor: 1.0, maximized: false, minimized: false, fullscreen: true, visible: true },
            WindowSample { physical_width: 1024, physical_height: 640, scale_factor: 1.0, maximized: false, minimized: false, fullscreen: false, visible: false },
            WindowSample { physical_width: 1280, physical_height: 800, scale_factor: f64::NAN, maximized: false, minimized: false, fullscreen: false, visible: true },
            WindowSample { physical_width: 1280, physical_height: 800, scale_factor: 0.0, maximized: false, minimized: false, fullscreen: false, visible: true },
        ] {
            assert_eq!(apply_sample(base_maxed, sample), None, "ignored {sample:?}");
        }
        // Sanity check that a normal visible unminimized sample against the same base DOES update.
        assert_eq!(
            apply_sample(base_maxed, sample_normal(1400, 880, 1.0)),
            Some(WindowState { format: FORMAT, width: 1400, height: 880, maximized: false })
        );
    }

    #[test]
    fn min_size_clamp_enforces_tauri_minimums() {
        let bounds = WindowBounds::default();
        let monitor = Some(MonitorWorkArea { physical_width: 1920, physical_height: 1040, scale_factor: 1.0 });
        let (w, h, mw, mh) = clamp_to_bounds(500, 300, bounds, monitor);
        assert_eq!((w, h, mw, mh), (1024, 640, 1024, 640));

        // Without monitor info, still enforces minimum bounds.
        let (w, h, mw, mh) = clamp_to_bounds(100, 100, bounds, None);
        assert_eq!((w, h, mw, mh), (1024, 640, 1024, 640));
    }

    #[test]
    fn monitor_work_area_clamp_respects_hidpi_scale_factors() {
        let bounds = WindowBounds::default();

        // 1.5x HiDPI: 2560x1440 physical work area -> 1706x960 logical.
        let hi_15 = MonitorWorkArea { physical_width: 2560, physical_height: 1440, scale_factor: 1.5 };
        assert_eq!(hi_15.logical_size(), Some((1706, 960)));
        let (w, h, mw, mh) = clamp_to_bounds(2200, 1300, bounds, Some(hi_15));
        assert_eq!((w, h, mw, mh), (1706, 960, 1024, 640));

        // Sampling physical pixels at 1.5x converts back to exact logical pixels.
        assert_eq!(physical_to_logical(2160, 1350, 1.5), Some((1440, 900)));
        // 1.25x rounding avoids 1px shrink drift (1281 * 1.25 = 1601.25 -> 1601).
        assert_eq!(physical_to_logical(1601, 1001, 1.25), Some((1281, 801)));

        // 2.0x HiDPI on 1920x1040 work area -> 960x520 logical (smaller than minWidth 1024x640).
        // Must clamp both restored size and effective min constraints so window never overflows screen.
        let hi_20_small = MonitorWorkArea { physical_width: 1920, physical_height: 1040, scale_factor: 2.0 };
        assert_eq!(hi_20_small.logical_size(), Some((960, 520)));
        let (w, h, mw, mh) = clamp_to_bounds(1280, 800, bounds, Some(hi_20_small));
        assert_eq!((w, h, mw, mh), (960, 520, 960, 520));

        // Zero or invalid monitor dimensions fall back cleanly without crashing or clamping to 0.
        let zero_mon = MonitorWorkArea { physical_width: 0, physical_height: 0, scale_factor: 1.0 };
        assert_eq!(zero_mon.logical_size(), None);
        let plan = plan_startup_window(
            Some(WindowState { format: FORMAT, width: 1500, height: 950, maximized: false }),
            bounds,
            Some(zero_mon),
            &desktop_info(),
            None,
        );
        assert_eq!((plan.width, plan.height), (1500, 950));
        assert!(!plan.prevent_overflow);
        assert!(!plan.center);
    }

    #[test]
    fn corrupt_zero_negative_nan_and_newer_format_fall_back_to_defaults() {
        assert_eq!(sanitize_logical_size(0.0, 800.0), None);
        assert_eq!(sanitize_logical_size(-1280.0, 800.0), None);
        assert_eq!(sanitize_logical_size(f64::NAN, 800.0), None);
        assert_eq!(sanitize_logical_size(1280.0, f64::INFINITY), None);
        assert_eq!(sanitize_logical_size(1280.0, f64::NEG_INFINITY), None);
        assert_eq!(sanitize_logical_size(1e30, 800.0), None);
        assert_eq!(sanitize_logical_size(0.4, 800.0), None);
        assert_eq!(sanitize_logical_size(1440.4, 900.6), Some((1440, 901)));

        for bad in [
            b"".as_slice(),
            b"not json",
            b"[]",
            b"{}",
            br#"{"format": 2, "width": 1440, "height": 900}"#,
            br#"{"format": 0, "width": 1440, "height": 900}"#,
            br#"{"format": "1", "width": 1440, "height": 900}"#,
            br#"{"format": 1, "width": 0, "height": 800}"#,
            br#"{"format": 1, "width": 1280, "height": -10}"#,
            br#"{"format": 1, "width": 1e30, "height": 800}"#,
            br#"{"format": 1, "width": "1280", "height": 800}"#,
            br#"{"format": 1, "width": 1280, "height": 800, "maximized": "yes"}"#,
        ] {
            assert_eq!(parse_window_json(bad), None, "expected fallback for {:?}", String::from_utf8_lossy(bad));
        }

        // UTF-8 BOM, missing optional maximized, and unknown fields are accepted per contracts.md section 1.
        let valid_bom = b"\xef\xbb\xbf{\"format\":1,\"width\":1440,\"height\":900,\"extra\":true}";
        assert_eq!(
            parse_window_json(valid_bom),
            Some(WindowState { format: 1, width: 1440, height: 900, maximized: false })
        );

        let t = Tmp::new("corrupt-file");
        let path = t.0.join("window.json");
        std::fs::write(&path, b"{corrupt").unwrap();
        assert_eq!(read_window_state(&path), LoadOutcome::Invalid);

        // Unreadable (e.g. a directory at the file path) falls back gracefully.
        let dir_path = t.0.join("dir-as-file");
        std::fs::create_dir_all(&dir_path).unwrap();
        assert_eq!(read_window_state(&dir_path), LoadOutcome::Invalid);

        let plan = plan_startup_window(
            None,
            WindowBounds::default(),
            Some(MonitorWorkArea { physical_width: 1920, physical_height: 1040, scale_factor: 1.0 }),
            &desktop_info(),
            None,
        );
        assert_eq!((plan.width, plan.height, plan.maximized), (1280, 800, false));
    }

    #[test]
    fn deck_mode_bypasses_restore_and_respects_precedence() {
        let saved = Some(WindowState { format: FORMAT, width: 1600, height: 1000, maximized: true });
        let monitor = Some(MonitorWorkArea { physical_width: 1920, physical_height: 1080, scale_factor: 1.0 });

        // Detected Deck bypasses desktop restore.
        assert!(is_deck_startup(&deck_detected(), None));
        let plan = plan_startup_window(saved, WindowBounds::default(), monitor, &deck_detected(), None);
        assert!(plan.deck_mode);
        assert_eq!((plan.width, plan.height, plan.maximized), (1280, 800, false));
        assert!(!plan.center);
        assert!(!plan.prevent_overflow);

        // uiMode="deck" on non-Deck hardware enters Deck mode.
        assert!(is_deck_startup(&desktop_info(), Some("deck")));
        let plan = plan_startup_window(saved, WindowBounds::default(), monitor, &desktop_info(), Some("deck"));
        assert!(plan.deck_mode);
        assert_eq!((plan.width, plan.height, plan.maximized), (1280, 800, false));

        // --desktop overrides both detection and uiMode="deck".
        let forced_desktop = DeckInfo { forced: Some("desktop".into()), ..deck_detected() };
        assert!(!is_deck_startup(&forced_desktop, Some("deck")));
        let plan = plan_startup_window(saved, WindowBounds::default(), monitor, &forced_desktop, Some("deck"));
        assert!(!plan.deck_mode);
        assert_eq!((plan.width, plan.height, plan.maximized), (1600, 1000, true));

        // --deck overrides uiMode="desktop".
        let forced_deck = DeckInfo { forced: Some("deck".into()), ..desktop_info() };
        assert!(is_deck_startup(&forced_deck, Some("desktop")));
    }

    #[test]
    fn data_folder_and_move_preserve_window_state() {
        use kiln_manage::data_folder::{self as df, Facts};
        use kiln_manage::data_folder_move::{self as dfm, MoveOptions};
        use kiln_manage::paths::DataEnv;
        use kiln_manage::task::NoProgress;

        let t = Tmp::new("data-folder-move");
        let root = t.0.join("default-data");
        std::fs::create_dir_all(root.join("installs")).unwrap();
        std::fs::write(root.join("installs/demo.json"), b"{}\n").unwrap();
        let dirs = DataDirs::at(&root);
        let saved = WindowState { format: FORMAT, width: 1520, height: 910, maximized: true };
        write_window_state(&state_path(&dirs), saved).unwrap();

        let env = DataEnv {
            windows: cfg!(windows),
            local_app_data: Some(t.0.join("lad").into()),
            xdg_data_home: Some(t.0.join("xdg").into()),
            home: Some(t.0.join("home").into()),
            user_profile: Some(t.0.join("home").into()),
            xdg_state_home: Some(t.0.join("state").into()),
            app_data: Some(t.0.join("roaming").into()),
            xdg_config_home: Some(t.0.join("config").into()),
            kiln_data_dir: None,
        };
        let inv = df::inventory(&root, &env).unwrap();
        assert!(inv.unknown.is_empty(), "state/window.json must not be unknown: {:?}", inv.unknown);
        assert!(inv.known.iter().any(|e| e.name == "state"), "state must be known: {:?}", inv.known);

        // Move from a non-default root (or any Linux root) carries state/window.json cleanly to the destination.
        let mut move_env = env;
        if cfg!(windows) {
            move_env.local_app_data = Some(t.0.join("default-meta-parent").into());
        } else {
            move_env.xdg_data_home = Some(t.0.join("default-meta-parent").into());
        }
        let default_root = move_env.default_root().unwrap();
        std::fs::create_dir_all(&default_root).unwrap();
        let moved_src = t.0.join("custom-data");
        std::fs::create_dir_all(moved_src.join("installs")).unwrap();
        std::fs::write(moved_src.join("installs/demo.json"), b"{}\n").unwrap();
        write_window_state(&state_path(&DataDirs::at(&moved_src)), saved).unwrap();
        df::write_pointer(&default_root, &moved_src).unwrap();

        let located = move_env.locate().unwrap();
        let dest = t.0.join("moved-dest");
        let res = dfm::move_to(&located, &move_env, &dest, &Facts::all_clear(), None, &MoveOptions::default(), &mut NoProgress).unwrap();
        assert!(res.stayed.is_empty(), "window.json must not stay behind as unknown: {:?}", res.stayed);
        assert!(res.cleanup.as_ref().is_some_and(|c| c.done), "cleanup should finish: {:?}", res.cleanup);
        assert_eq!(read_window_state(&state_path(&DataDirs::at(&dest))), LoadOutcome::Valid(saved));
        assert!(!state_path(&DataDirs::at(&moved_src)).exists(), "old window.json should be cleaned up");
    }

    #[test]
    fn failed_window_getters_produce_no_sample() {
        let ok_size = Ok(tauri::PhysicalSize::new(1920, 1080));
        assert_eq!(build_sample::<()>(ok_size, Err(()), Ok(false), Ok(false), Ok(false), Ok(true)), None);
        assert_eq!(build_sample::<()>(ok_size, Ok(1.5), Err(()), Ok(false), Ok(false), Ok(true)), None);
        assert_eq!(build_sample::<()>(ok_size, Ok(1.5), Ok(true), Err(()), Ok(false), Ok(true)), None);
        assert_eq!(build_sample::<()>(ok_size, Ok(1.5), Ok(true), Ok(false), Err(()), Ok(true)), None);
        assert_eq!(build_sample::<()>(ok_size, Ok(1.5), Ok(true), Ok(false), Ok(false), Err(())), None);
        assert!(build_sample::<()>(ok_size, Ok(1.5), Ok(false), Ok(false), Ok(false), Ok(true)).is_some());
    }

    #[test]
    fn post_build_monitor_fallback_lowers_min_size_before_clamping_size() {
        let bounds = WindowBounds::default();
        let small_hidpi = MonitorWorkArea { physical_width: 1920, physical_height: 1040, scale_factor: 2.0 };

        let plan_normal = plan_startup_window(None, bounds, None, &desktop_info(), None);
        assert_eq!(
            plan_post_build_clamp(&plan_normal, bounds, small_hidpi),
            Some(PostBuildClamp {
                min_size: Some((960, 520)),
                size: Some((960, 520)),
                center: true,
            })
        );

        let plan_max = plan_startup_window(
            Some(WindowState { format: FORMAT, width: 1280, height: 800, maximized: true }),
            bounds,
            None,
            &desktop_info(),
            None,
        );
        assert_eq!(
            plan_post_build_clamp(&plan_max, bounds, small_hidpi),
            Some(PostBuildClamp {
                min_size: Some((960, 520)),
                size: None,
                center: false,
            })
        );
    }

    #[test]
    fn shutdown_stops_worker_thread_and_flushes_dynamically_to_active_data_folder() {
        use crate::folder::{Folder, Hold};
        use kiln_manage::paths::DataEnv;
        use std::sync::Arc;

        let _serial = crate::folder::test_serial();
        let t = Tmp::new("shutdown-dynamic");
        let dir_a = t.0.join("dir-a");
        let dir_b = t.0.join("dir-b");
        std::fs::create_dir_all(&dir_a).unwrap();
        std::fs::create_dir_all(&dir_b).unwrap();

        let make_env = |dir: &Path| DataEnv {
            windows: cfg!(windows),
            kiln_data_dir: Some(dir.into()),
            local_app_data: Some(t.0.join("lad").into()),
            xdg_data_home: Some(t.0.join("xdg").into()),
            home: Some(t.0.join("home").into()),
            user_profile: Some(t.0.join("home").into()),
            xdg_state_home: Some(t.0.join("state").into()),
            app_data: Some(t.0.join("roaming").into()),
            xdg_config_home: Some(t.0.join("config").into()),
        };

        let f_a = Arc::new(Folder::open(make_env(&dir_a)));
        crate::folder::replace(f_a);

        let app = tauri::test::mock_app();
        let desired = WindowState { format: FORMAT, width: 1510, height: 910, maximized: false };
        {
            let mut tr = TRACKER.state.lock().unwrap_or_else(|e| e.into_inner());
            tr.enabled = true;
            tr.deck_fullscreen = false;
            tr.current = desired;
            tr.persisted = Some(WindowState::default());
            tr.dirty = true;
            tr.pending_deadline = None;
            tr.save_requested = false;
            tr.exiting = false;
        }
        schedule_debounce(app.handle());
        assert!(TRACKER.state.lock().unwrap_or_else(|e| e.into_inner()).worker_spawned);

        // Simulate active folder resolution switching to dir_b before shutdown flush runs.
        let f_b = Arc::new(Folder::open(make_env(&dir_b)));
        crate::folder::replace(f_b.clone());

        on_exit_requested(app.handle());
        on_exit();

        let deadline = Instant::now() + Duration::from_secs(2);
        while TRACKER.state.lock().unwrap_or_else(|e| e.into_inner()).worker_spawned {
            assert!(Instant::now() < deadline, "worker thread did not clear worker_spawned after on_exit()");
            std::thread::sleep(Duration::from_millis(10));
        }

        assert_eq!(read_window_state(&state_path(&DataDirs::at(&dir_a))), LoadOutcome::Missing);
        assert_eq!(read_window_state(&state_path(&DataDirs::at(&dir_b))), LoadOutcome::Valid(desired));

        // Once a data folder move commits (Hold::Moved), dirty writes must never touch the old folder.
        f_b.set_hold(Hold::Moved);
        let after_move = WindowState { format: FORMAT, width: 1700, height: 980, maximized: true };
        {
            let mut tr = TRACKER.state.lock().unwrap_or_else(|e| e.into_inner());
            tr.current = after_move;
            tr.dirty = true;
            tr.exiting = false;
        }
        on_exit();
        assert_eq!(read_window_state(&state_path(&DataDirs::at(&dir_b))), LoadOutcome::Valid(desired));
        {
            let mut tr = TRACKER.state.lock().unwrap_or_else(|e| e.into_inner());
            tr.enabled = false;
            tr.dirty = false;
            tr.exiting = false;
        }
    }
}
