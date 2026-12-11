/* SPDX-License-Identifier: MIT
 * kiln.items.client v3 (v1 since 0.2.0-dev.32.13, equips since 0.2.0-dev.32.33, storage cells since 0.2.0-dev.32.37;
 * kiln-items.dll): a game client's own view of inventories, and the local player's item moves and equips sent the way
 * the game's inventory and chest windows send them. For a player who joined someone else's world, on any server (a Kiln
 * server or a vanilla one): the server checks and performs every move and equip as the player's own. Managed face:
 * Kiln.ClientItems (Kiln.Items); v3's storage cells: Kiln.Items' PlayerStorageMirror.
 * docs/kiln/services/items.md "From a joined client".
 *
 * Credit: GreeneyeDS's MIT mods Quick Deposit (enshrouded-quick-deposit) and Find (find-enshrouded) found the game's
 * client request path and its command layout; Kiln reads every value per build (sigdb client.d/client-item-moves.json,
 * kiln.types by name) instead of compiling them in.
 *
 * Reads (the client world, on its thread: the game's main thread, e.g. a kiln.client tick or a UI callback). What the
 * client holds of the world the server sends it: the inventories near the player as the game replicates them, not the
 * server's. They work wherever a client world runs (a host's own client world too) and kiln.items' reads resolved
 * (capability items.client_reads). Shapes are kiln.items' own (KilnItemsInventory, KilnItemsSlot, KILN_ITEMS_FIND_*):
 *   read             one entity's inventory, as kiln.items read() (slot.reserved is always 0: no item stamps for the
 *                    client world's items)
 *   find_inventories entities with an initialized inventory matching KILN_ITEMS_FIND_CONTAINERS / PLAYERS / NPCS /
 *                    NONEMPTY (0 = all of those); player storages (KILN_ITEMS_FIND_PLAYER_STORAGE) are not in a client
 *                    world: KILN_ERR_INVALID_ARGUMENT
 *   container_name   a renamed container's name, from the client world's CustomPlayerStringsSystem; KILN_ERR_UNAVAILABLE
 *                    where the client world has no such table
 *   position         the entity's CurrentTransform position in metres
 * Refusals: KILN_ERR_INVALID_ARGUMENT, KILN_ERR_UNAVAILABLE (a dedicated server, safe idle, items.client_reads off, no
 * client world now), KILN_ERR_WRONG_THREAD (not the client world's thread), KILN_ERR_NOT_FOUND (no such entity, no
 * inventory, no name, no transform), KILN_ERR_BUFFER_TOO_SMALL (as kiln.items), KILN_ERR_INTERNAL (a read faulted).
 *
 * Moves (any thread; capability items.client_moves). One move is one TransferItemToInventory request of the local
 * player: the game client's UI command loop runs once a frame on the main thread; at its start Kiln hands at most one
 * queued move to the game's UI dispatcher as the same command the inventory windows build. The game turns it into a
 * TransferItemToInventoryEvent in the client world, its input writer into the local player's input, and the server runs
 * it as the player's own drag, split or deposit: ownership, range, locks and room are the server's to check, and it
 * changes nothing it refuses. Kiln never writes an inventory here.
 *   - Pacing: one move per KILN_ITEMS_CLIENT_GAP_MS and per two client steps (the input carries one transfer at a time:
 *     two in one step would lose the first). A queue of a few dozen moves takes seconds.
 *   - Nothing comes back from the server for a move: SENT says the game took the command, not that the server moved
 *     anything. Read the inventories again (the client's copy updates when the server's change reaches it, typically
 *     within a second) to see what happened.
 *   - The move's fields are the game's own (the request the server parses, Kiln.Items' ClientTransfer): a slot is the
 *     8-slot inventory (page) entity and its index, as KilnSlotId (KILN_SLOT_ID; the ids kiln.items.client read()
 *     returns); an entity field names a whole inventory owner (the local player, a chest). Quick Deposit's two shapes:
 *     one stack, slot to slot (source_slot, target_slot, AMOUNT_ALL or AMOUNT_COUNT with count; entities 0); the quick
 *     stack (source = the local player, target = a chest, flag REFILL_STACKS, AMOUNT_ALL, slots 0), whose stacks the
 *     server picks (docs/re/items.md section 13). The other amounts and flags are passed to the game as they are.
 *   - Lazy: nothing is hooked before the first submit (the first submit of the process may take a few milliseconds).
 *
 * Move life (move_status().state):
 *   QUEUED     waiting for the next send (a frame of the UI loop, the pacing above); TIMEOUT after
 *              KILN_ITEMS_CLIENT_QUEUE_MS
 *   SENT       final: handed to the game's dispatcher in client world step `step`; the server decides
 *   CANCELLED  final: cancel() while queued, or its owner went (a mod unloaded)
 *   TIMEOUT    final: still queued after KILN_ITEMS_CLIENT_QUEUE_MS (the UI loop did not run: a loading screen)
 *   DROPPED    final: its client world stopped, the session changed, the local player went away, or the game's path
 *              faulted (moves are then off until the game restarts; capability items.client_moves says why)
 *
 * Refusals of submit, in order: KILN_ERR_INVALID_ARGUMENT (no move or no out, a short record, owner 0); KILN_ERR_REVOKED;
 * KILN_ERR_UNAVAILABLE (a dedicated server, safe idle, items.client_moves off on this build: a sigdb name, the command
 * id in the dispatcher's tables, or the event's layout against the build's reflection; or the hook could not be
 * installed); KILN_ERR_INVALID_ARGUMENT (a field outside its rule below, or a flag this build's reflection does not
 * name); KILN_ITEMS_CLIENT_ERR_STALE (no live client world or no local player, or expected_session names another);
 * KILN_ITEMS_CLIENT_ERR_BUSY (KILN_ITEMS_CLIENT_MAX_QUEUED moves are queued).
 */
#ifndef KILN_ITEMS_CLIENT_H
#define KILN_ITEMS_CLIENT_H
#include "../kiln_api.h"
#include "kiln_items.h"
#ifdef __cplusplus
extern "C" {
#endif

#define KILN_ITEMS_CLIENT_SERVICE "kiln.items.client"
#define KILN_ITEMS_CLIENT_VERSION 3u
#define KILN_ITEMS_CLIENT_API_V1_SIZE 72u
#define KILN_ITEMS_CLIENT_API_V2_SIZE 96u
#define KILN_ITEMS_CLIENT_MAX_STORAGE_CELLS 4u /* storage_cells: ranged weapon, arrow, spell, bait */

#define KILN_ITEMS_CLIENT_GAP_MS 100u      /* at least this long between two sends (Quick Deposit's pace) */
#define KILN_ITEMS_CLIENT_GAP_STEPS 2u     /* and at least this many client world steps */
#define KILN_ITEMS_CLIENT_QUEUE_MS 10000u  /* a move still queued after this long ends TIMEOUT */
#define KILN_ITEMS_CLIENT_MAX_QUEUED 256u  /* moves queued at once, all owners */

/* KilnItemsClientMove.amount: keen::InventoryActionType by name (One, Half, All, CustomAmount, Destroy) */
enum {
    KILN_ITEMS_CLIENT_AMOUNT_ONE = 0,     /* one item of the source stack */
    KILN_ITEMS_CLIENT_AMOUNT_HALF = 1,    /* half of it */
    KILN_ITEMS_CLIENT_AMOUNT_ALL = 2,     /* the whole stack (with an entity source: every stack the flag selects) */
    KILN_ITEMS_CLIENT_AMOUNT_COUNT = 3,   /* `count` items (a split; the game's CustomAmount) */
    KILN_ITEMS_CLIENT_AMOUNT_DESTROY = 4, /* the game's Destroy: the server destroys the source's items instead */
};

/* KilnItemsClientMove.flag: one keen::ecs::TransferItemToInventoryFlag by name, or none (the command carries one) */
enum {
    KILN_ITEMS_CLIENT_FLAG_NONE = 0,
    KILN_ITEMS_CLIENT_FLAG_REFILL_STACKS = 1,   /* RefillStacks: the quick stack (the R key held; Quick Deposit's deposit) */
    KILN_ITEMS_CLIENT_FLAG_MOVE_ALL_STACKS = 2, /* MoveAllStacks: the move all */
    KILN_ITEMS_CLIENT_FLAG_TO_ACTIONBAR = 3,    /* ToActionbar */
    KILN_ITEMS_CLIENT_FLAG_TO_BACKPACK = 4,     /* ToBackpack */
    KILN_ITEMS_CLIENT_FLAG_GIFTING = 5,         /* Gifting */
};

/* KilnItemsClientMoveStatus.state */
enum {
    KILN_ITEMS_CLIENT_MOVE_UNKNOWN = 0, /* not one of the caller's recent moves (the last KILN_ITEMS_CLIENT_MAX_KEPT) */
    KILN_ITEMS_CLIENT_MOVE_QUEUED = 1,
    KILN_ITEMS_CLIENT_MOVE_SENT = 2,
    KILN_ITEMS_CLIENT_MOVE_CANCELLED = 3,
    KILN_ITEMS_CLIENT_MOVE_TIMEOUT = 4,
    KILN_ITEMS_CLIENT_MOVE_DROPPED = 5,
};
#define KILN_ITEMS_CLIENT_MAX_KEPT 1024u /* finished moves remembered for move_status, all owners */

#define KILN_ITEMS_CLIENT_ERR_BUSY 200  /* KILN_ITEMS_CLIENT_MAX_QUEUED moves are queued */
#define KILN_ITEMS_CLIENT_ERR_STALE 201 /* no live client world or local player, or expected_session is not its session */

typedef struct KilnItemsClientMove {
    uint32_t size;          /* set by the caller: sizeof(KilnItemsClientMove) */
    uint32_t amount;        /* KILN_ITEMS_CLIENT_AMOUNT_* */
    KilnSlotId source_slot; /* the slot to take from (KILN_SLOT_ID: entity and index, nothing above bit 39), or 0 */
    KilnSlotId target_slot; /* the slot to put into, or 0 (the game picks within `target`) */
    KilnEntity source;      /* the inventory owner to take from, or 0; source or source_slot must be set */
    KilnEntity target;      /* the inventory owner to put into, or 0; target or target_slot must be set */
    uint32_t count;         /* AMOUNT_COUNT: 1..65535; 0 otherwise */
    uint32_t flag;          /* KILN_ITEMS_CLIENT_FLAG_* */
} KilnItemsClientMove;

typedef struct KilnItemsClientStatus {
    uint32_t size;     /* set by the caller: sizeof(KilnItemsClientStatus) */
    uint8_t reads;     /* the reads work (items.client_reads) */
    uint8_t moves;     /* the move path resolved and checked out (items.client_moves); a fault turns it off */
    uint8_t world;     /* a client world is live */
    uint8_t hooked;    /* the UI loop is hooked (after the first submit) */
    uint32_t queued;   /* moves waiting, all owners */
    uint32_t command;  /* the game's transfer command id on this build (0 while moves are off) */
    uint64_t sent;     /* moves handed to the game since the game started */
    char detail[160];  /* why moves (or reads) are off, or what the last drop was; "" when nothing is wrong */
} KilnItemsClientStatus;

typedef struct KilnItemsClientMoveStatus {
    uint32_t size;            /* set by the caller: sizeof(KilnItemsClientMoveStatus) */
    uint32_t state;           /* KILN_ITEMS_CLIENT_MOVE_* */
    uint64_t age_ms;          /* since submit */
    uint64_t step;            /* SENT: the client world step it was sent in (kiln.client's client_steps); else 0 */
    KilnItemsClientMove move; /* a copy of the move (zero for UNKNOWN) */
} KilnItemsClientMoveStatus;

/* ---- v2 equips (since 0.2.0-dev.32.33; capability items.client_equip) ---- */

#define KILN_ITEMS_CLIENT_EQUIP_COUNT 20u /* VanityHead (0) .. Backpack (19), matching Kiln.EquipmentSlot */

/* KilnItemsClientEquip.slot: 0..19 matching Kiln.EquipmentSlot; mapped by name against keen::EquipmentSlot in kiln.types. */
enum {
    KILN_ITEMS_CLIENT_EQUIP_VANITY_HEAD = 0,
    KILN_ITEMS_CLIENT_EQUIP_VANITY_UPPER_BODY = 1,
    KILN_ITEMS_CLIENT_EQUIP_VANITY_ARMS = 2,
    KILN_ITEMS_CLIENT_EQUIP_VANITY_LOWER_BODY = 3,
    KILN_ITEMS_CLIENT_EQUIP_VANITY_FEET = 4,
    KILN_ITEMS_CLIENT_EQUIP_ARMOUR_HEAD = 5,
    KILN_ITEMS_CLIENT_EQUIP_ARMOUR_UPPER_BODY = 6,
    KILN_ITEMS_CLIENT_EQUIP_ARMOUR_ARMS = 7,
    KILN_ITEMS_CLIENT_EQUIP_ARMOUR_LOWER_BODY = 8,
    KILN_ITEMS_CLIENT_EQUIP_ARMOUR_FEET = 9,
    KILN_ITEMS_CLIENT_EQUIP_RING0 = 10,
    KILN_ITEMS_CLIENT_EQUIP_RING1 = 11,
    KILN_ITEMS_CLIENT_EQUIP_RANGED_WEAPON = 12,
    KILN_ITEMS_CLIENT_EQUIP_SHIELD = 13,
    KILN_ITEMS_CLIENT_EQUIP_ARROW = 14,
    KILN_ITEMS_CLIENT_EQUIP_SPELL = 15,
    KILN_ITEMS_CLIENT_EQUIP_FISHING_BAIT = 16,
    KILN_ITEMS_CLIENT_EQUIP_HOOK_SHOT = 17,
    KILN_ITEMS_CLIENT_EQUIP_GLIDER = 18,
    KILN_ITEMS_CLIENT_EQUIP_BACKPACK = 19,
};

typedef struct KilnItemsClientEquip {
    uint32_t size;      /* set by the caller: sizeof(KilnItemsClientEquip) */
    uint32_t reserved;  /* 0 */
    KilnSlotId from;    /* source slot holding the item or spell/arrow (KILN_SLOT_ID: entity and index, nothing above bit 39) */
    uint32_t slot;      /* KILN_ITEMS_CLIENT_EQUIP_* (0..19) */
    uint32_t reserved2; /* 0 */
} KilnItemsClientEquip;

typedef struct KilnItemsClientEquipStatus {
    uint32_t size;              /* set by the caller: sizeof(KilnItemsClientEquipStatus) */
    uint32_t state;             /* KILN_ITEMS_CLIENT_MOVE_* */
    uint64_t age_ms;
    uint64_t step;
    KilnItemsClientEquip equip; /* a copy of the equip (zero for UNKNOWN) */
} KilnItemsClientEquipStatus;

typedef struct KilnItemsClientStatus2 {
    uint32_t size;          /* set by the caller: sizeof(KilnItemsClientStatus2) */
    uint8_t equips;         /* the equip path resolved and checked out (items.client_equip); a fault turns it off */
    uint8_t reserved[3];    /* 0 */
    uint32_t equip_command; /* the game's equip command id on this build (0 while equips are off) */
    uint32_t equip_queued;  /* equips waiting, all owners */
    uint64_t equips_sent;   /* equips handed to the game since the game started */
    char detail[160];       /* why equips are off, or what the last drop was; "" when nothing is wrong */
} KilnItemsClientStatus2;

/* v3 (since 0.2.0-dev.32.37, GitHub #186): the local player's equipment slots that select a cell of one of their
 * player storages (Items.Equip with EquipOptions.InPlace), as the server announces them over kiln:storage. A storage
 * page is a server entity the player's game never holds, so the game's own lookup of the selected item
 * (items.equippedInstance: the arrow or spell a bow or staff charges and fires with) finds nothing on the player's game
 * and the cast builder takes no charge or draw time. kiln.items fills that lookup's result from these cells only where
 * the calling world holds no such page (the game's answer is all zero) and the slot's selection there names exactly the
 * announced cell. */
typedef struct KilnItemsClientStorageCell {
    uint64_t slot;          /* KILN_SLOT_ID(page entity, index) the equipment slot selects; never 0 */
    uint32_t item;          /* the item in that cell; never 0 */
    uint8_t equipment_slot; /* keen::EquipmentSlot: 12 ranged weapon, 14 arrow, 15 spell, 16 fishing bait */
    uint8_t reserved[3];    /* 0 */
} KilnItemsClientStorageCell;

typedef struct KilnItemsClientApi {
    KilnServiceHeader header; /* { sizeof(KilnItemsClientApi), KILN_ITEMS_CLIENT_VERSION } */
    /* Any thread. */
    KilnResult(KILN_CALL* status)(KilnItemsClientStatus* out);
    /* The reads: the client world's thread. */
    KilnResult(KILN_CALL* read)(KilnEntity entity, KilnItemsInventory* info, KilnItemsSlot* slots, uint32_t capacity,
                                uint32_t* out_count);
    KilnResult(KILN_CALL* find_inventories)(uint32_t flags, KilnEntity* out, uint32_t capacity, uint32_t* out_count);
    /* KILN_OK: the name in buf (NUL-terminated, cut to capacity - 1), *out_len its full length. */
    KilnResult(KILN_CALL* container_name)(KilnEntity entity, char* buf, uint32_t capacity, uint32_t* out_len);
    KilnResult(KILN_CALL* position)(KilnEntity entity, KilnVec3* out);
    /* The moves: any thread; none waits for the game. Queues one move for the live client session (`expected_session`
     * 0, or KilnClientState.client_session). *move_id: its id, never 0. Refusals above. */
    KilnResult(KILN_CALL* submit)(KilnOwner owner, uint64_t expected_session, const KilnItemsClientMove* move,
                                  uint32_t* move_id);
    /* A copy of one of the caller's moves; UNKNOWN for an equip id, an id of another owner or one no longer kept. */
    KilnResult(KILN_CALL* move_status)(KilnOwner owner, uint32_t move_id, KilnItemsClientMoveStatus* out);
    /* *cancelled 1 when the caller's move or equip was still QUEUED (now CANCELLED); 0 otherwise (a SENT command cannot
     * be called back). */
    KilnResult(KILN_CALL* cancel)(KilnOwner owner, uint32_t move_id, uint32_t* cancelled);
    /* ---- v2, since 0.2.0-dev.32.33 (check header.size >= sizeof(KilnItemsClientApi) before reading): equips ---- */
    /* Any thread. */
    KilnResult(KILN_CALL* status2)(KilnItemsClientStatus2* out);
    /* The equips: any thread; none waits for the game. Shares the UI queue and pacing with submit(); cancel() cancels a
     * queued equip id too. *equip_id: its id, never 0. */
    KilnResult(KILN_CALL* submit_equip)(KilnOwner owner, uint64_t expected_session,
                                        const KilnItemsClientEquip* equip, uint32_t* equip_id);
    /* A copy of one of the caller's equips; UNKNOWN for a move id, another owner's id, or one no longer kept. */
    KilnResult(KILN_CALL* equip_status)(KilnOwner owner, uint32_t equip_id, KilnItemsClientEquipStatus* out);
    /* ---- v3, since 0.2.0-dev.32.37 (check header.size >= sizeof(KilnItemsClientApi) before reading) ---- */
    /* Replaces the announced storage cells (count 0 clears them). Any thread; the game's lookup reads them on its job
     * workers without a lock. The first non-empty call places the after-hook on items.equippedInstance.
     * INVALID_ARGUMENT: count above KILN_ITEMS_CLIENT_MAX_STORAGE_CELLS, cells NULL with a count, a slot or item 0, an
     * equipment slot other than 12, 14, 15 or 16, reserved bytes not 0, or one equipment slot twice. UNAVAILABLE (the
     * cells are not kept): not a game client, items.storage.ammo_lookup is off on this build, kiln.types is not loaded
     * yet (a later call tries again), or the build's reflection differs from the layouts the fill reads and writes
     * (keen::ItemInstanceInfo, SlotSelection.equipment, the four keen::EquipmentSlot values). */
    KilnResult(KILN_CALL* storage_cells)(const KilnItemsClientStorageCell* cells, uint32_t count);
} KilnItemsClientApi;

#ifdef __cplusplus
}
static_assert(sizeof(KilnItemsClientMove) == 40, "KilnItemsClientMove layout");
static_assert(sizeof(KilnItemsClientStatus) == 184, "KilnItemsClientStatus layout");
static_assert(sizeof(KilnItemsClientMoveStatus) == 64, "KilnItemsClientMoveStatus layout");
static_assert(sizeof(KilnItemsClientEquip) == 24, "KilnItemsClientEquip layout");
static_assert(sizeof(KilnItemsClientEquipStatus) == 48, "KilnItemsClientEquipStatus layout");
static_assert(sizeof(KilnItemsClientStatus2) == 184, "KilnItemsClientStatus2 layout");
static_assert(sizeof(KilnItemsClientStorageCell) == 16, "KilnItemsClientStorageCell layout");
static_assert(sizeof(KilnItemsClientApi) == 104, "KilnItemsClientApi layout");
#endif
#endif
