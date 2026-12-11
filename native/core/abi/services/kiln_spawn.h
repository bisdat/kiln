/* SPDX-License-Identifier: MIT
 * kiln.spawn v1: create and destroy server-world entities from templates (creatures, item drops, props), and keep a
 * per-world record of what Kiln spawned so an admin can remove it again (spawned entities can persist in the save).
 * Evidence and engine notes: docs/re/spawn.md. Usage: docs/kiln/services/spawn.md.
 *
 * Threads: functions marked "tick" touch game state and must run on the tick thread in Pre or Post (posted tasks
 * count as Pre); elsewhere they return KILN_ERR_WRONG_THREAD. Managed mods always call from there. spawn, spawn_item,
 * destroy and cleanup also return KILN_ERR_WRONG_THREAD on the tick thread inside a program wrap's stage or a Kiln
 * program's callback (since 0.2.0-dev.29: kiln.world's in_program answers 1 there); post them. Inside a kiln.types
 * system-hook callback they go through as on dev.28, with one warning per call kind in kiln.log.
 * Catalog and tracked-list reads are thread-safe.
 *
 * Templates are identified by their 16-byte GUID in the game's (Windows) layout: the text form
 * a56d2777-daf1-4164-90d4-b7b12749c723 is the bytes 77 27 6d a5 f1 da 64 41 90 d4 b7 b1 27 49 c7 23. Names come from
 * the engine's own template infos (all loaded templates) plus the catalog Kiln ships (in-game display names).
 *
 * Entity ids: the id is known when spawn returns (the engine creates the entity at once; game programs see it from the
 * next sim step). Ids are not stable across a server restart (entities loaded from the save are renumbered). Tracked
 * records are re-found after a restart by template and a spawn-time marker (see docs/kiln/services/spawn.md). */
#ifndef KILN_SPAWN_H
#define KILN_SPAWN_H
#include "../kiln_api.h"
#ifdef __cplusplus
extern "C" {
#endif

#define KILN_SPAWN_SERVICE "kiln.spawn"
#define KILN_SPAWN_VERSION 1u

/* A template GUID, game byte order. All zero = none. */
typedef struct KilnGuid {
    uint8_t b[16];
} KilnGuid;

/* KilnSpawnRequest.flags (also accepted by spawn_item) */
enum {
    KILN_SPAWN_NO_TRACK = 1u << 0,      /* do not record the entity in the sidecar (the caller cleans up itself) */
    KILN_SPAWN_TRANSIENT = 1u << 1,     /* add the engine's DoNotSave tag: the entity is never written to the save */
    KILN_SPAWN_ALLOW_UNKNOWN = 1u << 2, /* spawn a GUID even when the engine's template list could not be read */
};

/* KilnTemplateInfo.kind (from the template name) */
enum {
    KILN_TEMPLATE_UNKNOWN = 0,
    KILN_TEMPLATE_CREATURE = 1, /* Enemy_*, Animal_*, FakePlayer_* ... */
    KILN_TEMPLATE_PICKUP = 2,   /* loose item pickups */
    KILN_TEMPLATE_PROP = 3,     /* Prop_* */
    KILN_TEMPLATE_NPC = 4,      /* villagers (unique per template: a second copy stays idle) */
    KILN_TEMPLATE_OTHER = 5,    /* everything else (VFX, attacks, spawners, buildings ...) */
};

/* An extra spawn component (KilnSpawnRequest.components; appended later in v1). Same layout as the engine's own
 * SpawnComponent: the engine copies `size` bytes from `data` into the new entity at once. */
typedef struct KilnSpawnComponent {
    uint32_t hash;    /* qualifiedHash = FNV-1a-32("keen::ecs::<Name>"), e.g. Faction 0xa1f30f21 */
    uint32_t flags;   /* 0 (reserved) */
    const void* data; /* the component's bytes; read during the call only */
    uint64_t size;    /* must equal the engine's component size, else the engine refuses the spawn (INTERNAL) */
} KilnSpawnComponent;

#define KILN_SPAWN_MAX_COMPONENTS 64u

typedef struct KilnSpawnRequest {
    uint32_t size;          /* sizeof(KilnSpawnRequest); KILN_SPAWN_REQUEST_V1_SIZE (104) for callers without
                               the appended fields */
    uint32_t flags;         /* KILN_SPAWN_* */
    KilnGuid template_guid; /* used when not all zero */
    KilnStr template_name;  /* else: template name (exact, then case-insensitive, then display name) */
    KilnVec3 position;      /* metres; placed exactly here (no ground snapping: pick a point on the ground) */
    float yaw_degrees;      /* rotation about +Y (up) */
    int32_t level;          /* > 0: OverrideLevel; 0 = template default */
    KilnStr tag;            /* optional label kept with the tracked record (e.g. "admin", "raids") */
    KilnStr origin;         /* who spawned it (mod id); the managed API fills it in */
    /* ---- appended later in v1 (read only when size covers them; check capabilities() & KILN_SPAWN_CAP_COMPONENTS) */
    const KilnSpawnComponent* components; /* extra spawn components (NULL = none); a hash Kiln adds itself
                                             (CurrentTransform, OverrideLevel, DoNotSave, PickupItem) replaces Kiln's
                                             value; SpawnTime is refused for tracked spawns (Kiln's marker) */
    uint32_t component_count;             /* <= KILN_SPAWN_MAX_COMPONENTS */
    uint32_t reserved;                    /* 0 */
} KilnSpawnRequest;

#define KILN_SPAWN_REQUEST_V1_SIZE 104u

/* capabilities() bits */
enum {
    KILN_SPAWN_CAP_COMPONENTS = 1u << 0, /* KilnSpawnRequest.components is honoured */
    KILN_SPAWN_CAP_PICKUP_RARITY = 1u << 2, /* spawn_item_ex can encode rarity on this build (reflection resolved) */
    KILN_SPAWN_CAP_ORIGIN = 1u << 1,     /* since 0.2.0-dev.32.12: origin() can check an entity (kiln.world's entity reads
                                            are on, KILN_WORLD_CAP_ECS_READ), so it can answer KILN_SPAWN_ORIGIN_SPAWNED */
    KILN_SPAWN_CAP_OWNER = 1u << 3,      /* deterministic game-spawn ownership hooks (spawn.owner sigdb feature) */
};

/* KilnSpawnOrigin.state (origin(), since 0.2.0-dev.32.12) */
enum {
    KILN_SPAWN_ORIGIN_NONE = 0,      /* kiln.spawn made no entity under this id in the running server world (or no longer
                                        keeps its record: see origin()) */
    KILN_SPAWN_ORIGIN_SPAWNED = 1,   /* kiln.spawn made it, and the entity under the id now is that one (checked) */
    KILN_SPAWN_ORIGIN_GONE = 2,      /* kiln.spawn made an entity under this id, but it is not there now: the id names no
                                        entity, or another one (another generation or SpawnTime); the record is dropped */
    KILN_SPAWN_ORIGIN_UNCHECKED = 3, /* kiln.spawn made an entity under this id in this world, but the entity there now
                                        could not be checked (kiln.world's entity reads are off on this build, or failed) */
};

/* Who made an entity through kiln.spawn (origin(), since 0.2.0-dev.32.12). The fields after state are set only for
 * KILN_SPAWN_ORIGIN_SPAWNED. */
typedef struct KilnSpawnOrigin {
    uint32_t size;    /* in: sizeof(KilnSpawnOrigin) */
    uint32_t state;   /* KILN_SPAWN_ORIGIN_* */
    KilnOwner owner;  /* the owner the spawn was made for: spawn_by's, or the Gate's worldState.spawn action's; 0 for spawn
                         and spawn_item (they name no owner) */
    uint64_t stamp;   /* the entity's spawn stamp: Kiln.Spawn's EntityRef serial (bits 60-63 = 3, the SpawnTime it was
                         made with in bits 0-58) */
    uint32_t flags;   /* the request's KILN_SPAWN_* flags (NO_TRACK, TRANSIENT, ...) */
    uint32_t reserved; /* 0 */
    char mod[64];     /* the mod id the spawn named: the request's origin (the managed API fills in the calling mod's
                         id; EMF "emf:<package>"), else the owner's mod; "" when it named none. NUL-terminated */
} KilnSpawnOrigin;

/* Ownership provenance source (KilnSpawnOwnerInfo.source_kind, KilnSpawnOwnerEvent.source_kind) */
enum {
    KILN_SPAWN_OWNER_SOURCE_NONE = 0,
    KILN_SPAWN_OWNER_SOURCE_ACTOR = 1,  /* actor sequence spawn (ActorSpawnEntity) */
    KILN_SPAWN_OWNER_SOURCE_IMPACT = 2, /* Impact VM spawn (SpawnFromImpact) */
    KILN_SPAWN_OWNER_SOURCE_CREATE = 3, /* CommandCreateEntity component fallback */
    KILN_SPAWN_OWNER_SOURCE_ECS = 4,    /* live ECS component chain */
};

/* KilnSpawnOwnerInfo.flags / KilnSpawnOwnerEvent.flags */
enum {
    KILN_SPAWN_OWNER_FLAG_BROKEN_HIERARCHY = 1u << 0, /* engine cleared ImpactHierarchy (e.g. thrown totem) */
    KILN_SPAWN_OWNER_FLAG_UNBOUND_OUT = 1u << 1,      /* SpawnFromImpact where Impact out-arg args[0] was unbound */
    KILN_SPAWN_OWNER_FLAG_AMMO_ITEM = 1u << 2,        /* item_id came from ammunitionItem (spell/arrow) */
};

/* Deterministic spawn-ownership record for an entity (owner_info). */
typedef struct KilnSpawnOwnerInfo {
    uint32_t size;           /* in: sizeof(KilnSpawnOwnerInfo) */
    uint32_t state;          /* 0 = none/unknown, 1 = resolved */
    uint32_t source_kind;    /* KILN_SPAWN_OWNER_SOURCE_* */
    uint32_t flags;          /* KILN_SPAWN_OWNER_FLAG_* */
    KilnEntity entity;       /* queried entity */
    KilnEntity spawner;      /* immediate spawning entity (0 if none) */
    KilnEntity owner_player; /* transitive root player EntityId (1..1023, 0 if none) */
    uint32_t item_id;        /* triggering ItemId (0 if unknown) */
    uint32_t impact_id;      /* triggering ImpactInstance id (0 if unknown) */
    uint32_t program_id;     /* triggering Impact program id (FNV-1a of GUID, 0 if unknown) */
    uint32_t skill_id;       /* triggering SkillId (0 if unknown) */
    uint32_t hop_count;      /* parent chain depth to owner_player / root */
    KilnGuid tmpl;           /* spawned entity template GUID (game byte order) */
    uint64_t step;           /* tick step when recorded */
    char template_name[128]; /* NUL-terminated resolved template debug name */
} KilnSpawnOwnerInfo;

/* Observe-only notification posted on the tick thread in Pre when the game spawns an entity with an owner/spawner. */
typedef struct KilnSpawnOwnerEvent {
    uint32_t size;           /* sizeof(KilnSpawnOwnerEvent) */
    uint32_t source_kind;    /* KILN_SPAWN_OWNER_SOURCE_* */
    uint32_t flags;          /* KILN_SPAWN_OWNER_FLAG_* */
    uint32_t hop_count;      /* parent chain depth to owner_player / root */
    KilnEntity owner_player; /* transitive root player EntityId (1..1023, 0 if none) */
    KilnEntity spawner;      /* immediate spawning entity */
    KilnEntity spawned;      /* newly created entity */
    uint32_t item_id;        /* triggering ItemId (0 if unknown) */
    uint32_t impact_id;      /* triggering ImpactInstance id (0 if unknown) */
    uint32_t program_id;     /* triggering Impact program id (FNV-1a of GUID, 0 if unknown) */
    uint32_t skill_id;       /* triggering SkillId (0 if unknown) */
    uint32_t reserved;       /* 0 */
    KilnGuid tmpl;           /* spawned entity template GUID (game byte order) */
    uint64_t step;           /* tick step when the spawn ran */
    char template_name[128]; /* NUL-terminated resolved template debug name */
} KilnSpawnOwnerEvent;

typedef void(KILN_CALL* KilnSpawnOwnerListenerFn)(const KilnSpawnOwnerEvent* event, void* user);

typedef struct KilnTemplateInfo {
    uint32_t size; /* sizeof(KilnTemplateInfo) before calling; KILN_TEMPLATE_INFO_V1_SIZE (224) for callers without
                      the appended fields (they are then not written) */
    uint32_t kind; /* KILN_TEMPLATE_* */
    KilnGuid guid;
    char name[128];   /* template name, NUL-terminated */
    char display[64]; /* in-game display name when the shipped catalog has one, else "" */
    uint32_t source;  /* bit 0: shipped catalog, bit 1: loaded by the engine */
    uint32_t flags;   /* KILN_TEMPLATE_FLAG_*, from the template's own component set */
    /* ---- appended in 0.2.0-dev.32.18 (written only when size covers them) */
    uint32_t family;   /* the game's own family value for the template (its kiln.types enum
                          "keen::ecs::TemplateFamily" names it); valid only with KILN_TEMPLATE_FLAG_FAMILY, else 0 */
    uint32_t reserved; /* 0 */
} KilnTemplateInfo;

#define KILN_TEMPLATE_INFO_V1_SIZE 224u

/* KilnTemplateInfo.flags */
enum {
    KILN_TEMPLATE_FLAG_KNOWN = 1u << 0,       /* the flags below were read from the engine */
    KILN_TEMPLATE_FLAG_DO_NOT_SAVE = 1u << 1, /* the template carries DoNotSave: its entities never reach the save */
    KILN_TEMPLATE_FLAG_LIFETIME = 1u << 2,    /* LifeTime: the game removes its entities after a while */
    KILN_TEMPLATE_FLAG_TRANSFORM = 1u << 3,   /* has CurrentTransform (placeable in the world) */
    KILN_TEMPLATE_FLAG_FAMILY = 1u << 4,      /* since 0.2.0-dev.32.18: `family` was read from the engine (the build's
                                                 sigdb resolves spawn/template.family); independent of KNOWN */
};

/* KilnTrackedEntity.state */
enum {
    KILN_TRACKED_LIVE = 0,    /* exists now under `entity` */
    KILN_TRACKED_MISSING = 1, /* not found in the world (gone, not saved, not re-found yet after a restart) */
};

typedef struct KilnTrackedEntity {
    uint32_t size;     /* set to sizeof(KilnTrackedEntity) before calling */
    KilnEntity entity; /* current id, 0 when missing */
    uint64_t serial;   /* Kiln's id for the record, stable across restarts */
    KilnGuid template_guid;
    KilnVec3 position;       /* last known position */
    KilnVec3 spawn_position;
    int64_t spawned_unix;    /* UTC seconds */
    uint32_t state;          /* KILN_TRACKED_* */
    uint32_t flags;          /* request flags */
    char tag[64];
    char origin[64];
    char name[128];          /* template name */
} KilnTrackedEntity;

typedef struct KilnEntitySnapshot {
    uint32_t size;         /* set to sizeof(KilnEntitySnapshot) before calling */
    uint32_t has_template; /* 1 when template_guid is valid */
    KilnGuid template_guid;
    KilnVec3 position;
    float rotation[4]; /* quaternion x, y, z, w */
    float yaw_degrees;
    uint32_t tracked;  /* 1 when this entity is a live tracked record */
    uint64_t serial;   /* its record serial, else 0 */
    int64_t spawn_time; /* the entity's SpawnTime component (ECS ns), if has_spawn_time */
    uint32_t has_spawn_time;
    KilnEntity parent;  /* the entity's parent in the engine's entity record (0 = none) */
} KilnEntitySnapshot;

typedef struct KilnSpawnCleanup {
    uint32_t size;      /* set to sizeof(KilnSpawnCleanup) before calling */
    uint32_t destroyed; /* records whose entity was destroyed */
    uint32_t missing;   /* records whose entity was not in the world (dropped) */
    uint32_t kept;      /* records that did not match the filter */
} KilnSpawnCleanup;

typedef struct KilnSpawnApi {
    KilnServiceHeader header; /* { sizeof(KilnSpawnApi), KILN_SPAWN_VERSION } */

    /* tick. Spawns one entity; *out = its id. NOT_FOUND: unknown template; INVALID_ARGUMENT: bad position or request;
     * INTERNAL: the engine refused (kiln.log has the game's reason); UNAVAILABLE: the world is not running yet. */
    KilnResult(KILN_CALL* spawn)(const KilnSpawnRequest* req, KilnEntity* out);

    /* tick. Drops `amount` (1..65535) of item `item_id` (the game's ItemId = FNV-1a-32 over the item GUID bytes) as a
     * loose pickup at `position` (the engine's generic pickup with gravity; players collect it like loot). level 0 =
     * item default. Not checked against the item registry (look ids up with kiln.items). */
    KilnResult(KILN_CALL* spawn_item)(uint32_t item_id, uint32_t amount, KilnVec3 position, int32_t level,
                                      uint32_t flags, KilnStr tag, KilnStr origin, KilnEntity* out);

    /* tick. Destroys a non-player entity (ids 1..1023 are refused) and drops its tracked record if it has one.
     * NOT_FOUND: no such entity. */
    KilnResult(KILN_CALL* destroy)(KilnEntity entity);

    /* tick. Whether the entity exists, with its template and transform. NOT_FOUND if it does not exist. */
    KilnResult(KILN_CALL* entity_info)(KilnEntity entity, KilnEntitySnapshot* out);

    /* tick. Entities of one template (guid not all zero), or whose template name contains name_filter
     * (case-insensitive; empty = any), within radius metres of center (radius <= 0: anywhere), nearest first.
     * Writes up to capacity ids; *count = all matches. */
    KilnResult(KILN_CALL* find)(const KilnGuid* guid, KilnStr name_filter, KilnVec3 center, double radius,
                                KilnEntity* out, size_t capacity, size_t* count);

    /* ---- templates (thread-safe) ---- */
    KilnResult(KILN_CALL* template_find)(KilnStr name, KilnTemplateInfo* out); /* name, display name or GUID text */
    KilnResult(KILN_CALL* template_get)(const KilnGuid* guid, KilnTemplateInfo* out);
    size_t(KILN_CALL* template_count)(void);
    KilnResult(KILN_CALL* template_at)(size_t index, KilnTemplateInfo* out); /* 0..count-1, sorted by name */

    /* ---- tracking ---- */
    size_t(KILN_CALL* tracked_count)(void);                                  /* thread-safe */
    KilnResult(KILN_CALL* tracked_at)(size_t index, KilnTrackedEntity* out); /* thread-safe */
    /* tick. Destroys tracked entities: tag empty = all, else only that tag; origin empty = any, else only that
     * origin. Re-checks the world first; records whose entity is gone are dropped (counted in missing). */
    KilnResult(KILN_CALL* cleanup)(KilnStr tag, KilnStr origin, KilnSpawnCleanup* out);
    /* tick. Re-checks every record now (positions of live ones; re-finds missing ones). *live = live records.
     * Kiln also does this by itself every few seconds. */
    KilnResult(KILN_CALL* refresh)(uint32_t* live);
    /* thread-safe. The world the sidecar belongs to (world GUID from the save header, as text). */
    KilnResult(KILN_CALL* world_key)(char* buffer, size_t capacity, size_t* out_len);
    /* thread-safe. KILN_SPAWN_WORLD_*: spawning works only once the world runs (the server steps its world while it
     * still loads the save; the loader creates entities of its own then). */
    uint32_t(KILN_CALL* world_state)(void);

    /* ---- appended later in v1 (check header.size) ---- */
    /* thread-safe. KILN_SPAWN_CAP_* bits of this build. */
    uint32_t(KILN_CALL* capabilities)(void);
    /* since 0.2.0-dev.32 (the Gate; check header.size): spawn and destroy for `owner`, the same calls at once; the Gate's
     * records of worldState's spawn and destroy actions name the owner's mod (Conflicts; docs/kiln/services/
     * worldstate.md). The members above count under kiln.spawn itself. KILN_ERR_INVALID_ARGUMENT for owner 0. */
    KilnResult(KILN_CALL* spawn_by)(KilnOwner owner, const KilnSpawnRequest* req, KilnEntity* out);
    KilnResult(KILN_CALL* destroy_by)(KilnOwner owner, KilnEntity entity);
    /* since 0.2.0-dev.32.12 (check header.size). Any thread (kiln.items asks it inside the game's inventory commit).
     * Who made `entity` through kiln.spawn, checked against the entity under the id now. Every member above that creates
     * an entity (spawn, spawn_by, spawn_item, NO_TRACK and TRANSIENT included, the Gate's spawn action) keeps a record of
     * it: its owner and mod, and its spawn stamp. KILN_OK with state SPAWNED only when the record is of the running server
     * world and kiln.world's reads of the entity under the id now give the generation it had when it was made (when that
     * was read) and the SpawnTime it was made with. Tracked spawns keep Kiln's existing marker; NO_TRACK keeps ECS now (or
     * the caller's own SpawnTime) and requires a generation captured at creation. The record is rechecked after the reads
     * against concurrent reset, destroy or replacement. KILN_ERR_NOT_FOUND: NONE (no record) or GONE (the id names no
     * entity, or another one; the record is dropped). KILN_ERR_UNAVAILABLE: UNCHECKED (KILN_SPAWN_CAP_ORIGIN is off, or the
     * reads failed). KILN_ERR_INVALID_ARGUMENT: out NULL or out->size too small. Records are forgotten when the server
     * world stops or another starts, when Kiln destroys the entity, when kiln.spawn finds the entity gone (it looks every
     * few seconds), and past 32768 at once (the oldest first); none survives a restart (an entity loaded from the save has
     * none). */
    KilnResult(KILN_CALL* origin)(KilnEntity entity, KilnSpawnOrigin* out);
    /* Appended for mod API 0.2.47. Tick thread, same world/loading/format rules as spawn_item, but owned and with
     * an explicit rarity byte (0..255, never narrowed silently). The reflected pickup must expose rarity, even
     * for rarity 0: otherwise UNAVAILABLE, logged with a reason, no spawn. level follows the game's field width
     * as spawn_item does. Owner 0 is INVALID_ARGUMENT. out is cleared on refusal. No pointers into game memory. */
    KilnResult(KILN_CALL* spawn_item_ex)(KilnOwner owner, uint32_t item_id, uint32_t amount, KilnVec3 position,
        int32_t level, uint32_t rarity, uint32_t flags, KilnStr tag, KilnStr origin, KilnEntity* out);
    /* Appended: deterministic ownership for game-spawned entities (totems, projectiles, summons, skills, impacts).
     * Check capabilities() & KILN_SPAWN_CAP_OWNER before relying on hook capture.
     *
     * owner_player_of(entity, &out_player): resolves the transitive root player EntityId (1..1023) along recorded
     *   spawn/impact chains (any thread) and falls back to live ECS components when called on the tick thread.
     *   Writes 0 and returns KILN_ERR_NOT_FOUND when no owning player can be established.
     * spawner_of(entity, &out_spawner): writes the immediate spawning EntityId if known (else 0, KILN_ERR_NOT_FOUND).
     * owner_info(entity, &out): writes full provenance (source_kind, item_id, impact_id, program_id, skill_id, tmpl).
     * set_owner_listener(owner, fn, user): registers (fn != NULL) or unregisters (fn == NULL) a Pre listener for
     *   observed game-spawned entities belonging to a known spawner/owner. */
    KilnResult(KILN_CALL* owner_player_of)(KilnEntity entity, KilnEntity* out_player);
    KilnResult(KILN_CALL* spawner_of)(KilnEntity entity, KilnEntity* out_spawner);
    KilnResult(KILN_CALL* owner_info)(KilnEntity entity, KilnSpawnOwnerInfo* out);
    KilnResult(KILN_CALL* set_owner_listener)(KilnOwner owner, KilnSpawnOwnerListenerFn fn, void* user);
    /* Appended since 0.2.0-dev.32.37 (check header.size): the items a game-spawned entity was made with, from its
     * keen::ecs::ImpactItemConfig (or the actor spawn that made it, or its nearest recorded ancestor's): `used_item` the
     * used item (the weapon of a swing, the bow of an arrow, the staff of a spell, a tool, a thrown item, a perk's
     * carrier) and `ammo_item` its ammunition (the arrow, the spell; 0 without). Both ItemIds (FNV-1a-32 of the item GUID).
     * Any thread: the hook records only (no ECS read, no template lookup). KILN_ERR_NOT_FOUND (both 0): no record of this
     * world's session, or one made without items (a creature's attack, a save-loaded entity). Either pointer may be NULL. */
    KilnResult(KILN_CALL* owner_items)(KilnEntity entity, uint32_t* used_item, uint32_t* ammo_item);
} KilnSpawnApi;

/* world_state() */
enum {
    KILN_SPAWN_WORLD_NONE = 0,    /* no server world yet */
    KILN_SPAWN_WORLD_LOADING = 1, /* stepping, but the save is still loading: spawn returns KILN_ERR_UNAVAILABLE */
    KILN_SPAWN_WORLD_RUNNING = 2, /* "[game_server] Switching state from LoadEcsScene to Run" was logged */
};

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
#define KILN_SPAWN_ASSERT static_assert
#else
#define KILN_SPAWN_ASSERT _Static_assert
#endif
KILN_SPAWN_ASSERT(sizeof(KilnSpawnOrigin) == 96 && offsetof(KilnSpawnOrigin, owner) == 8 && offsetof(KilnSpawnOrigin, stamp) == 16 &&
                      offsetof(KilnSpawnOrigin, flags) == 24 && offsetof(KilnSpawnOrigin, mod) == 32,
                  "KilnSpawnOrigin layout");
KILN_SPAWN_ASSERT(sizeof(KilnSpawnOwnerInfo) == 200 && offsetof(KilnSpawnOwnerInfo, tmpl) == 48 &&
                      offsetof(KilnSpawnOwnerInfo, step) == 64 && offsetof(KilnSpawnOwnerInfo, template_name) == 72,
                  "KilnSpawnOwnerInfo layout");
KILN_SPAWN_ASSERT(sizeof(KilnSpawnOwnerEvent) == 200 && offsetof(KilnSpawnOwnerEvent, tmpl) == 48 &&
                      offsetof(KilnSpawnOwnerEvent, step) == 64 && offsetof(KilnSpawnOwnerEvent, template_name) == 72,
                  "KilnSpawnOwnerEvent layout");
KILN_SPAWN_ASSERT(sizeof(void*) != 8 || (offsetof(KilnSpawnApi, spawn_by) == 136 && offsetof(KilnSpawnApi, origin) == 152 &&
                                         offsetof(KilnSpawnApi, spawn_item_ex) == 160 && offsetof(KilnSpawnApi, owner_player_of) == 168 &&
                                         offsetof(KilnSpawnApi, spawner_of) == 176 && offsetof(KilnSpawnApi, owner_info) == 184 &&
                                         offsetof(KilnSpawnApi, set_owner_listener) == 192 && offsetof(KilnSpawnApi, owner_items) == 200 &&
                                         sizeof(KilnSpawnApi) == 208),
                  "KilnSpawnApi trailing layout");
#undef KILN_SPAWN_ASSERT
#endif
