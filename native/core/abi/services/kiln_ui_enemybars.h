/* SPDX-License-Identifier: MIT
 * kiln.ui.enemybars v1, client only, since 0.2.0-dev.32.34 (kiln#243).
 *
 * Suppresses Enshrouded's overhead hostile enemy health bars and level badges globally or per entity without touching
 * the player's saved HUD settings, and publishes live canvas/screen anchor coordinates per enemy each UI frame (even
 * while hidden by a mod so replacement bars can draw at the exact projected anchor).
 *
 * Enshrouded keeps the top-of-screen boss health banner (bossRoot, kind == 2, hideBossHealthBar) separate from the
 * world-projected cached widget list (doCachedEntityHealthWidgets -> DrawCachedHealthWidget). Only gated overhead
 * widget kinds (hostile group 1, 3, 7; friendly group 0, 4, 6) pass through ui/EnemyBarGate; boss widgets (kind 2)
 * and uncategorized kinds bypass EnemyBarGate and are unaffected. Global hide (set_hidden) applies to the hostile
 * health-bar group (kinds 1, 3, 7, matching hideHostileHealthBars) and leaves friendly player/ally/tamed widgets
 * (kinds 0, 4, 6) untouched; per-entity hide (hide_entity) applies to the named entity when it uses a gated
 * overhead widget kind. All holds are tracked per mod owner so unloading a mod restores only that mod's holds,
 * and world unload / disconnect clears stale per-entity holds.
 *
 * Thread safety: API functions are safe from any thread; live snapshots update on the game's UI thread.
 */
#ifndef KILN_UI_ENEMYBARS_H
#define KILN_UI_ENEMYBARS_H
#include "../kiln_api.h"
#ifdef __cplusplus
#include <cstddef>
extern "C" {
#endif

#define KILN_UI_ENEMYBARS_SERVICE "kiln.ui.enemybars"
#define KILN_UI_ENEMYBARS_VERSION 1u
#define KILN_UI_ENEMYBARS_REASON_MAX 160
#define KILN_UI_ENEMYBARS_LIVE_MAX 64

#define KILN_UI_ENEMYBAR_KIND_FRIENDLY 0u
#define KILN_UI_ENEMYBAR_KIND_HOSTILE 1u
#define KILN_UI_ENEMYBAR_KIND_BOSS 2u
#define KILN_UI_ENEMYBAR_KIND_NEUTRAL 3u
#define KILN_UI_ENEMYBAR_KIND_PACIFIED 4u
#define KILN_UI_ENEMYBAR_KIND_TAMED 6u
#define KILN_UI_ENEMYBAR_KIND_WILDLIFE 7u

#define KILN_UI_ENEMYBAR_SNAP_HIDDEN_BY_MOD (1u << 0)
#define KILN_UI_ENEMYBAR_SNAP_HIDDEN_BY_GAME (1u << 1)
#define KILN_UI_ENEMYBAR_SNAP_VISIBLE (1u << 2)
#define KILN_UI_ENEMYBAR_SNAP_HOSTILE (1u << 3)
#define KILN_UI_ENEMYBAR_SNAP_CLAMPED (1u << 4)

typedef struct KilnUiEnemyBarSnapshot {
    uint32_t size;
    uint32_t snapshot_flags;
    KilnEntity entity;
    uint32_t kind;
    int32_t health;
    int32_t max_health;
    uint32_t level;
    uint32_t reserved0;
    float screen_x;
    float screen_y;
    float canvas_x;
    float canvas_y;
    float alpha;
    float scale;
} KilnUiEnemyBarSnapshot;

typedef struct KilnUiEnemyBarsStatus {
    uint32_t size;
    uint32_t ready;
    uint32_t hidden;
    uint32_t hidden_entity_count;
    uint32_t live_count;
    uint32_t reserved;
    uint64_t frame;
    char reason[KILN_UI_ENEMYBARS_REASON_MAX];
} KilnUiEnemyBarsStatus;

typedef struct KilnUiEnemyBarsApi {
    KilnServiceHeader header;
    KilnResult(KILN_CALL* prepare)(KilnUiEnemyBarsStatus* status);
    KilnResult(KILN_CALL* set_hidden)(KilnOwner owner, uint32_t hidden);
    KilnResult(KILN_CALL* get_hidden)(uint32_t* out_hidden);
    KilnResult(KILN_CALL* hide_entity)(KilnOwner owner, KilnEntity entity);
    KilnResult(KILN_CALL* show_entity)(KilnOwner owner, KilnEntity entity);
    KilnResult(KILN_CALL* clear_hidden)(KilnOwner owner);
    KilnResult(KILN_CALL* is_entity_hidden)(KilnEntity entity, uint32_t* out_hidden);
    KilnResult(KILN_CALL* copy_live)(KilnUiEnemyBarSnapshot* out_snapshots, uint32_t capacity,
                                      uint32_t* out_count, uint64_t* out_frame);
} KilnUiEnemyBarsApi;

#ifdef __cplusplus
}

static_assert(sizeof(KilnUiEnemyBarSnapshot) == 56, "KilnUiEnemyBarSnapshot size");
static_assert(offsetof(KilnUiEnemyBarSnapshot, entity) == 8, "KilnUiEnemyBarSnapshot.entity");
static_assert(offsetof(KilnUiEnemyBarSnapshot, kind) == 12, "KilnUiEnemyBarSnapshot.kind");
static_assert(offsetof(KilnUiEnemyBarSnapshot, health) == 16, "KilnUiEnemyBarSnapshot.health");
static_assert(offsetof(KilnUiEnemyBarSnapshot, max_health) == 20, "KilnUiEnemyBarSnapshot.max_health");
static_assert(offsetof(KilnUiEnemyBarSnapshot, level) == 24, "KilnUiEnemyBarSnapshot.level");
static_assert(offsetof(KilnUiEnemyBarSnapshot, screen_x) == 32, "KilnUiEnemyBarSnapshot.screen_x");
static_assert(offsetof(KilnUiEnemyBarSnapshot, canvas_x) == 40, "KilnUiEnemyBarSnapshot.canvas_x");
static_assert(offsetof(KilnUiEnemyBarSnapshot, alpha) == 48, "KilnUiEnemyBarSnapshot.alpha");
static_assert(offsetof(KilnUiEnemyBarSnapshot, scale) == 52, "KilnUiEnemyBarSnapshot.scale");
static_assert(sizeof(KilnUiEnemyBarsStatus) == 32 + KILN_UI_ENEMYBARS_REASON_MAX, "KilnUiEnemyBarsStatus size");
static_assert(offsetof(KilnUiEnemyBarsStatus, frame) == 24, "KilnUiEnemyBarsStatus.frame");
static_assert(offsetof(KilnUiEnemyBarsStatus, reason) == 32, "KilnUiEnemyBarsStatus.reason");
static_assert(sizeof(KilnUiEnemyBarsApi) == sizeof(KilnServiceHeader) + 8 * sizeof(void*), "KilnUiEnemyBarsApi layout");
#endif
#endif
