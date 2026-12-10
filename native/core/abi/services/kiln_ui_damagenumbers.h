/* SPDX-License-Identifier: MIT
 * kiln.ui.damagenumbers v1, client only. Lets mods intercept, recolour, reword or hide the game client's floating
 * damage numbers before they draw, hide them globally, and read live numbers (screen position, age, metadata) each UI
 * frame. Managed mods use Kiln.Ui's Ui.DamageNumbers; native plugins use this table.
 *
 * Threading:
 *  - prepare, set_hidden, get_hidden, subscribe, unsubscribe, copy_live: any thread (copy_live copies a committed
 *    snapshot of the last completed doAllDamagePoints frame).
 *  - KilnUiDamageNumberFn callbacks run on the game's UI thread when a damage number first draws (before NativeTextLine
 *    for that number), guarded by SEH. Never retain pointers passed to the callback past return.
 *  - Subscriptions and global hide requests belong to `owner`; owner retirement drops its handlers and clears its hide.
 */
#ifndef KILN_UI_DAMAGENUMBERS_H
#define KILN_UI_DAMAGENUMBERS_H

#include "../kiln_api.h"

#ifdef __cplusplus
extern "C" {
#endif

#define KILN_UI_DAMAGENUMBERS_SERVICE "kiln.ui.damagenumbers"
#define KILN_UI_DAMAGENUMBERS_VERSION 2u
#define KILN_UI_DAMAGENUMBERS_API_V1_SIZE 56u

#define KILN_UI_DAMAGENUMBERS_TEXT_MAX 128u   /* maximum UTF-8 bytes for original or replacement text */
#define KILN_UI_DAMAGENUMBERS_REASON_MAX 160u /* capacity of KilnUiDamageNumbersStatus.reason with NUL */
#define KILN_UI_DAMAGENUMBERS_LIVE_MAX 128u   /* maximum live damage numbers copied per frame */
#define KILN_UI_DMG_LABEL_COUNT 5u           /* hit-modifier label slots in DrawDamageLabels */
#define KILN_UI_DMG_LABEL_TEXT_MAX 128u      /* maximum UTF-8 bytes for custom label text */

/* Hit-modifier label slot indices matching DrawDamageLabels(timestamps[5], align) */
#define KILN_UI_DMG_LABEL_CRITICAL 0u  /* "Critical" (HitFlags.Crit) */
#define KILN_UI_DMG_LABEL_EFFECTIVE 1u /* "Effective" (HitFlags.Weakspot) */
#define KILN_UI_DMG_LABEL_BACKSTAB 2u  /* "Backstab Damage" (HitFlags.Backstab) */
#define KILN_UI_DMG_LABEL_SKILLSHOT 3u /* "Skillshot" (HitFlags.SkillShot) */
#define KILN_UI_DMG_LABEL_RESISTED 4u  /* "Resisted" (HitFlags.Resistance) */

/* KilnUiDamageNumberEvent.event_flags */
#define KILN_UI_DMG_EVENT_IMMUNE_PATH 1u     /* drew on the game's Immune / Ineffective text path */
#define KILN_UI_DMG_EVENT_RESOURCE_CHANGE 2u /* health tick from ResourceChangeEvent (game_instance_id == 0) */
#define KILN_UI_DMG_EVENT_HAS_TEXT 4u        /* original_text holds the game's formatted UTF-8 text */

/* KilnUiDamageNumberEdit.edit_flags */
#define KILN_UI_DMG_EDIT_TEXT 1u        /* replace displayed text with edit->text[0..text_len) */
#define KILN_UI_DMG_EDIT_COLOR 2u       /* override text colour with edit->rgba (0xRRGGBBAA) */
#define KILN_UI_DMG_EDIT_HIDE 4u        /* suppress the game's drawing for this damage number */
#define KILN_UI_DMG_EDIT_HIDE_LABELS 8u /* suppress all hit-modifier labels for this hit */

#define KILN_UI_DAMAGENUMBER_EDIT_V1_SIZE 144u /* callers without v2 per-label fields */
#define KILN_UI_DAMAGENUMBER_EDIT_V2_SIZE 840u /* full v2 edit with label_* arrays */

/* KilnUiDamageNumberSnapshot.snapshot_flags */
#define KILN_UI_DMG_SNAP_HIDDEN 1u       /* hidden (globally or by a handler) */
#define KILN_UI_DMG_SNAP_CUSTOM_TEXT 2u  /* displaying custom text from a handler */
#define KILN_UI_DMG_SNAP_CUSTOM_COLOR 4u /* displaying custom colour from a handler */

typedef struct KilnUiDamageNumberEvent {
    uint32_t size;              /* sizeof(KilnUiDamageNumberEvent) */
    uint32_t event_flags;       /* KILN_UI_DMG_EVENT_* */
    uint64_t id;                /* stable non-zero per-number id across frames of its lifetime */
    uint64_t game_instance_id;  /* game's monotonic id (0 for ResourceChangeEvent) */
    KilnEntity target;          /* root target entity (or hit target where root is 0) */
    KilnEntity part;            /* entity hit directly (weakspot or body part; equals target otherwise) */
    KilnEntity attacker;        /* root attacker entity (0 if unknown / ResourceChangeEvent) */
    KilnEntity source;          /* direct source entity (projectile, weapon, spell; 0 if unknown) */
    uint32_t impact_id;         /* keen::impact::ImpactId (0 if unknown) */
    uint32_t amount;            /* unsigned display amount abs(health_change) */
    int32_t health_change;      /* signed HitEvent.healthChange */
    uint32_t hit_flags;         /* keen::ecs::HitEventFlags bitmask */
    uint32_t weapon_category;   /* keen::WeaponCategoryId */
    uint16_t damage_types;      /* keen::impact::DamageTypeMask */
    uint16_t hit_reaction;      /* keen::impact::HitReactionType */
    uint8_t attack_category;    /* keen::impact::AttackCategoryMask */
    uint8_t is_immune;          /* 1 on Immune / Ineffective path, else 0 */
    uint8_t is_resource_change; /* 1 for ResourceChangeEvent, else 0 */
    uint8_t reserved0;
    uint32_t original_text_len; /* UTF-8 bytes in original_text (0..TEXT_MAX) */
    KilnVec3 world_pos;         /* HitEvent.position in world metres */
    char original_text[KILN_UI_DAMAGENUMBERS_TEXT_MAX];
} KilnUiDamageNumberEvent;

typedef struct KilnUiDamageNumberEdit {
    uint32_t size;        /* sizeof(KilnUiDamageNumberEdit); KILN_UI_DAMAGENUMBER_EDIT_V1_SIZE (144) accepted */
    uint32_t edit_flags;  /* KILN_UI_DMG_EDIT_*; zeroed before the first handler runs */
    uint32_t rgba;        /* 0xRRGGBBAA when KILN_UI_DMG_EDIT_COLOR is set */
    uint32_t text_len;    /* UTF-8 byte count (0..TEXT_MAX) when KILN_UI_DMG_EDIT_TEXT is set */
    char text[KILN_UI_DAMAGENUMBERS_TEXT_MAX];
    /* ---- v2 (KILN_UI_DAMAGENUMBER_EDIT_V2_SIZE = 840): ignored when edit->size < sizeof(KilnUiDamageNumberEdit) ---- */
    uint32_t label_hide_mask;  /* bit (1u << slot) suppresses label slot (0..4) for this hit */
    uint32_t label_text_mask;  /* bit (1u << slot) replaces label slot text with label_text[slot][0..label_text_len[slot]) */
    uint32_t label_color_mask; /* bit (1u << slot) overrides label slot colour with label_rgba[slot] (0xRRGGBBAA) */
    uint32_t reserved0;
    uint32_t label_rgba[KILN_UI_DMG_LABEL_COUNT];
    uint32_t label_text_len[KILN_UI_DMG_LABEL_COUNT];
    char label_text[KILN_UI_DMG_LABEL_COUNT][KILN_UI_DMG_LABEL_TEXT_MAX];
} KilnUiDamageNumberEdit;

typedef struct KilnUiDamageNumberSnapshot {
    uint32_t size;              /* sizeof(KilnUiDamageNumberSnapshot) */
    uint32_t snapshot_flags;    /* KILN_UI_DMG_SNAP_* */
    uint64_t id;                /* matches KilnUiDamageNumberEvent.id */
    uint64_t game_instance_id;  /* game's monotonic id (0 for ResourceChangeEvent) */
    KilnEntity target;          /* root target entity */
    KilnEntity part;            /* entity hit directly */
    KilnEntity attacker;        /* root attacker entity */
    KilnEntity source;          /* direct source entity */
    uint32_t impact_id;         /* keen::impact::ImpactId */
    uint32_t amount;            /* unsigned display amount abs(health_change) */
    int32_t health_change;      /* signed healthChange */
    uint32_t hit_flags;         /* keen::ecs::HitEventFlags bitmask */
    uint32_t weapon_category;   /* keen::WeaponCategoryId */
    uint16_t damage_types;      /* keen::impact::DamageTypeMask */
    uint16_t hit_reaction;      /* keen::impact::HitReactionType */
    uint8_t attack_category;    /* keen::impact::AttackCategoryMask */
    uint8_t is_immune;          /* 1 on Immune / Ineffective path */
    uint8_t is_resource_change; /* 1 for ResourceChangeEvent */
    uint8_t reserved0;
    uint32_t rgba;              /* 0xRRGGBBAA when KILN_UI_DMG_SNAP_CUSTOM_COLOR is set, else 0 */
    KilnVec3 world_pos;         /* world metres */
    float screen_x;             /* swapchain pixel X (viewport_x + canvas_x * pixels_per_unit; 0 if unavailable) */
    float screen_y;             /* swapchain pixel Y (viewport_y + canvas_y * pixels_per_unit; 0 if unavailable) */
    float canvas_x;             /* game UI canvas X in UI units */
    float canvas_y;             /* game UI canvas Y in UI units */
    float age_seconds;          /* elapsed time in [0, duration_seconds] */
    float duration_seconds;     /* total animation lifetime in seconds */
    float alpha;                /* game animation opacity in [0, 1] */
    float scale;                /* game animation scale multiplier */
    uint32_t text_len;          /* UTF-8 byte count in text */
    uint32_t reserved1;
    char text[KILN_UI_DAMAGENUMBERS_TEXT_MAX];
} KilnUiDamageNumberSnapshot;

typedef struct KilnUiDamageNumbersStatus {
    uint32_t size;             /* sizeof(KilnUiDamageNumbersStatus) */
    uint32_t ready;            /* 1 = hooks installed and active */
    uint32_t hidden;           /* 1 = global hide is enabled */
    uint32_t subscriber_count; /* active handler subscriptions */
    uint32_t live_count;       /* live damage numbers captured in the last frame */
    uint32_t labels_hidden;    /* 1 = global hit-modifier label hide is enabled */
    uint64_t frame;            /* doAllDamagePoints frames observed since startup */
    char reason[KILN_UI_DAMAGENUMBERS_REASON_MAX];
} KilnUiDamageNumbersStatus;

/* Per-number callback invoked on the UI thread when a floating damage number first draws. Handlers run in ascending
 * `order` (ties by registration order); later handlers see earlier handlers' edits in `edit`. */
typedef void(KILN_CALL* KilnUiDamageNumberFn)(const KilnUiDamageNumberEvent* ev,
                                              KilnUiDamageNumberEdit* edit,
                                              void* user);

typedef struct KilnUiDamageNumbersApi {
    KilnServiceHeader header; /* { sizeof(KilnUiDamageNumbersApi), KILN_UI_DAMAGENUMBERS_VERSION } */
    /* Resolves sigdb symbols/types, installs the damage-number hooks if not yet attempted, and writes *status.
     * OK (ready=1 or ready=0 with reason). INVALID_ARGUMENT: status NULL or status->size too small. */
    KilnResult(KILN_CALL* prepare)(KilnUiDamageNumbersStatus* status);
    /* Enables (hidden != 0) or disables (hidden == 0) global hiding of game-drawn damage numbers. Installs hooks via
     * prepare if needed. Retiring `owner` clears a global hide set by `owner`. OK / UNAVAILABLE / REVOKED. */
    KilnResult(KILN_CALL* set_hidden)(KilnOwner owner, uint32_t hidden);
    /* Reads the current global-hide state (1 = hidden, 0 = shown) into *hidden. OK. INVALID_ARGUMENT: hidden NULL. */
    KilnResult(KILN_CALL* get_hidden)(uint32_t* hidden);
    /* Registers a per-number handler (ascending `order`, ties in registration order). Installs hooks via prepare if
     * needed. Five consecutive SEH faults isolate the handler. OK / UNAVAILABLE / INVALID_ARGUMENT / REVOKED. */
    KilnResult(KILN_CALL* subscribe)(KilnOwner owner, int32_t order, KilnUiDamageNumberFn fn, void* user,
                                     KilnHandle* handle);
    /* Removes a subscription registered by subscribe. OK / NOT_FOUND / INVALID_ARGUMENT. */
    KilnResult(KILN_CALL* unsubscribe)(KilnHandle handle);
    /* Copies up to `capacity` snapshots of live floating damage numbers from the last completed frame into out[],
     * writes total live count to *count and frame counter to *frame (nullable). `out` may be NULL with capacity 0. */
    KilnResult(KILN_CALL* copy_live)(KilnUiDamageNumberSnapshot* out, uint32_t capacity, uint32_t* count,
                                     uint64_t* frame);
    /* ---- v2 (KILN_UI_DAMAGENUMBERS_VERSION 2): check header.size >= sizeof(KilnUiDamageNumbersApi) (72) ---- */
    /* Enables (hidden != 0) or disables (hidden == 0) global hiding of floating hit-modifier labels (Critical,
     * Effective, Backstab Damage, Skillshot, Resisted). Retiring `owner` clears a hide set by `owner`. */
    KilnResult(KILN_CALL* set_labels_hidden)(KilnOwner owner, uint32_t hidden);
    /* Reads the current global hit-label-hide state (1 = hidden, 0 = shown) into *hidden. */
    KilnResult(KILN_CALL* get_labels_hidden)(uint32_t* hidden);
} KilnUiDamageNumbersApi;

#ifdef __cplusplus
}
static_assert(sizeof(KilnUiDamageNumberEvent) == 224);
static_assert(offsetof(KilnUiDamageNumberEvent, id) == 8);
static_assert(offsetof(KilnUiDamageNumberEvent, target) == 24);
static_assert(offsetof(KilnUiDamageNumberEvent, world_pos) == 72);
static_assert(offsetof(KilnUiDamageNumberEvent, original_text) == 96);
static_assert(sizeof(KilnUiDamageNumberEdit) == KILN_UI_DAMAGENUMBER_EDIT_V2_SIZE);
static_assert(offsetof(KilnUiDamageNumberEdit, text) == 16);
static_assert(offsetof(KilnUiDamageNumberEdit, label_hide_mask) == KILN_UI_DAMAGENUMBER_EDIT_V1_SIZE);
static_assert(offsetof(KilnUiDamageNumberEdit, label_rgba) == 160);
static_assert(offsetof(KilnUiDamageNumberEdit, label_text_len) == 180);
static_assert(offsetof(KilnUiDamageNumberEdit, label_text) == 200);
static_assert(sizeof(KilnUiDamageNumberSnapshot) == 264);
static_assert(offsetof(KilnUiDamageNumberSnapshot, rgba) == 68);
static_assert(offsetof(KilnUiDamageNumberSnapshot, world_pos) == 72);
static_assert(offsetof(KilnUiDamageNumberSnapshot, screen_x) == 96);
static_assert(offsetof(KilnUiDamageNumberSnapshot, text) == 136);
static_assert(sizeof(KilnUiDamageNumbersStatus) == 192);
static_assert(offsetof(KilnUiDamageNumbersStatus, labels_hidden) == 20);
static_assert(offsetof(KilnUiDamageNumbersStatus, frame) == 24);
static_assert(offsetof(KilnUiDamageNumbersStatus, reason) == 32);
static_assert(sizeof(KilnUiDamageNumbersApi) == 72);
static_assert(offsetof(KilnUiDamageNumbersApi, prepare) == 8);
static_assert(offsetof(KilnUiDamageNumbersApi, set_hidden) == 16);
static_assert(offsetof(KilnUiDamageNumbersApi, get_hidden) == 24);
static_assert(offsetof(KilnUiDamageNumbersApi, subscribe) == 32);
static_assert(offsetof(KilnUiDamageNumbersApi, unsubscribe) == 40);
static_assert(offsetof(KilnUiDamageNumbersApi, copy_live) == 48);
static_assert(offsetof(KilnUiDamageNumbersApi, set_labels_hidden) == 56);
static_assert(offsetof(KilnUiDamageNumbersApi, get_labels_hidden) == 64);
#endif

#endif
