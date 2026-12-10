// SPDX-License-Identifier: MIT
// gate: binder localUi (the game's own UI kiln.ui.entityscreens selects a screen in on this client: the local player's
// play data (the screen's target, its crafting workshop, the HUD screen) inside the game's player-UI update, beside
// kiln.ui.values and its siblings: the client-owned kind localUi, schema/registry/localUi.json; a request is kept with
// its owner and nothing of it reaches another player; DESIGN 8.1 G15)
// kiln.ui.entityscreens v4 (abi/services/kiln_ui_entity_screens.h, v1 since 0.2.0-dev.32.2, v2 since 0.2.0-dev.32.3; EMBER
// #14d): a game screen about an entity for the local player: an NPC's crafting screen (HudScreenType 27, NpcCrafting) or a
// crafting station's (25, StationBasedCrafting); since v2 a storage chest (22), a factory (28) or a Flame Altar (12),
// each only after the server's yes (kiln.ui.entitycheck, asked through the link Kiln.Ui sets); since v4
// (0.2.0-dev.32.17) the altar's subpages (13..17, each the build's by name inside the altar UI's own range of its pages:
// sigdb feature ui.entity_screens.altar_pages), as the altar, and the crafting kinds asked to the server too where one
// can check them (else opened on the client's own checks as before: F_UNCHECKED). Evidence:
// sigdb/symbols/client.d/ui-entity-screens.json (client 26430625, static analysis; native/services/ui/tests/
// ui_entity_screens_sigdb_test.py and ui_entity_screens_v2_sigdb_test.py), the research answers r14cd part d and r14d2,
// docs/re/game-ui.md "Entity screens v2".
//
// What the game does (client 26430625): its player-UI update (void(iterator), once per iterated entity, rsi = that
// entity's play data) handles the screen events first: OpenHudScreenEvent {player, interaction host, screen} for the
// iterated player stores the host as play.target and calls the HUD screen setter (play, screen); an accepted interaction
// stores its host as play.target and clears play.workshop. Right after those loops (the merge point) the update goes on:
// play.entity = the iterated entity; when play.target is set, play.workshop = the target's ClientCraftingInteraction
// .workshopId (a target without that component leaves play.workshop as it was); then the target is cleared on the
// InGame HUD (and a few others) or when the entity is gone. The UI frame's HUD dispatcher draws 25 and 27 with the
// crafting builder for play.workshop when play.target and play.workshop are set, else it goes back to the InGame HUD.
//
//   mid  ui/EntityScreenMerge   the update's merge point (player_ui+0x5f2, 0x2b8a22): rsi = the play data. For the local
//                               player's play data (play.entity = kiln.client's local player) the request at the head is
//                               asked here: play.workshop = 0 (a stale workshop is never paired with the new target),
//                               play.target = the entity, then the setter(play, screen); the rest of the update reads
//                               the entity's workshop itself. In a later update of that play data, after a UI frame,
//                               the request is looked at: OPENED when screen, target and a workshop are there and (the
//                               two crafting kinds, kiln#179) kiln.ui saw the game's crafting-menu builder draw that
//                               workshop in a UI frame after the ask; a crafting screen the game left up undrawn is put
//                               back (the setter with InGame; not a screen that was already up before the ask) and
//                               answered NOT_OPENED. The hook reads rsi and changes no register.
//   mid  ui/EntityNpcGate       (NPC_CRAFTING only, feature ui.entity_screens.npc; kiln#179) the game's NPC window (called
//                               by PlayStateUi every UI frame; the only caller that has the HUD dispatcher draw HUD 27,
//                               which it draws for mode 2 only) draws HUD 27 only when the UI's record of the previous
//                               HUD screen is NpcDialog: the game's own path is dialog first, then crafting. At the
//                               window's gate (r15 = the UI's play data, rcx = that record, which the UI's HUD tracker
//                               keeps and writes only when the HUD changes) Kiln marks its asked NPC request's screen as
//                               one that came from the dialog (writes NpcDialog, the value the gate compares with, into
//                               the record) when, at the window's first run after the ask, the play data shows HUD 27
//                               with the request's target (else nothing; either way that request's mark is spent). The
//                               game's NPC window then draws it as for the player's own: its dispatcher call, NpcCase,
//                               the crafting menu. No other register or byte is changed.
//   call ui/EntityScreenSetter  the game's HUD screen setter (0x1221d00): void(play, HudScreenType), a leaf that writes
//                               only the current and return screen bytes; called under a structured-exception guard.
//   tick kiln.ui's UI tick      after the game's UI frame: installs the hook (first use only schedules it), asks the
//                               server about a v2 head request through the link, counts the bounded waits, and
//                               delivers every end once, outside the game's update and drawing.
//
// v2 (chest 22, factory 28, altar 12): the head request is asked to the server first (link ask; answer() brings its yes or
// its refusal; no link or no server: SERVER_MISSING; no answer in KILN_UI_ENTITY_SCREENS_SERVER_FRAMES: NOT_CONFIRMED).
// After a yes it goes through the same seam, only while the yes is fresh (KILN_UI_ENTITY_SCREENS_YES_MS from the
// question) and the client's own view of the press rules agrees (client_view(), read in the same update just before the
// seam writes: offered, the lock's permission, a required item used; a disagreement waits, bounded). A factory is
// refused before asking the game when play+base_valid is 0 (the local player stands in no base: the game finds the
// factory row only inside the station's base). The look reads what
// the game's drawers read: chest = HUD 22, the target and both models in play+models (count, stride: the target's and
// play.entity's, ChestWindow's own two lookups; tested before the HUD, as the game's queued close may have reset it);
// factory = the chest test with HUD 28 plus the row play+row (none: the game left HUD 28 up empty, so Kiln calls the
// setter with 1, the game's own back, and answers NOT_IN_STATION_BASE); altar = HUD 12, the target, play+base and
// play+level (the altar UI's own gate).
//
// v4: an altar page (ALTAR_UPGRADE .. ALTAR_ITEM_PICKUP) is opened and looked at as the altar (the altar UI draws every
// page with the same gate: play+base and play+level of the target), with the page's own HUD. The crafting kinds are
// asked to the server when the link is there (Kiln.Ui reports "not sent" only with no checking channel): a refusal
// ends NOT_OPENED with the server's why, a yes opens within YES_MS as v2's. Only no link or a successful "not sent"
// opens on the client's own checks as before (F_UNCHECKED). A link fault or a server unable to check cannot enable
// that fallback. The result's flags say which (F_CONFIRMED, F_UNCHECKED).
//
// No game pointer is kept: a request remembers the play data's address only to recognize the same play data in a later
// update (compared, never read), and only within the client session it was asked in.
//
// Fail safe: a server, a client build this was not measured on (the sigdb qualification of ui.entity_screens and of
// each v2 kind: the builds and every value measured on each, data checked by sigdb::qualified), a feature, symbol or
// constant that did not resolve (or a constant that is not its build's measured value),
// or a refused hook leave it off (status says why, the row ui.entity_screens is reported off, request answers
// UNAVAILABLE, requests queued before a refused install end UNAVAILABLE). A fault of the setter or a write turns it off
// for the session: every request ends FAILED, the game's update goes on, Kiln never calls or writes again.
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "ui_values_internal.h"
#include "game_functions/ui.g.h"

namespace kiln::uivalues {
namespace entscreens {

constexpr const char* kRow = "ui.entity_screens";
// The client builds the open path (the merge point, the setter, the play data's fields, the dispatcher's needs) was
// measured on, with the values measured on each, are the sigdb qualification of ui.entity_screens (and of each v2 kind)
// (clients 26430625 and, since 0.2.0-dev.32.6, 27054636). Matching signatures alone do not qualify another build,
// whatever the pattern policy.
constexpr const char* kMergeLabel = "ui.entity_screens/PlayerUiMerge";
// keen::HudScreenType: the screens are the running build's, by name (kiln.types; since 0.2.0-dev.32.16 no number of
// Kiln's): NoUi (PlayStateUi draws nothing), the two crafting screens, v2's chest, factory and altar
// (ui_entity_screens_sigdb_test.py and ui_entity_screens_v2_sigdb_test.py decode each from the game's code and check it
// is the reflection's value of the name on every client). 0 is the play data's HUD byte before any screen; 1 (InGame) is
// the setter's back, restoring the return screen (ui/EntityScreenSetter's pattern pins both).
constexpr uint8_t kHudNone = 0, kHudInGame = 1;
constexpr const char* kHudNoUiName = "NoUi";
constexpr const char* kHudNames[] = {nullptr,           "NpcCrafting",     "StationBasedCrafting", "StorageChest",
                                     "FactoryCrafting", "FlameAltar",      "AltarUpgrade",         "FlameUpgrade",
                                     "AltarDeactivate", "AltarReskill",    "AltarItemPickup"};  // by KILN_UI_ENTITY_SCREEN_* (1..10)
static_assert(KILN_UI_ENTITY_SCREEN_NPC_CRAFTING == 1 && KILN_UI_ENTITY_SCREEN_STATION_CRAFTING == 2 &&
              KILN_UI_ENTITY_SCREEN_STORAGE_CHEST == 3 && KILN_UI_ENTITY_SCREEN_FACTORY == 4 &&
              KILN_UI_ENTITY_SCREEN_FLAME_ALTAR == 5 && KILN_UI_ENTITY_SCREEN_ALTAR_UPGRADE == 6 &&
              KILN_UI_ENTITY_SCREEN_FLAME_UPGRADE == 7 && KILN_UI_ENTITY_SCREEN_ALTAR_DEACTIVATE == 8 &&
              KILN_UI_ENTITY_SCREEN_ALTAR_RESKILL == 9 && KILN_UI_ENTITY_SCREEN_ALTAR_ITEM_PICKUP == 10);
// The play data's fields, as sigdb captures them; a value that is not the running build's measured one (the
// qualification) refuses (a wrong but readable field cannot be told apart at run time).
constexpr const char* kFields[] = {"ui/entity_screens.target", "ui/entity_screens.workshop", "ui/entity_screens.hud",
                                   "ui/entity_screens.entity"};
// NPC crafting (kiln#179): the game's NPC window and its gate, an independent feature (ui.entity_screens.npc). Its
// constants, each its build's measured value: play.hud as the window reads it (must be ui.entity_screens' hud), the
// NpcCrafting and NpcDialog numbers the gate compares with (NpcCrafting must be Kiln's), and the UI record's offsets
// (the window's and the HUD tracker's; evidence, not used here: Kiln writes through the window's own register). The
// window's dispatcher call (the only one with mode 2) must be the HUD dispatcher ui.entity_screens resolved.
constexpr const char* kNpcRow = "ui.entity_screens.npc";
constexpr const char* kNpcGateLabel = "ui.entity_screens/NpcWindowGate";
constexpr const char* kNpcFields[] = {"ui/entity_npc.hud", "ui/entity_npc.npc", "ui/entity_npc.dialog",
                                      "ui/entity_npc.prev", "ui/entity_npc.tracked_prev"};
// The two crafting kinds are answered from kiln.ui's view of the game's crafting menu (its hook on the menu builder,
// sigdb feature ui.crafting): the model the screen draws from.
constexpr const char* kCraftingRow = "ui.crafting";
// kiln.ui reports a crafting menu for kMenuFrames UI frames after its builder last ran (native/services/ui/game.cpp
// after_frame): a menu of the screen's workshop that kiln.ui still showed at the ask may be that older one until
// kMenuFrames frames after the ask (review-npc-craft-179). A look waits at most kModelWait UI frames after the ask for
// kiln.ui's screen of a frame that can show this request's menu (its frame counter moves once per UI frame, as this
// service's UI tick): kiln.ui without a screen, or one that does not move, answers NO_CRAFTING_MENU (the screen put
// back) well within KILN_UI_ENTITY_SCREENS_FRAMES.
constexpr uint64_t kMenuFrames = 3;  // not a game value: kiln.ui's own debounce
constexpr uint32_t kModelWait = 8;   // not a game value: Kiln's own bound

// v2: each kind's own fields (an independent sigdb feature each; a factory needs the chest's too)
constexpr const char* kChestRow = "ui.entity_screens.chest";
constexpr const char* kFactoryRow = "ui.entity_screens.factory";
constexpr const char* kAltarRow = "ui.entity_screens.altar";
constexpr const char* kChestFields[] = {"ui/entity_chest.target", "ui/entity_chest.models", "ui/entity_chest.count",
                                        "ui/entity_chest.stride", "ui/entity_chest.entity"};
constexpr const char* kFactoryFields[] = {"ui/entity_factory.row", "ui/entity_factory.base_valid"};
constexpr const char* kAltarFields[] = {"ui/entity_altar.hud", "ui/entity_altar.level", "ui/entity_altar.base"};
// v4 (0.2.0-dev.32.17): the altar's subpages. The altar UI draws a page whose HUD h passes its own range test
// (uint8_t)(h + pages_from) <= pages_span (lea eax,[rcx+pages_from]; cmp al,pages_span; jbe): each page kind's screen
// (kiln.types, by name) must pass it on the running build, else that page stays off.
constexpr const char* kAltarPagesRow = "ui.entity_screens.altar_pages";
constexpr const char* kAltarPagesFields[] = {"ui/entity_altar.pages_from", "ui/entity_altar.pages_span"};
// A captured call or exit and its body-pinned twin must be one address (the sigdb fragment's comment).
struct Twin {
    const char *body, *capture;
};
constexpr Twin kChestTwins[] = {{"ui/EntityChestWindow", "ui/EntityChestCasesCallee"},
                                {"ui/EntityChestRefusal", "ui/EntityChestModelsExit"}};
constexpr Twin kFactoryTwins[] = {{"ui/EntityFactorySilent", "ui/EntityFactoryRowExit"}};
constexpr Twin kAltarTwins[] = {{"ui/EntityAltarRefusal", "ui/EntityAltarGateExit"}};
constexpr uint64_t kModelsMax = 256;  // models looked at (the game keeps the player's, the target's and a few more)
// v2: the client's own view of the press rules, checked again at the open (review-es2): every v2 kind needs it. The
// player-UI update itself reads these (client 26430625's program catalog: player_ui reads ClientInteractionOffer and
// ClientInteractionLock, the InteractionLock template and BasicPlayerInfos, and calls PlayerPermissions for the local
// player); the layouts are the reflection catalog's (ui_entity_screens_v2_sigdb_test.py checks every value below).
constexpr const char* kViewRow = "ui.entity_screens.view";
// The client's replicated item-used state of a lock (ClientInteractionLock.itemUsed) exists only on the builds this
// feature's qualification names (client 26430625; client 27054636 has no ClientInteractionLock): elsewhere a lock that
// needs an item refuses without a lookup (stricter than the game alone, never weaker).
constexpr const char* kViewItemRow = "ui.entity_screens.view_item";
constexpr Twin kViewTwins[] = {{"ui/EntityViewPermissions", "ui/EntityViewPermissionsCall"}};
constexpr Twin kNpcTwins[] = {{"ui/EntityScreenDispatch", "ui/EntityNpcWindowCallee"}};
constexpr uint32_t kViewOffer = 0x8598ad86u;  // keen::ecs::ClientInteractionOffer {verbId, lastAcceptionId, isOffered}
constexpr uint32_t kViewLockState = 0xf4158d17u;  // keen::ecs::ClientInteractionLock {itemUsed}
constexpr uint32_t kViewLock = 0xfba1f222u;       // keen::ecs::InteractionLock (template data)
// The fields the client view reads, the running build's by name (kiln.types; since 0.2.0-dev.32.16), each of the width
// Kiln reads (a byte, the item id a u32)
struct ViewField {
    const char *type, *field;
    uint32_t size;
};
constexpr ViewField kViewOffered{"keen::ecs::ClientInteractionOffer", "isOffered", 1};
constexpr ViewField kViewLockItem{"keen::ecs::InteractionLock", "requiredItem", 4};
constexpr ViewField kViewLockPermission{"keen::ecs::InteractionLock", "requiredPermission", 1};
constexpr ViewField kViewItemUsed{"keen::ecs::ClientInteractionLock", "itemUsed", 1};

struct Layout {
    int64_t target = 0, workshop = 0, hud = 0, entity = 0;
    uintptr_t merge = 0, setter = 0;
    int64_t models = 0, count = 0, stride = 0, row = 0, base_valid = 0, altar_level = 0, altar_base = 0;
    uintptr_t perms = 0;  // v2: the game's PlayerPermissions (the client view)
    bool view_item = false;  // v2: ClientInteractionLock.itemUsed can be read on this build (kViewItemRow)
    int64_t offered = 0, lock_item = 0, lock_permission = 0, item_used = 0;  // v2: the client view's fields (kiln.types)
    uint8_t no_ui = 0;           // HudScreenType NoUi (kiln.types)
    uint8_t screen[11] = {};     // HudScreenType of each kind (kiln.types; 0: that kind is off)
    uintptr_t npc_gate = 0;  // NPC crafting: the NPC window's gate (the hook site)
    uint8_t dialog = 0;      // NPC crafting: HudScreenType NpcDialog as the gate compares it
    uint32_t kinds = 0;  // bit (1u << kind) for each kind available
};
Layout g_layout;  // written before the hook is published (ensure, then install_on_tick)

struct Request {
    uint64_t id = 0;
    KilnOwner owner = 0;
    KilnUiEntityScreenDoneFn done = nullptr;
    void* user = nullptr;
    uint32_t target = 0, kind = 0;
    uint8_t hud = 0;           // the game's screen for kind
    uint64_t session = 0;      // kiln.client's client session when it was requested
    bool asked = false;        // the game was asked (the head only)
    uintptr_t play = 0;        // the play data it was asked in: an identity, never read outside that play's update
    uint32_t frames = 0;       // UI frames since it became the head, or since it was asked
    uint32_t wait_why = KILN_UI_ENTITY_SCREEN_WHY_NO_UPDATE;  // why it was not asked yet (the last reason seen)
    uint8_t server = 0;        // v2: 0 the server not asked yet, 1 asked (its answer waits), 2 its yes; v4: 3 no server
                               // could check it (a crafting kind only: opened on the client's own checks)
    double asked_ms = 0;       // v2: when the server was asked (now_ms); its yes opens only within YES_MS of it
    uint64_t ask_frame = 0;    // crafting kinds: kiln.ui's last completed UI frame when the game was asked
    uint32_t ask_menu = 0;     // crafting kinds: the workshop of the crafting menu kiln.ui still showed then (0: none)
    bool was_up = false;       // crafting kinds: the same screen about the entity was up before the ask (not Kiln's)
    uint64_t nav = 0;          // v3: the navigation session it switches (nav_switch; 0: none), told at the ask
};
struct Ended {
    KilnOwner owner = 0;
    KilnUiEntityScreenDoneFn done = nullptr;
    void* user = nullptr;
    KilnUiEntityScreenResult result{};
};
struct State {
    std::mutex mu;  // everything below; never held while game code or a done callback runs
    std::deque<Request> queue;  // the head (front) is asked or next to ask; the others wait in order
    std::vector<Ended> ended;   // delivered at the next UI tick
    uint64_t next_id = 0;
    int ready = 0;  // 0: not decided (or only "not yet"), 1: on, -1: off for the session (reason)
    std::string reason;
    KilnUiEntityScreenAskFn ask = nullptr;  // v2: the link to the server (Kiln.Ui's)
    void* ask_user = nullptr;
    // NPC crafting (kiln#179): the NPC screen the game was asked for last, until the NPC window's first run after the
    // ask (its gate marks it as one that came from the dialog while it is up) or its look. A cancel keeps it (the asked
    // screen stays as the game has it: drawn).
    bool npc_armed = false;
    uint32_t npc_target = 0;
    uint64_t npc_session = 0;
};
State* g = new State;  // never destroyed: the game's update may run while the process ends

std::mutex g_install_mu;           // the hook goes in once
bool g_tick = false;               // subscribed to kiln.ui's UI tick (g_install_mu)
bool g_install_requested = false;  // first use schedules the install for the next post-frame UI tick (g_install_mu)
std::atomic<bool> g_on{false};     // the hook is in and asks (published with ready under g->mu)
std::atomic<bool> g_npc_off{false};  // the NPC window's hook was refused: NPC_CRAFTING is not opened (g_layout keeps it)
thread_local bool t_in_merge = false;  // the merge point's handler runs on this thread

struct EntScreensGfSubs {
    gf::Subscription merge;
    gf::Subscription npc_gate;
};
EntScreensGfSubs* g_gf_subs = new EntScreensGfSubs;

bool crafting(uint32_t kind) {
    return kind == KILN_UI_ENTITY_SCREEN_NPC_CRAFTING || kind == KILN_UI_ENTITY_SCREEN_STATION_CRAFTING;
}
// The kinds request() takes now (status().screens).
uint32_t kinds_now() {
    uint32_t k = g_layout.kinds;
    if (g_npc_off.load(std::memory_order_acquire)) k &= ~(1u << KILN_UI_ENTITY_SCREEN_NPC_CRAFTING);
    return k;
}

uint8_t hud_of(uint32_t kind) { return kind < std::size(g_layout.screen) ? g_layout.screen[kind] : 0; }
// The kinds opened only after the server's yes and the client's own view: v2's chest, factory and altar, v4's altar
// pages.
bool v2(uint32_t kind) {
    return kind >= KILN_UI_ENTITY_SCREEN_STORAGE_CHEST && kind <= KILN_UI_ENTITY_SCREEN_ALTAR_ITEM_PICKUP;
}
// v4: an altar's subpages
constexpr uint32_t kPageKinds = (1u << KILN_UI_ENTITY_SCREEN_ALTAR_UPGRADE) | (1u << KILN_UI_ENTITY_SCREEN_FLAME_UPGRADE) |
                                (1u << KILN_UI_ENTITY_SCREEN_ALTAR_DEACTIVATE) | (1u << KILN_UI_ENTITY_SCREEN_ALTAR_RESKILL) |
                                (1u << KILN_UI_ENTITY_SCREEN_ALTAR_ITEM_PICKUP);
constexpr uint32_t kV2Kinds = (1u << KILN_UI_ENTITY_SCREEN_STORAGE_CHEST) | (1u << KILN_UI_ENTITY_SCREEN_FACTORY) |
                              (1u << KILN_UI_ENTITY_SCREEN_FLAME_ALTAR) | kPageKinds;

const char* why_text(uint32_t why) {
    switch (why) {
        case KILN_UI_ENTITY_SCREEN_WHY_NOT_IN_WORLD: return "no local player in a game world: open it while playing";
        case KILN_UI_ENTITY_SCREEN_WHY_WORLD_CHANGED: return "the game's world changed before the screen showed";
        case KILN_UI_ENTITY_SCREEN_WHY_HUD_HIDDEN:
            return "the game showed no HUD to open the screen in (loading, or its UI hidden) for the whole wait";
        case KILN_UI_ENTITY_SCREEN_WHY_NO_UPDATE:
            return "the local player's HUD did not update during the wait (the game loading or not running its world)";
        case KILN_UI_ENTITY_SCREEN_WHY_TARGET_GONE:
            return "the entity is not in this client's world (gone, or never there): the game cleared the screen's target";
        case KILN_UI_ENTITY_SCREEN_WHY_NO_WORKSHOP:
            return "the entity has no crafting workshop the game can show (not a crafting NPC or station): the game went "
                   "back to its HUD";
        case KILN_UI_ENTITY_SCREEN_WHY_REPLACED:
            return "another screen or entity took the HUD before the screen showed (the player closed it, or another "
                   "interaction)";
        case KILN_UI_ENTITY_SCREEN_WHY_NOT_SEEN:
            return "the game was asked, but no later HUD update came during the wait to see the screen";
        case KILN_UI_ENTITY_SCREEN_WHY_NO_INVENTORY:
            return "the entity's inventory (or the player's) is not in this client's world: the game closed the screen";
        case KILN_UI_ENTITY_SCREEN_WHY_NOT_IN_STATION_BASE:
            return "the game shows a production station only while the player stands inside the station's base";
        case KILN_UI_ENTITY_SCREEN_WHY_NOT_AN_ALTAR:
            return "the entity is not a Flame Altar (the game has no altar data for it)";
        case KILN_UI_ENTITY_SCREEN_WHY_NO_PERMISSION:
            return "the player's user group lacks the permission the entity's lock requires";
        case KILN_UI_ENTITY_SCREEN_WHY_LOCKED:
            return "the entity is locked (a required item never used, or a buff, daytime, toggle or water lock)";
        case KILN_UI_ENTITY_SCREEN_WHY_NOT_OFFERED:
            return "the entity offers no interaction now, or its interaction opens another screen";
        case KILN_UI_ENTITY_SCREEN_WHY_SERVER_MISSING:
            return "no server to ask: these screens open only after the server's check (a server with Kiln "
                   "0.2.0-dev.32.3 or newer; an altar's pages 0.2.0-dev.32.17)";
        case KILN_UI_ENTITY_SCREEN_WHY_NOT_CONFIRMED:
            return "the server did not confirm the open (the game's interaction checks refused it, or no answer came)";
        case KILN_UI_ENTITY_SCREEN_WHY_NO_CRAFTING_MENU:
            return "the game set the screen up but did not draw its crafting menu for the entity's workshop: Kiln put "
                   "the HUD back";
        case KILN_UI_ENTITY_SCREEN_WHY_PROTECTED:
            return "Kiln's protection on the server refuses the player this entity (a protected object, or a zone that "
                   "denies Interact)";
        default: return "";
    }
}

void copy_reason(char (&out)[KILN_UI_ENTITY_SCREENS_REASON], std::string_view why) {
    size_t n = std::min(why.size(), sizeof out - 1);
    while (n > 0 && n < why.size() && (static_cast<unsigned char>(why[n]) & 0xC0) == 0x80) --n;  // a whole character
    if (n) std::memcpy(out, why.data(), n);
    out[n] = 0;
}

// The end of `q`, delivered at the next UI tick (lock held).
void end_locked(const Request& q, uint32_t status, uint32_t why, std::string_view text) {
    Ended e;
    e.owner = q.owner;
    e.done = q.done;
    e.user = q.user;
    e.result.size = sizeof e.result;
    e.result.status = status;
    e.result.id = q.id;
    e.result.target = q.target;
    e.result.screen = q.kind;
    e.result.why = status == KILN_UI_ENTITY_SCREEN_NOT_OPENED ? why : KILN_UI_ENTITY_SCREEN_WHY_NONE;
    // v4: what checked an open: the server (its yes) or, for a crafting kind no server could check, the client alone
    e.result.flags = status != KILN_UI_ENTITY_SCREEN_OPENED ? 0u
                     : q.server == 2                         ? KILN_UI_ENTITY_SCREEN_F_CONFIRMED
                     : q.server == 3                         ? KILN_UI_ENTITY_SCREEN_F_UNCHECKED
                                                             : 0u;
    copy_reason(e.result.reason,
                status == KILN_UI_ENTITY_SCREEN_NOT_OPENED && text.empty() ? std::string_view(why_text(why)) : text);
    g->ended.push_back(e);
}
void not_opened_locked(const Request& q, uint32_t why) { end_locked(q, KILN_UI_ENTITY_SCREEN_NOT_OPENED, why, ""); }

// Off for the session (lock not held): every request ends with `status` and `why`; kiln.log and the row say so once.
void off(uint32_t status, const std::string& why) {
    bool first = false;
    {
        std::lock_guard lk(g->mu);
        // "off" and the permanent refusal together: a status() on another thread never sees ready 1 with the hook off
        // and schedules the install again
        g_on.store(false, std::memory_order_release);
        first = g->ready >= 0;
        g->ready = -1;
        g->reason = why;
        g->npc_armed = false;
        for (const Request& q : g->queue) end_locked(q, status, KILN_UI_ENTITY_SCREEN_WHY_NONE, why);
        g->queue.clear();
    }
    if (!first) return;
    logf(KILN_LOG_ERROR, "ui.entity_screens: the game's screens about an entity are off for this session: %s", why.c_str());
    if (env().row_off) env().row_off(kRow, why.c_str());
}

// Not available, for good (lock not held): the reason, once in kiln.log, and the row off when asked.
bool refuse(const std::string& why, bool row) {
    {
        std::lock_guard lk(g->mu);
        if (g->ready < 0) return false;
        g->ready = -1;
        g->reason = why;
    }
    logf(KILN_LOG_WARN, "ui.entity_screens: the game's screens about an entity are not available to mods: %s",
         why.c_str());
    if (row && env().row_off) env().row_off(kRow, why.c_str());
    return false;
}

// v2: the server's yes is a snapshot of the server's state when it checked (after the question): it opens only within
// KILN_UI_ENTITY_SCREENS_YES_MS of the question. No clock: never fresh.
bool yes_fresh(const Request& h) {
    return env().now_ms && env().now_ms() - h.asked_ms <= static_cast<double>(KILN_UI_ENTITY_SCREENS_YES_MS);
}

// What the game shows now for the asked request `h` (NONE: its screen, its target and a workshop).
uint32_t look(const Request& h, uint8_t hud, uint32_t target, uint32_t workshop) {
    if (target == h.target && hud == h.hud && workshop != 0) return KILN_UI_ENTITY_SCREEN_WHY_NONE;
    if (target == 0) return KILN_UI_ENTITY_SCREEN_WHY_TARGET_GONE;  // the game's update cleared it: the entity is gone
    if (target != h.target) return KILN_UI_ENTITY_SCREEN_WHY_REPLACED;
    if (workshop == 0) return KILN_UI_ENTITY_SCREEN_WHY_NO_WORKSHOP;  // its update found no crafting interaction
    return KILN_UI_ENTITY_SCREEN_WHY_REPLACED;  // the screen was closed or replaced before the look
}

// A crafting kind's model (kiln#179): the game's crafting-menu builder drew the screen's workshop in a UI frame after the
// ask, as kiln.ui saw it (its last completed screen `ui`, `have` false without one). Its menu of another workshop (or
// none) at the ask means any later frame's menu of this workshop is a builder run after the ask; its menu of this
// workshop at the ask counts only kMenuFrames frames later, when kiln.ui no longer shows a run before the ask.
// kWaitModel: no such frame seen yet.
constexpr uint32_t kWaitModel = ~0u;
uint32_t model(const Request& h, const KilnUiScreen& ui, bool have, uint32_t workshop) {
    const uint64_t first = h.ask_frame + (h.ask_menu && h.ask_menu == workshop ? kMenuFrames : 1);
    if (have && ui.frame >= first) {
        const bool drawn = ui.ui_state == KILN_UI_STATE_PLAY && ui.hud_screen == h.hud &&
                           ui.crafting == KILN_UI_CRAFTING_MENU && ui.station == workshop;
        return drawn ? KILN_UI_ENTITY_SCREEN_WHY_NONE : KILN_UI_ENTITY_SCREEN_WHY_NO_CRAFTING_MENU;
    }
    return h.frames >= kModelWait ? KILN_UI_ENTITY_SCREEN_WHY_NO_CRAFTING_MENU : kWaitModel;
}

// v2: what the drawers of the chest, factory and altar screens read in this play data (at the merge, the values the
// last UI frame drew from: the models list is rebuilt later in the update, the row and the altar bytes too).
struct Seen2 {
    bool target_model = false, entity_model = false;  // ChestWindow's two lookups
    uintptr_t row = 0;                                // the factory row
    uint8_t base_valid = 0, level = 0, base = 0;      // the player's base byte; the altar's level and base bytes
};
bool read_seen2(uintptr_t play, uint32_t want, uint32_t entity, Seen2* out) {
    const Layout& l = g_layout;
    if (l.kinds & (1u << KILN_UI_ENTITY_SCREEN_STORAGE_CHEST)) {
        uintptr_t list = 0;
        uint64_t n = 0;
        if (!game_read(play + l.models, &list) || !game_read(play + l.count, &n)) return false;
        n = std::min<uint64_t>(n, kModelsMax);
        for (uint64_t i = 0; i < n && list; ++i) {
            uint32_t id = 0;
            if (!game_read(list + i * static_cast<uint64_t>(l.stride), &id)) return false;
            out->target_model |= id != 0 && id == want;
            out->entity_model |= id != 0 && id == entity;
        }
    }
    if (l.kinds & (1u << KILN_UI_ENTITY_SCREEN_FACTORY))
        if (!game_read(play + l.row, &out->row) || !game_read(play + l.base_valid, &out->base_valid)) return false;
    if (l.kinds & (1u << KILN_UI_ENTITY_SCREEN_FLAME_ALTAR))
        if (!game_read(play + l.altar_level, &out->level) || !game_read(play + l.altar_base, &out->base)) return false;
    return true;
}
// v2's look. *revert: the game left a factory screen up empty (no row): Kiln puts the HUD back.
uint32_t look2(const Request& h, uint8_t hud, uint32_t target, const Seen2& s, bool* revert) {
    *revert = false;
    if (target == 0) return KILN_UI_ENTITY_SCREEN_WHY_TARGET_GONE;
    if (target != h.target) return KILN_UI_ENTITY_SCREEN_WHY_REPLACED;
    switch (h.kind) {
        case KILN_UI_ENTITY_SCREEN_STORAGE_CHEST:
        case KILN_UI_ENTITY_SCREEN_FACTORY:
            // the models first: without them the game queued its own close, which may have reset the HUD already
            if (!s.target_model || !s.entity_model) return KILN_UI_ENTITY_SCREEN_WHY_NO_INVENTORY;
            if (hud != h.hud) return KILN_UI_ENTITY_SCREEN_WHY_REPLACED;
            if (h.kind == KILN_UI_ENTITY_SCREEN_FACTORY && !s.row) {
                *revert = true;  // ChestWindow returned without drawing and without a close: HUD 28 stays up empty
                return KILN_UI_ENTITY_SCREEN_WHY_NOT_IN_STATION_BASE;
            }
            return KILN_UI_ENTITY_SCREEN_WHY_NONE;
        case KILN_UI_ENTITY_SCREEN_FLAME_ALTAR:
        case KILN_UI_ENTITY_SCREEN_ALTAR_UPGRADE:  // v4: a page, drawn by the altar UI with the altar's own gate
        case KILN_UI_ENTITY_SCREEN_FLAME_UPGRADE:
        case KILN_UI_ENTITY_SCREEN_ALTAR_DEACTIVATE:
        case KILN_UI_ENTITY_SCREEN_ALTAR_RESKILL:
        case KILN_UI_ENTITY_SCREEN_ALTAR_ITEM_PICKUP:
            if (!s.level || !s.base) return KILN_UI_ENTITY_SCREEN_WHY_NOT_AN_ALTAR;  // the altar UI closed itself
            return hud == h.hud ? KILN_UI_ENTITY_SCREEN_WHY_NONE : KILN_UI_ENTITY_SCREEN_WHY_REPLACED;
        default: return KILN_UI_ENTITY_SCREEN_WHY_REPLACED;
    }
}

// v2: the press rules this client sees in its own replicated state, for the local player and `target` (review-es2):
// the entity offers an interaction now (ClientInteractionOffer.isOffered), its lock's requiredPermission is in the
// local player's permission bits (the game's PlayerPermissions with this client's BasicPlayerInfos), and a required item
// was used on the lock (ClientInteractionLock.itemUsed). *why NONE: it agrees with the server's yes. Missing data
// refuses (stricter than the game alone, never weaker). False: PlayerPermissions faulted. Game code: no lock held.
bool client_view(uint32_t target, uint32_t local, uint32_t* why) {
    *why = KILN_UI_ENTITY_SCREEN_WHY_NONE;
    const Env& e = env();
    const uintptr_t w = e.client_world ? e.client_world() : 0;
    const uintptr_t offer = w ? e.component(w, kViewOffer, target) : 0;
    uint8_t offered = 0;
    if (!offer || !game_read(offer + g_layout.offered, &offered) || !offered)
        return *why = KILN_UI_ENTITY_SCREEN_WHY_NOT_OFFERED, true;
    const uintptr_t lock = e.template_component(w, kViewLock, target);
    if (!lock) return true;
    uint8_t required = 0;
    uint32_t item = 0;
    if (!game_read(lock + g_layout.lock_permission, &required) || !game_read(lock + g_layout.lock_item, &item))
        return *why = KILN_UI_ENTITY_SCREEN_WHY_LOCKED, true;
    if (required) {
        uint8_t perm = 0;
        const uintptr_t infos = e.singleton(w, "BasicPlayerInfos");
        if (infos && !e.call_permissions(g_layout.perms, local, infos, &perm)) return false;
        if ((perm & required) != required) return *why = KILN_UI_ENTITY_SCREEN_WHY_NO_PERMISSION, true;
    }
    if (item) {
        if (!g_layout.view_item) return *why = KILN_UI_ENTITY_SCREEN_WHY_LOCKED, true;  // no client state of the item
        const uintptr_t state = e.component(w, kViewLockState, target);
        uint8_t used = 0;
        if (!state || !game_read(state + g_layout.item_used, &used) || !used)
            return *why = KILN_UI_ENTITY_SCREEN_WHY_LOCKED, true;
    }
    return true;
}

// ---- the game's player-UI update (the client's main thread) ----

void merge(uintptr_t play) {
    uint64_t head = 0;
    uint32_t head_target = 0, head_kind = 0;
    uint64_t head_switch = 0;  // an unasked navigation switch must not hide a source disappearing in this update
    bool head_opens = false;  // a v2 head with the server's yes, not asked yet: the client view is checked
    {
        std::lock_guard lk(g->mu);
        if (g->queue.empty()) return;
        const Request& h = g->queue.front();
        head = h.id;
        head_target = h.target;
        head_kind = h.kind;
        head_switch = h.asked ? 0 : h.nav;
        head_opens = v2(h.kind) && h.server == 2 && !h.asked;
    }
    ClientNow c{};
    if (!env().client || !env().client(&c) || !c.local_player) return;
    const Layout& l = g_layout;
    uint32_t entity = 0, target = 0, workshop = 0;
    uint8_t hud = 0;
    // play.entity is the update's own entity (written later in this update, so the last update's here; 0 before its
    // first): only the local player's play data is asked
    if (!game_read(play + l.entity, &entity) || entity != c.local_player) return;
    if (!game_read(play + l.hud, &hud) || !game_read(play + l.target, &target) ||
        !game_read(play + l.workshop, &workshop))
        return;
    if (head_switch && !entity_nav_source_ready(play, head_switch)) return;  // let the game's later target maintenance run first
    Seen2 seen;
    if (v2(head_kind) && !read_seen2(play, head_target, entity, &seen)) return;
    uint32_t view = KILN_UI_ENTITY_SCREEN_WHY_NONE;
    if (head_opens && !client_view(head_target, entity, &view)) {
        off(KILN_UI_ENTITY_SCREEN_FAILED, "the game's PlayerPermissions faulted inside Kiln's call");
        return;
    }
    // a crafting kind's look and ask read kiln.ui's last completed screen (its UI frame and crafting menu)
    KilnUiScreen ui{};
    const bool have_ui = crafting(head_kind) && env().screen && env().screen(&ui);
    uint64_t id = 0;
    uint32_t want = 0;
    uint8_t screen = 0;
    bool revert = false;
    uint32_t revert_why = KILN_UI_ENTITY_SCREEN_WHY_NONE;  // the answer after a revert
    {
        std::lock_guard lk(g->mu);
        if (g->ready < 0 || g->queue.empty() || g->queue.front().id != head) return;  // ended or replaced meanwhile
        Request& h = g->queue.front();
        if (h.session != c.session) {
            not_opened_locked(h, KILN_UI_ENTITY_SCREEN_WHY_WORLD_CHANGED);
            g->queue.pop_front();
            return;
        }
        if (h.asked) {
            if (h.play != play || h.frames == 0) return;  // another play data, or no UI frame since it was asked
            uint32_t why = KILN_UI_ENTITY_SCREEN_WHY_NONE;
            if (v2(h.kind)) {
                why = look2(h, hud, target, seen, &revert);
            } else {
                why = look(h, hud, target, workshop);
                if (why == KILN_UI_ENTITY_SCREEN_WHY_NONE) why = model(h, ui, have_ui, workshop);
                if (why == kWaitModel) return;  // kiln.ui has not shown a UI frame after the ask yet (bounded)
                // the game left the requested screen up about the entity without drawing it (no crafting menu, or no
                // workshop and nobody closed it): Kiln puts the HUD back before it answers, unless that screen was up
                // before the ask (the player's own: Kiln's setter changed nothing; review-npc-craft-179)
                revert = why != KILN_UI_ENTITY_SCREEN_WHY_NONE && hud == h.hud && target == h.target && !h.was_up;
            }
            if (h.kind == KILN_UI_ENTITY_SCREEN_NPC_CRAFTING) g->npc_armed = false;  // looked at: the gate's part is over
            if (!revert) {
                if (why == KILN_UI_ENTITY_SCREEN_WHY_NONE)
                    end_locked(h, KILN_UI_ENTITY_SCREEN_OPENED, why, "");
                else
                    not_opened_locked(h, why);
                g->queue.pop_front();
                return;
            }
            id = h.id;  // revert below, outside the lock: game code runs
            revert_why = why;
        } else {
            // v4: a crafting kind without a link has no server to check it: the client's own checks, as before
            if (crafting(h.kind) && h.server == 0 && !g->ask) h.server = 3;
            if (h.server < 2) return;  // the server's answer first (on the UI tick)
            if (h.server == 2 && !yes_fresh(h)) {  // the server's yes is too old to open on: dropped, never applied
                end_locked(h, KILN_UI_ENTITY_SCREEN_NOT_OPENED, KILN_UI_ENTITY_SCREEN_WHY_NOT_CONFIRMED,
                           "the server's yes expired before the game could open the screen (ask again)");
                g->queue.pop_front();
                return;
            }
            if (hud == kHudNone || hud == l.no_ui) {  // no HUD to open it in: it waits (bounded)
                h.wait_why = KILN_UI_ENTITY_SCREEN_WHY_HUD_HIDDEN;
                return;
            }
            if (h.kind == KILN_UI_ENTITY_SCREEN_FACTORY && !seen.base_valid) {
                // the local player stands in no base: the game would leave HUD 28 up empty; never asked
                not_opened_locked(h, KILN_UI_ENTITY_SCREEN_WHY_NOT_IN_STATION_BASE);
                g->queue.pop_front();
                return;
            }
            if (v2(h.kind) && (!head_opens || view != KILN_UI_ENTITY_SCREEN_WHY_NONE)) {
                // the client's own view disagrees with the server's yes (it may lag the server): it waits, bounded by
                // the yes's time and the step's frames, and ends with the client's reason; never opened meanwhile
                h.wait_why = head_opens ? view : h.wait_why;
                return;
            }
            id = h.id;
            want = h.target;
            screen = h.hud;
        }
    }
    if (revert) {
        // The game's own back (the setter with 1 restores the return screen) for the empty screen it left up: a factory
        // without its row, a crafting screen without its crafting menu.
        const bool ok = env().call_screen_setter && env().call_screen_setter(l.setter, play, kHudInGame);
        if (!ok) {
            off(KILN_UI_ENTITY_SCREEN_FAILED, "the game's HUD screen setter faulted inside Kiln's call");
            return;
        }
        std::lock_guard lk(g->mu);
        if (g->queue.empty() || g->queue.front().id != id) return;  // cancelled or revoked meanwhile
        not_opened_locked(g->queue.front(), revert_why);
        g->queue.pop_front();
        return;
    }
    // The game's own interaction path: the old workshop cleared before the target is bound (a target without a crafting
    // interaction must not pair with the last station's workshop), then the screen selected. The rest of this update reads
    // the new target's workshop. Outside the state lock: game code runs.
    const uint32_t zero = 0;
    if (!env().write || !env().write(play + l.workshop, &zero, sizeof zero) ||
        !env().write(play + l.target, &want, sizeof want)) {
        off(KILN_UI_ENTITY_SCREEN_FAILED, "writing the game's player-UI data faulted inside Kiln's call");
        return;
    }
    if (!env().call_screen_setter || !env().call_screen_setter(l.setter, play, screen)) {
        off(KILN_UI_ENTITY_SCREEN_FAILED, "the game's HUD screen setter faulted inside Kiln's call");
        return;
    }
    std::lock_guard lk(g->mu);
    // The NPC window's gate marks the asked NPC screen in the next UI frame. The screen is the game's now: armed even when
    // its request was cancelled or revoked meanwhile (as a cancel after the ask leaves it drawn; review-npc-craft-179).
    if (screen == l.screen[KILN_UI_ENTITY_SCREEN_NPC_CRAFTING] && g->ready >= 0) {
        g->npc_armed = true;
        g->npc_target = want;
        g->npc_session = c.session;
    }
    if (g->queue.empty() || g->queue.front().id != id || g->queue.front().asked) return;  // cancelled or revoked meanwhile
    Request& h = g->queue.front();
    h.asked = true;
    h.play = play;
    h.frames = 0;
    h.ask_frame = have_ui ? ui.frame : 0;  // its look counts only kiln.ui's frames after this one
    h.ask_menu = have_ui && ui.crafting == KILN_UI_CRAFTING_MENU ? ui.station : 0;
    h.was_up = hud == h.hud && target == h.target;  // what this update showed before Kiln's writes
    if (h.nav) entity_nav_asked(h.nav, want, h.kind);  // v3: the session follows its screen (lock order: this, then nav)
}

// v3: navigation session `session` ended CLOSED (its screen closed): its switches the game was not asked for yet end
// NOT_OPENED and are never asked (lock not held). One the game was asked for already is answered by its look.
void drop_switches(uint64_t session) {
    std::lock_guard lk(g->mu);
    for (auto it = g->queue.begin(); it != g->queue.end();) {
        if (it->nav != session || it->asked) {
            ++it;
            continue;
        }
        end_locked(*it, KILN_UI_ENTITY_SCREEN_NOT_OPENED, KILN_UI_ENTITY_SCREEN_WHY_REPLACED,
                   "the navigation session's screen closed before the switch could open (the player's back, death, a "
                   "teleport, another interaction)");
        it = g->queue.erase(it);
    }
}

void handle_merge(uintptr_t play) {
    if (t_in_merge) return;  // a nested update on this thread (inside Kiln's call): the outer one asks
    struct InMerge {
        bool before = t_in_merge;
        InMerge() { t_in_merge = true; }
        ~InMerge() { t_in_merge = before; }
    } in_merge;
    if (!g_on.load(std::memory_order_acquire)) return;
    try {
        // v3 (kiln#181, bisdat's review of 32.16): a navigation session's close, as the game left the play data, comes
        // before anything is asked here: the session ends CLOSED and its queued switches are dropped, so a switch never
        // puts a screen back over the player's back (or another close); then the session's screen as this update shows it
        if (const uint64_t closed = entity_nav_update(play, true)) drop_switches(closed);
        merge(play);
        if (const uint64_t closed = entity_nav_update(play, false)) drop_switches(closed);
    } catch (...) {
        // The production guards catch SEH; a C++ exception from a guard wrapper is contained the same way, the flag
        // restored, before the game's update goes on.
        off(KILN_UI_ENTITY_SCREEN_FAILED, "Kiln's call of the game's HUD screen setter faulted (an exception)");
    }
}

void KILN_CALL on_merge(KilnRegisters* r, void*) {
    if (!r) return;
    handle_merge(r->rsi);
}

// ---- the game's NPC window (UI frame, kiln#179) ----

// The NPC window's gate, every UI frame in a world, before the game reads the UI's record of the previous HUD screen
// (r15 = the UI's play data, rcx = the record). For the NPC screen the game was asked for last (armed at the ask), the
// window's first run after the ask decides, and the arm is spent: when the play data shows NpcCrafting about its entity
// in its world, the record is made NpcDialog (the game's own path to an NPC's crafting screen is its dialog); otherwise
// the asked screen is gone, and a later HUD 27 about the entity is not Kiln's request (review-npc-craft-179). The UI's
// HUD tracker writes the record only when the HUD changes, so it stays until the player leaves the screen. Changes no
// register.
void npc_gate(uintptr_t play, uintptr_t record) {
    uint32_t want = 0;
    uint64_t session = 0;
    {
        std::lock_guard lk(g->mu);
        if (g->ready < 0 || !g->npc_armed) return;
        want = g->npc_target;
        session = g->npc_session;
    }
    const Layout& l = g_layout;
    uint8_t hud = 0, before = 0;
    uint32_t target = 0;
    if (!game_read(play + l.hud, &hud) || !game_read(play + l.target, &target)) return;  // no play data (its null state)
    ClientNow c{};
    const bool here = env().client && env().client(&c) && c.local_player && c.session == session;  // not another world's
    if (here && l.screen[KILN_UI_ENTITY_SCREEN_NPC_CRAFTING] && hud == l.screen[KILN_UI_ENTITY_SCREEN_NPC_CRAFTING] &&
        target == want) {
        const bool mark = game_read(record, &before) && before != l.dialog;  // not from the dialog yet (and readable)
        if (mark && (!env().write || !env().write(record, &l.dialog, sizeof l.dialog))) {
            off(KILN_UI_ENTITY_SCREEN_FAILED, "writing the game's UI record of the previous HUD screen faulted inside "
                                              "Kiln's call");
            return;
        }
    }
    std::lock_guard lk(g->mu);
    if (g->npc_target == want && g->npc_session == session) g->npc_armed = false;  // not re-armed meanwhile
}

void handle_npc_gate(uintptr_t play, uintptr_t record) {
    if (!g_on.load(std::memory_order_acquire) || g_npc_off.load(std::memory_order_acquire)) return;
    try {
        npc_gate(play, record);
    } catch (...) {
        off(KILN_UI_ENTITY_SCREEN_FAILED, "Kiln's look at the game's NPC window threw an exception");
    }
}

void KILN_CALL on_npc_gate(KilnRegisters* r, void*) {
    if (!r) return;
    handle_npc_gate(r->r15, r->rcx);
}

void install_on_tick();

// kiln.ui's UI tick, after the game's UI frame: the install, the bounded waits, every end once outside the game's code.
void on_tick(uint64_t, void*) {
    install_on_tick();
    std::vector<Ended> out;
    // v2: the head's question to the server, asked after the lock is released (the link is Kiln.Ui's code)
    struct Ask {
        KilnUiEntityScreenAskFn fn = nullptr;
        void* user = nullptr;
        uint64_t id = 0;
        uint32_t target = 0, kind = 0;
    } ask;
    {
        std::lock_guard lk(g->mu);
        if (g->ready >= 0 && !g->queue.empty()) {
            Request& h = g->queue.front();
            ClientNow c{};
            // client_session counts world starts, not stops: returning to the menu keeps that counter but loses the
            // local player. A request made in a world must end WORLD_CHANGED on either edge, not wait for a timeout.
            if (env().client && env().client(&c) && (!c.local_player || c.session != h.session)) {
                not_opened_locked(h, KILN_UI_ENTITY_SCREEN_WHY_WORLD_CHANGED);
                g->queue.pop_front();
            } else if (h.server == 0 && (v2(h.kind) || (crafting(h.kind) && g->ask))) {
                if (!g->ask) {  // never a client-only open
                    not_opened_locked(h, KILN_UI_ENTITY_SCREEN_WHY_SERVER_MISSING);
                    g->queue.pop_front();
                } else {
                    h.server = 1;
                    h.frames = 0;
                    h.asked_ms = env().now_ms ? env().now_ms() : 0;
                    ask = {g->ask, g->ask_user, h.id, h.target, h.kind};
                }
            } else if (h.server == 1) {
                if (++h.frames >= KILN_UI_ENTITY_SCREENS_SERVER_FRAMES) {
                    end_locked(h, KILN_UI_ENTITY_SCREEN_NOT_OPENED, KILN_UI_ENTITY_SCREEN_WHY_NOT_CONFIRMED,
                               "the server did not answer in the wait");
                    g->queue.pop_front();
                }
            } else {
                // v4: a crafting kind without a link: no server can check it, the client's own checks (as before)
                if (crafting(h.kind) && h.server == 0) h.server = 3;
                if (++h.frames >= KILN_UI_ENTITY_SCREENS_FRAMES) {
                    not_opened_locked(h, h.asked ? KILN_UI_ENTITY_SCREEN_WHY_NOT_SEEN : h.wait_why);
                    g->queue.pop_front();
                }
            }
        }
    }
    if (ask.fn) {
        uint32_t sent = 0;
        const bool called = env().call_entity_screen_ask &&
                            env().call_entity_screen_ask(ask.fn, ask.id, ask.target, ask.kind, ask.user, &sent);
        if (!called) logf(KILN_LOG_WARN, "ui.entity_screens: the link to the server faulted (request %llu)",
                          static_cast<unsigned long long>(ask.id));
        if (!called || !sent) {
            std::lock_guard lk(g->mu);
            for (auto it = g->queue.begin(); it != g->queue.end(); ++it)
                if (it->id == ask.id && it->server == 1) {
                    if (called && crafting(it->kind)) {  // v4: the link reported no checking server (vanilla or older)
                        it->server = 3;
                        it->frames = 0;
                        break;
                    }
                    not_opened_locked(*it, crafting(it->kind) ? KILN_UI_ENTITY_SCREEN_WHY_NOT_CONFIRMED
                                                              : KILN_UI_ENTITY_SCREEN_WHY_SERVER_MISSING);
                    g->queue.erase(it);
                    break;
                }
        }
    }
    {
        std::lock_guard lk(g->mu);
        if (g->ended.empty()) return;
        out.swap(g->ended);
    }
    for (const Ended& e : out) {
        if (env().owner_alive && !env().owner_alive(e.owner)) continue;  // revoked since: no call
        if (env().call_entity_screen_done && env().call_entity_screen_done(e.done, &e.result, e.user)) continue;
        const std::string mod = env().owner_name ? env().owner_name(e.owner) : std::string("?");
        logf(KILN_LOG_WARN, "ui.entity_screens: the done callback of %s faulted (request %llu, status %u)", mod.c_str(),
             static_cast<unsigned long long>(e.result.id), e.result.status);
    }
}

// ---- the hook, once, on a post-frame UI tick ----

// True when requests can queue (the hook in or scheduled); else *why says why not. Any thread: no patching here.
bool ensure(std::string* why) {
    if (g_on.load(std::memory_order_acquire)) return true;
    std::lock_guard ik(g_install_mu);
    {
        std::lock_guard lk(g->mu);
        if (g->ready < 0) return *why = g->reason, false;
        if (g->ready > 0 && g_on.load(std::memory_order_acquire)) return true;
    }
    if (g_install_requested) return true;
    if (!env().client_side || !env().client_side())
        return *why = "a dedicated server has no game UI", refuse(*why, false);
    {
        std::string q;
        if (!env().qualified || !env().qualified(kRow, &q))
            return *why = "the game's screens about an entity are not measured on this game build: " +
                          (q.empty() ? std::string("no measured-build qualification") : q),
                   refuse(*why, true);
    }
    // kiln.caps' row (the client gate may hold it): not a verdict for the session
    if (!env().row_available || !env().row_available(kRow))
        return *why = "kiln.caps shows ui.entity_screens unavailable (its sigdb feature, or the client gate holds it)",
               false;
    if (!env().feature_open || !env().feature_open(kRow))
        return *why = "the sigdb feature ui.entity_screens did not resolve on this game build", refuse(*why, true);
    Layout l;
    for (const auto& [name, out] : {std::pair<const char*, uintptr_t*>{"ui/EntityScreenMerge", &l.merge},
                                    {"ui/EntityScreenSetter", &l.setter}})
        if (!sig_symbol(name, out)) return *why = std::string(name) + " did not resolve", refuse(*why, true);
    int64_t* fields[] = {&l.target, &l.workshop, &l.hud, &l.entity};
    for (size_t i = 0; i < std::size(kFields); ++i)  // each its build's measured value (the qualification above)
        if (!sig_constant(kFields[i], fields[i]))
            return *why = std::string(kFields[i]) + " did not resolve", refuse(*why, true);
    // the HUD screens by name (kiln.types loads after some services: not there yet is no verdict, asked again). A kind
    // whose screen the build does not name stays off; NoUi (no HUD to open in) every kind needs.
    const int64_t no_ui = env().hud_value ? env().hud_value(kHudNoUiName) : -1;
    if (no_ui <= kHudInGame || no_ui > UINT8_MAX)
        return *why = "kiln.types does not name the game's HUD screens (keen::HudScreenType NoUi) yet", false;
    l.no_ui = static_cast<uint8_t>(no_ui);
    std::string unnamed;
    for (uint32_t k = KILN_UI_ENTITY_SCREEN_NPC_CRAFTING; k < std::size(l.screen); ++k) {
        const int64_t v = env().hud_value(kHudNames[k]);
        if (v > kHudInGame && v <= UINT8_MAX && v != no_ui)
            l.screen[k] = static_cast<uint8_t>(v);
        else
            unnamed += std::string(unnamed.empty() ? "" : ", ") + kHudNames[k];
    }
    if (!unnamed.empty())
        logf(KILN_LOG_WARN, "ui.entity_screens: kiln.types does not name keen::HudScreenType %s on this build: those "
                            "screens stay off", unnamed.c_str());
    // each other kind on its own feature, fields at their measured values and twins agreeing; one that does not
    // resolve stays off (kiln.log says why once), the others go on
    auto kind_on = [](const char* row, const char* const* f, size_t n, int64_t* const* out, const Twin* t, size_t tn,
                      std::string* missing) {
        if (!env().feature_open || !env().feature_open(row)) return *missing = std::string(row) + " did not resolve", false;
        std::string q;  // the kind's own measured builds and values (its sigdb qualification)
        if (!env().qualified || !env().qualified(row, &q)) return *missing = q, false;
        for (size_t i = 0; i < n; ++i) {
            int64_t v = 0;
            if (!sig_constant(f[i], &v)) return *missing = std::string(f[i]) + " did not resolve", false;
            if (out[i]) *out[i] = v;
        }
        for (size_t i = 0; i < tn; ++i) {
            uintptr_t a = 0, b = 0;
            if (!sig_symbol(t[i].body, &a) || !sig_symbol(t[i].capture, &b) || a != b)
                return *missing = std::string(t[i].body) + " and " + t[i].capture + " do not agree", false;
        }
        return true;
    };
    // the two crafting kinds are answered from kiln.ui's view of the game's crafting menu (kiln#179): without it neither
    // opens. NPC crafting also needs the game's NPC window (its own feature and hook).
    std::string off1;
    if (!env().screen || !env().feature_open || !env().feature_open(kCraftingRow)) {
        off1 = "an NPC's and a station's crafting screen need kiln.ui's view of the game's crafting menu (sigdb feature "
               "ui.crafting), which is off";
    } else {
        if (l.screen[KILN_UI_ENTITY_SCREEN_STATION_CRAFTING]) l.kinds |= 1u << KILN_UI_ENTITY_SCREEN_STATION_CRAFTING;
        int64_t npc_hud = 0, npc_npc = 0, npc_dialog = 0;
        int64_t* npc_out[] = {&npc_hud, &npc_npc, &npc_dialog, nullptr, nullptr};
        if (!kind_on(kNpcRow, kNpcFields, std::size(kNpcFields), npc_out, kNpcTwins, std::size(kNpcTwins), &off1)) {
            off1 = "an NPC's crafting screen is not available: " + off1;
        } else if (npc_hud != l.hud || !l.screen[KILN_UI_ENTITY_SCREEN_NPC_CRAFTING] ||
                   npc_npc != l.screen[KILN_UI_ENTITY_SCREEN_NPC_CRAFTING] || npc_dialog <= 0 || npc_dialog > 0xff ||
                   !sig_symbol("ui/EntityNpcGate", &l.npc_gate)) {
            off1 = "an NPC's crafting screen is not available: the game's NPC window does not agree with Kiln's HUD "
                   "screens on this build, or its gate did not resolve";
            l.npc_gate = 0;
        } else {
            l.dialog = static_cast<uint8_t>(npc_dialog);
            l.kinds |= 1u << KILN_UI_ENTITY_SCREEN_NPC_CRAFTING;
        }
    }
    if (!off1.empty()) logf(KILN_LOG_WARN, "ui.entity_screens: %s", off1.c_str());
    std::string off2;
    int64_t chest_target = 0, chest_entity = 0, altar_hud = 0;
    int64_t* chest_out[] = {&chest_target, &l.models, &l.count, &l.stride, &chest_entity};
    int64_t* factory_out[] = {&l.row, &l.base_valid};
    int64_t* altar_out[] = {&altar_hud, &l.altar_level, &l.altar_base};
    const bool chest = kind_on(kChestRow, kChestFields, std::size(kChestFields), chest_out, kChestTwins,
                               std::size(kChestTwins), &off2) &&
                       chest_target == l.target && chest_entity == l.entity;
    if (chest && l.screen[KILN_UI_ENTITY_SCREEN_STORAGE_CHEST]) l.kinds |= 1u << KILN_UI_ENTITY_SCREEN_STORAGE_CHEST;
    if (chest && kind_on(kFactoryRow, kFactoryFields, std::size(kFactoryFields), factory_out, kFactoryTwins,
                         std::size(kFactoryTwins), &off2) &&
        l.screen[KILN_UI_ENTITY_SCREEN_FACTORY])
        l.kinds |= 1u << KILN_UI_ENTITY_SCREEN_FACTORY;
    if (kind_on(kAltarRow, kAltarFields, std::size(kAltarFields), altar_out, kAltarTwins, std::size(kAltarTwins),
                &off2) &&
        altar_hud == l.hud && l.screen[KILN_UI_ENTITY_SCREEN_FLAME_ALTAR])
        l.kinds |= 1u << KILN_UI_ENTITY_SCREEN_FLAME_ALTAR;
    // v4: the altar's pages, on the altar and their own feature; each page's screen (kiln.types) inside the altar UI's
    // range of its pages on this build
    if (l.kinds & (1u << KILN_UI_ENTITY_SCREEN_FLAME_ALTAR)) {
        int64_t from = 0, span = 0;
        int64_t* pages_out[] = {&from, &span};
        std::string off3;
        if (!kind_on(kAltarPagesRow, kAltarPagesFields, std::size(kAltarPagesFields), pages_out, nullptr, 0, &off3) ||
            from < 0 || from > UINT8_MAX || span < 0 || span > UINT8_MAX) {
            logf(KILN_LOG_WARN, "ui.entity_screens: an altar's pages are not available: %s",
                 off3.empty() ? "its range is not a byte's" : off3.c_str());
        } else {
            std::string outside;
            for (uint32_t k = KILN_UI_ENTITY_SCREEN_ALTAR_UPGRADE; k <= KILN_UI_ENTITY_SCREEN_ALTAR_ITEM_PICKUP; ++k) {
                if (!l.screen[k]) continue;  // not named on this build (logged above)
                if (static_cast<uint8_t>(l.screen[k] + from) <= span)
                    l.kinds |= 1u << k;
                else
                    outside += std::string(outside.empty() ? "" : ", ") + kHudNames[k];
            }
            if (!outside.empty())
                logf(KILN_LOG_WARN, "ui.entity_screens: the altar UI does not draw %s as its pages on this build: those "
                                    "pages stay off", outside.c_str());
        }
    }
    // every v2 kind needs the client's own view of the press rules (review-es2): without it none opens
    const Env& ev = env();
    const bool readers = ev.client_world && ev.component && ev.template_component && ev.singleton && ev.call_permissions;
    // the fields it reads, the build's by name (kiln.types), each of the width Kiln reads
    const auto field_at = [](const ViewField& f, int64_t* out) {
        uint64_t at = 0;
        uint32_t size = 0;
        if (!env().type_field || !env().type_field(f.type, f.field, &at, &size) || size != f.size || at > INT32_MAX)
            return false;
        *out = static_cast<int64_t>(at);
        return true;
    };
    const bool fields_known = field_at(kViewOffered, &l.offered) && field_at(kViewLockItem, &l.lock_item) &&
                              field_at(kViewLockPermission, &l.lock_permission);
    if (!readers || !fields_known || !kind_on(kViewRow, nullptr, 0, nullptr, kViewTwins, std::size(kViewTwins), &off2) ||
        !sig_symbol("ui/EntityViewPermissions", &l.perms)) {
        if (!readers) off2 = "the client world's readers (GetComponent, GetTemplateComponent) did not resolve";
        else if (!fields_known)
            off2 = "kiln.types does not describe ClientInteractionOffer.isOffered, InteractionLock.requiredItem and "
                   "requiredPermission as Kiln reads them on this build";
        if (l.kinds & kV2Kinds) off2 = "chests, factories and altars need the client's view of the press rules: " + off2;
        l.kinds &= ~kV2Kinds;
        l.perms = 0;
    }
    if (!off2.empty())
        logf(KILN_LOG_WARN, "ui.entity_screens: a chest, factory or altar screen is not available: %s", off2.c_str());
    if (l.perms) {
        std::string q;
        l.view_item = env().feature_open && env().feature_open(kViewItemRow) && env().qualified &&
                      env().qualified(kViewItemRow, &q);
        if (l.view_item && !field_at(kViewItemUsed, &l.item_used)) {
            l.view_item = false;
            q = "kiln.types does not describe ClientInteractionLock.itemUsed as Kiln reads it";
        }
        if (!l.view_item)
            logf(KILN_LOG_INFO, "ui.entity_screens: this game build has no client state of a lock's item (%s): a chest, "
                                "factory or altar whose lock needs an item stays closed", q.c_str());
    }
    // kiln.ui publishes kiln.ui after the core started: not there yet is no verdict
    if (!g_tick) {
        if (!env().subscribe_ui_tick || !env().subscribe_ui_tick(&on_tick, nullptr))
            return *why = "kiln.ui's UI tick is not there (yet): the game's UI integration is off or not started", false;
        g_tick = true;
    }
    g_layout = l;  // everything the handler reads, before the hook can call it
    g_install_requested = true;
    return true;
}

void install_on_tick() {
    std::lock_guard ik(g_install_mu);
    if (!g_install_requested) return;
    g_install_requested = false;
    {
        std::lock_guard lk(g->mu);
        if (g->ready < 0) return;
    }
    // A first hook goes in on a tick or load thread (kiln_hooks.h): the game's player-UI update runs on this (the main)
    // thread, in the client world's step, never while this post-frame tick runs.
    const KilnGateFunctionsApi* api = gf_api();
    try {
        bool merge_ok = false;
        if (api) {
            g_gf_subs->merge = gf::ui::playerUiUpdate::tap_entityScreenMerge::observe(
                api, 0,
                [](const gf::ui::playerUiUpdate::tap_entityScreenMerge::Event& ev) {
                    handle_merge(reinterpret_cast<uintptr_t>(ev.playData));
                },
                0, 0, kMergeLabel);
            merge_ok = g_gf_subs->merge.ok();
        } else {
            merge_ok = env().hook_mid && env().hook_mid(g_layout.merge, kMergeLabel, &on_merge) == KILN_OK;
        }
        if (!merge_ok) {
            off(KILN_UI_ENTITY_SCREEN_UNAVAILABLE,
                "kiln.hooks refused the hook inside the game's player-UI update (kiln.log says why)");
            return;
        }
    } catch (...) {
        off(KILN_UI_ENTITY_SCREEN_UNAVAILABLE, "installing the hook in the game's player-UI update threw an exception");
        return;
    }
    // NPC crafting: the game's NPC window (kiln#179). Refused: only NPC_CRAFTING goes off (queued ones end UNAVAILABLE).
    if (g_layout.kinds & (1u << KILN_UI_ENTITY_SCREEN_NPC_CRAFTING)) {
        KilnResult rc = KILN_ERR_UNAVAILABLE;
        try {
            if (api) {
                g_gf_subs->npc_gate = gf::ui::entityNpcWindow::tap_npcGate::observe(
                    api, 0,
                    [](const gf::ui::entityNpcWindow::tap_npcGate::Event& ev) {
                        handle_npc_gate(reinterpret_cast<uintptr_t>(ev.npcState),
                                        reinterpret_cast<uintptr_t>(ev.screenTarget));
                    },
                    0, 0, kNpcGateLabel);
                rc = g_gf_subs->npc_gate.ok() ? KILN_OK : KILN_ERR_UNAVAILABLE;
            } else {
                rc = env().hook_mid ? env().hook_mid(g_layout.npc_gate, kNpcGateLabel, &on_npc_gate)
                                    : KILN_ERR_UNAVAILABLE;
            }
        } catch (...) {
            rc = KILN_ERR_INTERNAL;
        }
        if (rc != KILN_OK) {
            const std::string why = "an NPC's crafting screen is not available: kiln.hooks refused the hook in the "
                                    "game's NPC window (kiln.log says why)";
            {
                std::lock_guard lk(g->mu);
                g_npc_off.store(true, std::memory_order_release);
                for (auto it = g->queue.begin(); it != g->queue.end();)
                    if (it->kind == KILN_UI_ENTITY_SCREEN_NPC_CRAFTING) {
                        end_locked(*it, KILN_UI_ENTITY_SCREEN_UNAVAILABLE, KILN_UI_ENTITY_SCREEN_WHY_NONE, why);
                        it = g->queue.erase(it);
                    } else {
                        ++it;
                    }
            }
            logf(KILN_LOG_WARN, "ui.entity_screens: %s", why.c_str());
        }
    }
    bool aborted = false;
    {
        std::lock_guard lk(g->mu);
        if (g->ready < 0) {
            aborted = true;
        } else {
            g->ready = 1;
            g->reason.clear();
            g_on.store(true, std::memory_order_release);
        }
    }
    if (aborted) {
        g_gf_subs->npc_gate.reset();
        g_gf_subs->merge.reset();
        return;
    }
    logf(KILN_LOG_INFO, "ui.entity_screens: kiln-core hooks the game's player-UI update (opens an NPC's or a station's "
                        "crafting screen, and a chest, factory or altar screen or an altar page after the server's yes, "
                        "for the local player on a mod's request, one at a time; kinds %#x)",
         kinds_now());
}

// ---- the table ----

KilnResult KILN_CALL status(KilnUiEntityScreenStatus* out) {
    if (!out || out->size < sizeof(KilnUiEntityScreenStatus)) return KILN_ERR_INVALID_ARGUMENT;
    try {
        std::string why;
        const bool on = ensure(&why);
        std::lock_guard lk(g->mu);
        out->available = on && g->ready >= 0 ? 1 : 0;  // a scheduled install takes requests too
        out->screens = out->available ? kinds_now() : 0;  // each kind that resolved (and whose hooks went in)
        out->pending = static_cast<uint32_t>(g->queue.size());
        copy_reason(out->reason, out->available ? std::string_view() : std::string_view(why.empty() ? g->reason : why));
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

KilnResult request_for(KilnOwner owner, KilnEntity target, uint32_t screen, KilnUiEntityScreenDoneFn done, void* user,
                       uint64_t* id, uint64_t nav) {
    if (!id) return KILN_ERR_INVALID_ARGUMENT;
    *id = 0;
    if (!owner || !target || !screen || !done) return KILN_ERR_INVALID_ARGUMENT;
    try {
        if (!env().client_side || !env().client_side()) return KILN_ERR_UNAVAILABLE;
        if (!env().owner_alive || !env().owner_alive(owner)) return KILN_ERR_REVOKED;
        std::string why;
        if (!ensure(&why)) return KILN_ERR_UNAVAILABLE;
        const uint8_t hud = hud_of(screen);
        if (!hud || !(kinds_now() & (1u << screen))) return KILN_ERR_UNAVAILABLE;  // not opened here (status().screens)
        ClientNow c{};
        const bool in_world = env().client && env().client(&c) && c.local_player != 0;
        std::lock_guard lk(g->mu);
        if (g->ready < 0) return KILN_ERR_UNAVAILABLE;  // off meanwhile; a scheduled install still takes requests
        // The only queue bound is the ABI representation: KilnUiEntityScreenStatus.pending is uint32_t.
        // Mod requests have no arbitrary Kiln-side cap (the HUD still processes them one at a time).
        if (g->queue.size() >= UINT32_MAX) return KILN_ERR_BUFFER_TOO_SMALL;
        // under the lock: an owner retired after this check has its request removed by entity_screens_owner_retired
        if (!env().owner_alive(owner)) return KILN_ERR_REVOKED;
        // v3: a switch only of a session still open, under this lock (the nav lock after it): a close the game's update
        // sees meanwhile ends the session before (refused here) or after (its CLOSED drops the switch), never asked
        if (nav && !entity_nav_owns(owner, nav)) return KILN_ERR_NOT_FOUND;
        Request q;
        q.id = ++g->next_id;
        q.owner = owner;
        q.done = done;
        q.user = user;
        q.target = target;
        q.kind = screen;
        q.hud = hud;
        q.session = c.session;
        q.nav = nav;
        if (in_world)
            g->queue.push_back(q);
        else
            not_opened_locked(q, KILN_UI_ENTITY_SCREEN_WHY_NOT_IN_WORLD);  // ends at the next UI tick, never asked
        *id = q.id;
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

KilnResult KILN_CALL request(KilnOwner owner, KilnEntity target, uint32_t screen, KilnUiEntityScreenDoneFn done,
                             void* user, uint64_t* id) {
    return request_for(owner, target, screen, done, user, id, 0);
}

KilnResult KILN_CALL cancel(KilnOwner owner, uint64_t id) {
    if (!owner || !id) return KILN_ERR_INVALID_ARGUMENT;
    try {
        std::lock_guard lk(g->mu);
        for (auto it = g->queue.begin(); it != g->queue.end(); ++it) {
            if (it->id != id) continue;
            if (it->owner != owner) return KILN_ERR_NOT_FOUND;
            // an asked request is not taken back: the game's screen stays as the game has it
            end_locked(*it, KILN_UI_ENTITY_SCREEN_CANCELLED, KILN_UI_ENTITY_SCREEN_WHY_NONE, "the mod cancelled the request");
            g->queue.erase(it);
            return KILN_OK;
        }
        return KILN_ERR_NOT_FOUND;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

// v2: the link to the server (Kiln.Ui's network channel, or its host's own server world).
KilnResult KILN_CALL link(KilnUiEntityScreenAskFn ask, void* user) {
    try {
        std::lock_guard lk(g->mu);
        g->ask = ask;
        g->ask_user = ask ? user : nullptr;
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

// v2: the server's answer. A yes lets the request go through the seam; a refusal ends it with the server's words.
KilnResult KILN_CALL answer(uint64_t id, uint32_t why, const char* reason) {
    if (!id) return KILN_ERR_INVALID_ARGUMENT;
    try {
        std::string text = reason ? std::string(reason) : std::string();
        std::lock_guard lk(g->mu);
        for (auto it = g->queue.begin(); it != g->queue.end(); ++it) {
            if (it->id != id || !(v2(it->kind) || crafting(it->kind)) || it->server != 1) continue;
            if (why == KILN_UI_ENTITY_SCREEN_WHY_NONE && !yes_fresh(*it)) {  // a late yes: dropped, never applied
                end_locked(*it, KILN_UI_ENTITY_SCREEN_NOT_OPENED, KILN_UI_ENTITY_SCREEN_WHY_NOT_CONFIRMED,
                           "the server's yes came too late to open on (ask again)");
                g->queue.erase(it);
                return KILN_OK;
            }
            if (why == KILN_UI_ENTITY_SCREEN_WHY_NONE) {
                it->server = 2;
                it->frames = 0;  // the game's own wait starts now
                it->wait_why = KILN_UI_ENTITY_SCREEN_WHY_NO_UPDATE;
                return KILN_OK;
            }
            // a refusal the server can tell; anything else is its generic no
            const bool known = (why >= KILN_UI_ENTITY_SCREEN_WHY_NO_INVENTORY && why <= KILN_UI_ENTITY_SCREEN_WHY_NOT_CONFIRMED) ||
                               why == KILN_UI_ENTITY_SCREEN_WHY_PROTECTED;
            end_locked(*it, KILN_UI_ENTITY_SCREEN_NOT_OPENED, known ? why : KILN_UI_ENTITY_SCREEN_WHY_NOT_CONFIRMED, text);
            g->queue.erase(it);
            return KILN_OK;
        }
        return KILN_ERR_NOT_FOUND;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

const KilnUiEntityScreensApi g_api = {{sizeof(KilnUiEntityScreensApi), KILN_UI_ENTITY_SCREENS_VERSION}, &status,
                                      &request, &cancel, &link, &answer, &entity_nav_status, &entity_nav_begin,
                                      &entity_nav_set, &entity_nav_switch, &entity_nav_end};

}  // namespace entscreens

const KilnUiEntityScreensApi* entity_screens_table() { return &entscreens::g_api; }

void entity_screens_boot() {
    if (!env().client_side || !env().client_side()) return;
    std::string q;
    if (env().qualified && env().qualified(entscreens::kRow, &q)) return;
    entscreens::refuse("the game's screens about an entity are not measured on this game build: " +
                           (q.empty() ? std::string("no measured-build qualification") : q),
                       true);
}

void entity_screens_owner_retired(KilnOwner owner) {
    std::lock_guard lk(entscreens::g->mu);
    auto& s = *entscreens::g;
    std::erase_if(s.queue, [owner](const entscreens::Request& q) { return q.owner == owner; });
    std::erase_if(s.ended, [owner](const entscreens::Ended& e) { return e.owner == owner; });
}

// v3 (ui_native_entity_nav.cpp): what a navigation session needs of the open path.
bool entity_screens_ensure(std::string* why) {
    try {
        return entscreens::ensure(why);
    } catch (...) {
        return *why = "kiln.ui.entityscreens could not answer", false;
    }
}
uint32_t entity_screens_kinds() { return entscreens::kinds_now(); }  // after entity_screens_ensure said yes
bool entity_screens_off(std::string* why) {
    std::lock_guard lk(entscreens::g->mu);
    if (entscreens::g->ready >= 0) return false;
    *why = entscreens::g->reason;
    return true;
}
uint8_t entity_screen_hud(uint32_t kind) { return entscreens::hud_of(kind); }
KilnResult entity_screens_request_for(KilnOwner owner, KilnEntity target, uint32_t screen, KilnUiEntityScreenDoneFn done,
                                      void* user, uint64_t* id, uint64_t nav) {
    return entscreens::request_for(owner, target, screen, done, user, id, nav);
}

void entity_screens_reset_for_tests() {
    std::lock_guard ik(entscreens::g_install_mu);
    *entscreens::g_gf_subs = entscreens::EntScreensGfSubs{};
    delete entscreens::g;
    entscreens::g = new entscreens::State;
    entscreens::g_tick = false;
    entscreens::g_install_requested = false;
    entscreens::g_on.store(false);
    entscreens::g_npc_off.store(false);
    entscreens::g_layout = entscreens::Layout{};
    entscreens::t_in_merge = false;
}

}  // namespace kiln::uivalues
