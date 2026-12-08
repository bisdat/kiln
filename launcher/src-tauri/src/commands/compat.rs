//! Tauri commands: closed DLL mods on a profile's native page (dev.21). The chain entries with their late switch, the
//! compat rules and the last session's overlaps (kiln_manage::compat::view); the late switch of one entry. 0.2.0-dev.32.12:
//! two other mods whose patches met at the last start (kiln_manage::foreign_overlap), for the Mods page's warning.
//! 0.2.0-dev.32.17: the mods made before the current game update (kiln_manage::mod_age), for the Mods list's note.

use crate::state::{blocking, dirs};
use kiln_manage::Error;
use kiln_manage::compat::{self, ChainView};
use kiln_manage::foreign_overlap::{self, AcknowledgedClash, ForeignClashes};
use kiln_manage::mod_age::{self as age, FoundRef, ModAgeView};
use kiln_manage::profile;
use tauri::AppHandle;

#[tauri::command]
pub async fn chain_view(profile_id: String, game_id: String) -> Result<ChainView, Error> {
    blocking(move || {
        let d = dirs()?;
        let g = crate::state::game(&game_id)?;
        compat::view(&d, &profile::get(&d, &profile_id)?, &g)
    })
    .await
}

/// Loads one chain entry after Kiln and ShroudForge (or not). A [profile] entry changes the profile (saved, and
/// written to the game where it is active and the game is not running); a [chain] entry changes the game's
/// chain.ini [late] for every profile. Answers the fresh view.
#[tauri::command]
pub async fn chain_set_late(app: AppHandle, profile_id: String, game_id: String, path: String, late: bool) -> Result<ChainView, Error> {
    let (view, applied) = blocking(move || set_late(&profile_id, &game_id, &path, late)).await?;
    crate::commands::profile::announce_applied(&app, applied);
    Ok(view)
}

/// chain_set_late's work: the fresh view and the games whose profile.json was written again.
pub(crate) fn set_late(profile_id: &str, game_id: &str, path: &str, late: bool) -> Result<(ChainView, Vec<kiln_manage::profile::Activation>), Error> {
    let d = dirs()?;
    let g = crate::state::game(game_id)?;
    let mut p = profile::get(&d, profile_id)?;
    // only the entry: no full view (hooks.json, Library) before the switch, one after it
    let entry = compat::find_entry(&d, &p, &g, path)?;
    let mut applied = Vec::new();
    if compat::set_entry_late(&g, &mut p, &entry, late)? {
        let saved = profile::save(&d, &p)?;
        applied = crate::commands::profile::reapply_where_active(&d, &saved.id);
        p = saved;
    }
    crate::commands::app::launcher_log("chain", &format!("{} loads {} ({})", entry.path, if late { "late" } else { "in the proxy" }, g.path.display()));
    Ok((compat::view(&d, &p, &g)?, applied))
}

#[tauri::command]
pub async fn shroudlink_notice(profile: profile::Profile, game_id: String) -> Result<Option<compat::ShroudlinkNotice>, Error> {
    blocking(move || compat::shroudlink_notice(&dirs()?, &profile, &crate::state::game(&game_id)?)).await
}

/// Every pair of non-Kiln mods whose patches met at the last start (the same bytes, one function, or bytes the other
/// looks for), for the profile that start ran; pairs a compat rule names are left to that rule. Read only.
#[tauri::command]
pub async fn foreign_clashes(profile_id: String, game_id: String) -> Result<ForeignClashes, Error> {
    blocking(move || {
        let d = dirs()?;
        let g = crate::state::game(&game_id)?;
        foreign_overlap::view(&d, &profile::get(&d, &profile_id)?, &g)
    })
    .await
}

/// Marks a foreign-mod clash pair as OK for these exact versions in `profile_id` (re-shows when either version changes).
#[tauri::command]
pub async fn foreign_clash_ack(
    profile_id: String,
    a_id: String,
    a_version: String,
    b_id: String,
    b_version: String,
) -> Result<Vec<AcknowledgedClash>, Error> {
    blocking(move || foreign_overlap::acknowledge_pair(&dirs()?, &profile_id, &a_id, &a_version, &b_id, &b_version)).await
}

/// Removes one acknowledged foreign-mod clash pair (by normalized `key`) for `profile_id`.
#[tauri::command]
pub async fn foreign_clash_unack(profile_id: String, key: String) -> Result<Vec<AcknowledgedClash>, Error> {
    blocking(move || foreign_overlap::unacknowledge_pair(&dirs()?, &profile_id, &key)).await
}

/// Clears all acknowledged foreign-mod clash pairs for `profile_id`.
#[tauri::command]
pub async fn foreign_clash_ack_clear(profile_id: String) -> Result<(), Error> {
    blocking(move || foreign_overlap::clear_acknowledged(&dirs()?, &profile_id)).await
}

/// (0.2.0-dev.32.17) The Library versions made before the game's current update, and the mods `found` in its folder
/// (their paths there) that were, using explicit native `builds` or Flame build keys (kiln_manage::mod_age).
/// Artifact dates alone never count. A note only: nothing is switched off. Runs on a blocking worker, not the UI thread.
#[tauri::command]
pub async fn mod_age(game_id: String, found: Option<Vec<FoundRef>>) -> Result<ModAgeView, Error> {
    blocking(move || {
        let d = dirs()?;
        let g = crate::state::game(&game_id)?;
        age::view(&d, &g, &found.unwrap_or_default())
    })
    .await
}
