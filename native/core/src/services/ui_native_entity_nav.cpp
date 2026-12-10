// SPDX-License-Identifier: MIT
// gate: binder localUi (the game's own UI kiln.ui.entityscreens v3 steers on this client: the navigation bar of the
// entity screen the local player sees, rebuilt in the game's UI frame; a session is kept with its owner and nothing of
// it reaches another player; DESIGN 8.1 G15)
// kiln.ui.entityscreens v3 (abi/services/kiln_ui_entity_screens.h, since 0.2.0-dev.32.16, kiln#181): a mod's navigation
// session over an NPC's crafting screen (HudScreenType 27) or a station's (25): the mod's own entries in the screen's
// top navigation bar in place of the game's (the NPC's name | Item Upgrades | Manual Crafting | Backpack | Skills), moved
// by the game's own navigation, and the player's pick reported to the mod. Evidence:
// sigdb/symbols/client.d/ui-entity-nav.json (clients 26430625, 27054636, 27063612 and 27093864, static analysis;
// native/services/ui/tests/ui_entity_screens_nav_sigdb_test.py), docs/re/game-ui.md "Entity screen navigation".
//
// What the game does: each UI frame the screen's header calls the bar's provider u64* Tabs(u8 hud, List* out), which
// pushes the bar's entries (64 bytes each: a hidden byte, a frame-id part, the label's string view and hash, a selected
// byte, three marker bytes; the game's look in the rest) into the header's list with the list's push, and returns the
// screen's tab selection (a u64 in the UI's data: which tab the screen's content shows; 0 its crafting menu). The header
// draws each entry with the tab button and gives the returned pointer to its navigation scope: Q/E, LB/RB and the mouse
// read and write the selection there (clamped to the list), and the screen's content follows it the next frame.
//
//   raw  ui/EntityNavTabs   the provider (.pdata function start; its only caller is the header). While a session's
//                           screen shows (its HUD screen, its entity: the player-UI update's merge point says so, below)
//                           and the game's provider built a bar for that HUD screen: after the game's provider, Kiln
//                           takes the game's first entry as the look, empties the list (count 0) and pushes the
//                           session's entries with the game's push (each a copy of the look: shown, Kiln's label, the
//                           session's selection marked, no markers); puts the screen's own selection back on its
//                           crafting menu (0, the first tab) when it is not there; and returns Kiln's selection (a u64
//                           of Kiln's, never freed) instead of the screen's. The game's input then moves Kiln's entries
//                           and writes Kiln's selection; the game's own entries, their content, input and focus targets
//                           are not there. Anything else: the game's provider's answer as it is.
//   call ui/EntityNavPush   the list's push (count + 1 within its room), under a structured-exception guard. The header's
//                           list has inline room for 10 entries and no allocator: a push past its room is the game's
//                           fatal error ("No allocator set in BaseDynamicArray"), never a grow. Kiln reads the list's
//                           room (its capacity field, ui/entity_nav.capacity) and pushes only what fits: a session with
//                           more entries than the room keeps the game's bar and ends (UNAVAILABLE, off: never measured
//                           so; KILN_UI_ENTITY_NAV_MAX is within the room on every measured build, the qualification).
//   mid  (ui.entity_screens' merge point, ui_native_entity_screens.cpp on_merge) the local player's play data, first as
//                           the game left it: a shown session whose screen is not up any more ends CLOSED before the
//                           open path's own work, and its switches the game was not asked for yet are dropped (NOT_OPENED,
//                           REPLACED; kiln#181, bisdat's review of 32.16: a switch asked there put a screen back over the
//                           player's back). Then after that work: a waiting session shows when the HUD shows its screen
//                           about its entity (SHOWN); a shown session whose screen is not up any more ends CLOSED (its
//                           switches dropped too). A session's switch (nav_switch: request() with the session, queued
//                           only while the session is open) moves the session's screen at the ask.
//   tick kiln.ui's UI tick   installs the link (first use only schedules it), reports the player's pick (SELECTED), ends
//                           a session whose world changed or whose screen did not show in KILN_UI_ENTITY_NAV_WAIT_FRAMES,
//                           and delivers every event once, outside the game's update and drawing.
//
// Restored without Kiln doing anything: the game's provider rebuilds its bar every frame, so the frame after a session
// ends (closed, ended by its mod, its mod unloaded, a world change, off) the game's own bar and selection are back; the
// screen's own selection is the crafting menu Kiln left it on. No game pointer is kept.
//
// Fail safe: a server, a client build this was not measured on (the sigdb qualification of ui.entity_screens.nav: the
// builds and every value measured on each), a name or value that did not resolve, a provider HUD value that is not Kiln's,
// an entry larger than Kiln's room or a field outside it, the open path (ui.entity_screens) off, or a refused link leave
// it off (nav_status says why, the row ui.entity_screens.nav is reported off, nav_begin answers UNAVAILABLE). A fault of
// the push or a write turns it off for the session: the session ends FAILED, the game's bar is back.
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "ui_values_internal.h"
#include "game_functions/ui.g.h"

namespace kiln::uivalues {
namespace entnav {

constexpr const char* kNavRow = "ui.entity_screens.nav";
constexpr const char* kTabsLabel = "ui.entity_screens/NavTabs";
// The bar's values, each its build's measured value (the qualification): the provider's two HUD screens, the list's
// count field, an entry's size (a shift), the fields Kiln writes in it, and the list's capacity field (its room).
constexpr const char* kNavFields[] = {"ui/entity_nav.npc",      "ui/entity_nav.station",   "ui/entity_nav.count",
                                      "ui/entity_nav.shift",    "ui/entity_nav.selected",  "ui/entity_nav.text",
                                      "ui/entity_nav.text_hash", "ui/entity_nav.mark_a",   "ui/entity_nav.mark_b",
                                      "ui/entity_nav.mark_c",   "ui/entity_nav.capacity"};
// ui.entity_screens' play data fields (its qualification checked them): what tells a session's screen at the merge point
constexpr const char* kPlayFields[] = {"ui/entity_screens.target", "ui/entity_screens.hud", "ui/entity_screens.entity"};
constexpr size_t kEntryRoom = 256;  // kiln-game-value: not a game value: Kiln's room for one entry (an entry must fit)
constexpr uint32_t kCrafting = (1u << KILN_UI_ENTITY_SCREEN_NPC_CRAFTING) | (1u << KILN_UI_ENTITY_SCREEN_STATION_CRAFTING);
constexpr bool crafting_kind(uint32_t kind) {
    return kind == KILN_UI_ENTITY_SCREEN_NPC_CRAFTING || kind == KILN_UI_ENTITY_SCREEN_STATION_CRAFTING;
}

struct Layout {
    uintptr_t tabs = 0, push = 0;
    int64_t count = 0, capacity = 0, selected = 0, text = 0, mark_a = 0, mark_b = 0, mark_c = 0;
    size_t entry = 0;                         // 1 << shift
    int64_t target = 0, hud = 0, entity = 0;  // the play data's fields
};
Layout g_layout;  // written before the link is published (ensure, then install_on_tick)

struct Session {
    uint64_t id = 0;
    KilnOwner owner = 0;
    KilnUiEntityNavEventFn events = nullptr;
    void* user = nullptr;
    uint32_t target = 0, kind = 0;
    uint8_t hud = 0;                     // Kiln's HudScreenType of kind
    uint64_t world = 0;                  // kiln.client's client session it was begun in
    bool shown = false;                  // its screen came up: the game draws its entries
    uint32_t frames = 0;                 // UI frames it waited for its screen
    std::vector<text::GameText> labels;  // the text store's permanent bytes
    uint64_t selected = 0;               // the selection the mod last set or the player last picked (reported)
};
struct Event {
    KilnOwner owner = 0;
    KilnUiEntityNavEventFn fn = nullptr;
    void* user = nullptr;
    KilnUiEntityNavEvent e{};
};
struct State {
    std::mutex mu;  // everything below; never held while game code, the open path or an event callback runs
    bool has = false;
    Session s;
    std::vector<Event> out;  // delivered at the next UI tick
    uint64_t next_id = 0;
    int ready = 0;  // 0: not decided (or only "not yet"), 1: on, -1: off for the session (reason)
    std::string reason;
};
State* g = new State;  // never destroyed: the game's UI frame may run while the process ends

std::mutex g_install_mu;           // the link goes in once (lock order: g_install_mu, the open path's locks, g->mu)
bool g_tick = false;               // subscribed to kiln.ui's UI tick (g_install_mu)
bool g_install_requested = false;  // first use schedules the link for the next post-frame UI tick (g_install_mu)
std::atomic<bool> g_on{false};     // the link is in and steers
// The selection the game's header reads and writes while a session shows (it gets this address in place of the
// screen's own). Kiln's, never freed: a frame that still holds the address writes here, harmlessly.
std::atomic<uint64_t> g_sel{0};
static_assert(sizeof(std::atomic<uint64_t>) == sizeof(uint64_t) && std::atomic<uint64_t>::is_always_lock_free);
using TabsFn = uintptr_t (*)(uint8_t hud, uintptr_t list);
TabsFn g_next = nullptr;  // the game's provider (kiln.hooks sets it before it links)

struct EntNavGfSubs {
    gf::Subscription tabs_after;
};
EntNavGfSubs* g_gf_subs = new EntNavGfSubs;

void copy_reason(char (&out)[KILN_UI_ENTITY_SCREENS_REASON], std::string_view why) {
    size_t n = std::min(why.size(), sizeof out - 1);
    while (n > 0 && n < why.size() && (static_cast<unsigned char>(why[n]) & 0xC0) == 0x80) --n;  // a whole character
    if (n) std::memcpy(out, why.data(), n);
    out[n] = 0;
}

// An event of the session, delivered at the next UI tick (lock held).
void emit_locked(uint32_t kind, uint32_t why, std::string_view text) {
    const Session& s = g->s;
    Event ev;
    ev.owner = s.owner;
    ev.fn = s.events;
    ev.user = s.user;
    ev.e.size = sizeof ev.e;
    ev.e.kind = kind;
    ev.e.session = s.id;
    ev.e.target = s.target;
    ev.e.screen = s.kind;
    ev.e.selected = static_cast<uint32_t>(s.selected);
    ev.e.why = why;
    copy_reason(ev.e.reason, text);
    g->out.push_back(ev);
}
// The session ends (lock held): ENDED is its last event; the game's own bar is back at the next UI frame.
void end_locked(uint32_t why, std::string_view text) {
    if (!g->has) return;
    emit_locked(KILN_UI_ENTITY_NAV_ENDED, why, text);
    g->has = false;
    g->s = Session{};
}

const char* end_text(uint32_t why) {
    switch (why) {
        case KILN_UI_ENTITY_NAV_END_CLOSED:
            return "the screen closed or another took the HUD (the player's back, death, a teleport, another "
                   "interaction or screen request)";
        case KILN_UI_ENTITY_NAV_END_NOT_SHOWN: return "the screen did not show in the wait (open it with the session)";
        case KILN_UI_ENTITY_NAV_END_WORLD_CHANGED: return "the game's world changed (or no local player is in one)";
        case KILN_UI_ENTITY_NAV_END_BY_MOD: return "the mod ended the session";
        default: return "";
    }
}

// Off for the session (lock not held): the session ends with `why`; kiln.log and the row say so once.
void off(uint32_t why, const std::string& text) {
    bool first = false;
    {
        std::lock_guard lk(g->mu);
        g_on.store(false, std::memory_order_release);
        first = g->ready >= 0;
        g->ready = -1;
        g->reason = text;
        end_locked(why, text);
    }
    if (!first) return;
    logf(KILN_LOG_ERROR, "ui.entity_screens.nav: entity screens' navigation sessions are off for this session: %s",
         text.c_str());
    if (env().row_off) env().row_off(kNavRow, text.c_str());
}

// Not available, for good (lock not held): the reason, once in kiln.log, and the row off when asked.
bool refuse(const std::string& why, bool row) {
    {
        std::lock_guard lk(g->mu);
        if (g->ready < 0) return false;
        g->ready = -1;
        g->reason = why;
    }
    logf(KILN_LOG_WARN, "ui.entity_screens.nav: entity screens' navigation sessions are not available to mods: %s",
         why.c_str());
    if (row && env().row_off) env().row_off(kNavRow, why.c_str());
    return false;
}

// ---- the game's UI frame: the bar's provider (the client's main thread) ----

// After the game's provider built its bar for HUD screen `hud` into `list` and answered `own` (the screen's selection):
// the session's bar instead, when its screen shows. The lock is not held while the game's push runs.
uintptr_t steer(uint8_t hud, uintptr_t list, uintptr_t own) {
    text::GameText labels[KILN_UI_ENTITY_NAV_MAX];
    size_t n = 0;
    uint64_t pick = 0;
    {
        std::lock_guard lk(g->mu);
        if (g->ready < 0 || !g->has || !g->s.shown || g->s.hud != hud) return own;
        n = std::min<size_t>(g->s.labels.size(), KILN_UI_ENTITY_NAV_MAX);
        std::copy_n(g->s.labels.begin(), n, labels);
        pick = std::min<uint64_t>(g_sel.load(std::memory_order_acquire), n ? n - 1 : 0);
    }
    const Layout& l = g_layout;
    uint64_t count = 0, room = 0;
    uintptr_t data = 0;
    // the list's entries (its data pointer is the list's first field: the push reads it so), their count and its room
    if (!n || !game_read(list + l.count, &count) || !count || !game_read(list, &data) || !data ||
        !game_read(list + l.capacity, &room))
        return own;
    // Kiln's entries only within the list's room: a push past it would be the game's fatal error (no allocator), so a
    // session that does not fit keeps the game's bar, before anything is written (never on a measured build)
    if (room < n || count > room) {
        off(KILN_UI_ENTITY_NAV_END_UNAVAILABLE, "the game's navigation list has room for " + std::to_string(room) +
                                                     " entries, not the session's " + std::to_string(n) +
                                                     " (the game's bar stays)");
        return own;
    }
    uint8_t look[kEntryRoom];
    if (!env().read || !env().read(look, data, l.entry)) return own;  // the game's first entry: the bar's look
    const uint64_t zero = 0;
    if (!env().write || !env().write(list + l.count, &zero, sizeof zero)) {
        off(KILN_UI_ENTITY_NAV_END_FAILED, "writing the game's navigation list faulted inside Kiln's call");
        return own;
    }
    uint32_t pushed = 0;
    // nothing of Kiln's in the list: the game's own entries back as they were (a push that faulted part-way leaves a
    // copy of the game's first entry with Kiln's label: still an entry the game can draw)
    const auto restore = [&] {
        if (!pushed && !env().write(list + l.count, &count, sizeof count))
            off(KILN_UI_ENTITY_NAV_END_FAILED, "writing the game's navigation list faulted inside Kiln's call");
    };
    for (size_t i = 0; i < n; ++i) {
        uint8_t entry[kEntryRoom];
        std::memcpy(entry, look, l.entry);
        entry[0] = 0;  // kiln-game-value: sigdb ui/EntityNavButton (pins the hidden byte at +0: shown)
        std::memcpy(entry + l.text, &labels[i], sizeof labels[i]);  // the string view and its hash (text_hash checked)
        entry[l.selected] = i == pick ? 1 : 0;
        entry[l.mark_a] = entry[l.mark_b] = entry[l.mark_c] = 0;
        uint64_t rax = 0;
        if (!env().call_entity_nav_push || !env().call_entity_nav_push(l.push, list, entry, &rax)) {
            off(KILN_UI_ENTITY_NAV_END_FAILED, "the game's navigation list push faulted inside Kiln's call");
            restore();
            return pushed ? reinterpret_cast<uintptr_t>(&g_sel) : own;
        }
        if (!rax) break;  // not pushed (never within the room): the bar shows what was pushed
        ++pushed;
    }
    if (!pushed) {
        restore();
        return own;
    }
    // the screen's own selection back on its first tab, the crafting menu, which the session's screen shows (a fault:
    // off for the session; this frame's bar is Kiln's entries, so Kiln's selection)
    uint64_t was = 0;
    if (game_read(own, &was) && was != 0 && !env().write(own, &zero, sizeof zero))
        off(KILN_UI_ENTITY_NAV_END_FAILED, "writing the screen's tab selection faulted inside Kiln's call");
    return reinterpret_cast<uintptr_t>(&g_sel);
}

uintptr_t hk_tabs(uint8_t hud, uintptr_t list) {
    const uintptr_t own = g_next(hud, list);
    if (!own || !list || !g_on.load(std::memory_order_acquire)) return own;  // null: the header draws no bar
    try {
        return steer(hud, list, own);
    } catch (...) {
        off(KILN_UI_ENTITY_NAV_END_FAILED, "Kiln's navigation bar threw an exception");
        return own;
    }
}

// ---- the game's player-UI update (ui.entity_screens' merge point; the client's main thread) ----

// The local player's play data at the merge point. `before`: as the game left it, before the open path's own work in
// this update (kiln#181, bisdat's review of 32.16): a shown session whose screen is not up any more (the player's back,
// Escape, death, a teleport, another interaction, the game's own close) ends CLOSED here, before the open path could ask
// the game for one of its switches, which would put a screen back over the close. After that work: a waiting session
// shows when the HUD shows its screen about its entity; a shown session whose screen is not up any more ends. Answers the
// id of the session that ended CLOSED (0: none): the open path drops its switches not asked yet.
uint64_t update(uintptr_t play, bool before) {
    if (!g_on.load(std::memory_order_acquire)) return 0;
    {
        std::lock_guard lk(g->mu);
        if (!g->has || g->ready < 0) return 0;
    }
    ClientNow c{};
    if (!env().client || !env().client(&c) || !c.local_player) return 0;
    const Layout& l = g_layout;
    uint32_t entity = 0, target = 0;
    uint8_t hud = 0;
    // play.entity is the last update's own entity: only the local player's play data tells
    if (!game_read(play + l.entity, &entity) || entity != c.local_player) return 0;
    if (!game_read(play + l.hud, &hud) || !game_read(play + l.target, &target)) return 0;
    std::lock_guard lk(g->mu);
    if (!g->has || g->ready < 0) return 0;
    Session& s = g->s;
    if (s.world != c.session) {  // its switches end with their own world check (WORLD_CHANGED), never asked
        end_locked(KILN_UI_ENTITY_NAV_END_WORLD_CHANGED, end_text(KILN_UI_ENTITY_NAV_END_WORLD_CHANGED));
        return 0;
    }
    const bool up = hud == s.hud && target == s.target;
    if (!s.shown) {
        if (!up || before) return 0;  // not yet (bounded by the UI tick); it shows after the open path asked for it
        s.shown = true;
        s.frames = 0;
        g_sel.store(s.selected, std::memory_order_release);
        emit_locked(KILN_UI_ENTITY_NAV_SHOWN, 0, "");
        return 0;
    }
    if (up) return 0;
    const uint64_t id = s.id;
    end_locked(KILN_UI_ENTITY_NAV_END_CLOSED, end_text(KILN_UI_ENTITY_NAV_END_CLOSED));
    return id;
}

// ---- the link, once, on a post-frame UI tick ----

void install_on_tick() {
    std::lock_guard ik(g_install_mu);
    if (!g_install_requested) return;
    g_install_requested = false;
    {
        std::lock_guard lk(g->mu);
        if (g->ready < 0) return;
    }
    // A first hook goes in on a tick or load thread (kiln_hooks.h): the game's UI frame runs on this (the main) thread,
    // never while this post-frame tick runs. kiln.hooks sets the continuation before it publishes the detour.
    bool installed = false;
    if (const KilnGateFunctionsApi* api = gf_api()) {
        try {
            g_gf_subs->tabs_after = gf::ui::entityNavTabs::after(
                api, 0,
                [](gf::ui::entityNavTabs::AfterEvent& ev) {
                    const uintptr_t own = reinterpret_cast<uintptr_t>(ev.result());
                    const uintptr_t list = reinterpret_cast<uintptr_t>(ev.list);
                    if (!own || !list || !g_on.load(std::memory_order_acquire)) return;
                    try {
                        const uintptr_t out = steer(ev.hudScreen, list, own);
                        if (out != own) ev.set_result(reinterpret_cast<void*>(out));
                    } catch (...) {
                        off(KILN_UI_ENTITY_NAV_END_FAILED, "Kiln's navigation bar threw an exception");
                    }
                },
                0, 0, kTabsLabel);
            installed = g_gf_subs->tabs_after.ok();
        } catch (...) {
            installed = false;
        }
    } else {
        KilnResult rc = KILN_ERR_UNAVAILABLE;
        try {
            if (env().hook_raw)
                rc = env().hook_raw(g_layout.tabs, kTabsLabel, 0, reinterpret_cast<void*>(&hk_tabs),
                                    reinterpret_cast<void**>(&g_next));
        } catch (...) {
            rc = KILN_ERR_INTERNAL;
        }
        installed = (rc == KILN_OK && g_next != nullptr);
    }
    if (!installed) {
        off(KILN_UI_ENTITY_NAV_END_UNAVAILABLE,
            "kiln.hooks refused the link on the game's navigation bar of an entity screen (kiln.log says why)");
        return;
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
        g_gf_subs->tabs_after.reset();
        return;
    }
    logf(KILN_LOG_INFO, "ui.entity_screens.nav: kiln-core links the game's navigation bar of an NPC's and a station's "
                        "crafting screen (a mod's entries in place of the game's while its session's screen shows)");
}

// kiln.ui's UI tick, after the game's UI frame: the link, the player's pick, the bounded wait, every event once.
void on_tick(uint64_t, void*) {
    install_on_tick();
    // the open path off for the session (a fault, its refused hook): the session ends with it (its lock, not ours)
    std::string base;
    const bool base_off = entity_screens_off(&base);
    std::vector<Event> out;
    {
        std::lock_guard lk(g->mu);
        if (g->has) {
            Session& s = g->s;
            ClientNow c{};
            if (base_off) {
                end_locked(KILN_UI_ENTITY_NAV_END_UNAVAILABLE, "the game's screens about an entity went off: " + base);
            } else if (env().client && env().client(&c) && (!c.local_player || c.session != s.world)) {
                end_locked(KILN_UI_ENTITY_NAV_END_WORLD_CHANGED, end_text(KILN_UI_ENTITY_NAV_END_WORLD_CHANGED));
            } else if (!s.shown) {
                if (++s.frames >= KILN_UI_ENTITY_NAV_WAIT_FRAMES)
                    end_locked(KILN_UI_ENTITY_NAV_END_NOT_SHOWN, end_text(KILN_UI_ENTITY_NAV_END_NOT_SHOWN));
            } else {
                // the game's navigation wrote Kiln's selection in this frame: the player's pick
                const uint64_t now = g_sel.load(std::memory_order_acquire);
                if (now != s.selected && now < s.labels.size()) {
                    s.selected = now;
                    emit_locked(KILN_UI_ENTITY_NAV_SELECTED, 0, "");
                }
            }
        }
        out.swap(g->out);
    }
    for (const Event& ev : out) {
        if (env().owner_alive && !env().owner_alive(ev.owner)) continue;  // revoked since: no call
        if (env().call_entity_nav_event && env().call_entity_nav_event(ev.fn, &ev.e, ev.user)) continue;
        const std::string mod = env().owner_name ? env().owner_name(ev.owner) : std::string("?");
        logf(KILN_LOG_WARN, "ui.entity_screens.nav: the event callback of %s faulted (session %llu, event %u)",
             mod.c_str(), static_cast<unsigned long long>(ev.e.session), ev.e.kind);
    }
}

// True when sessions can begin (the link in or scheduled); else *why says why not. Any thread: no patching here.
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
        if (!env().qualified || !env().qualified(kNavRow, &q))
            return *why = "an entity screen's navigation bar is not measured on this game build: " +
                          (q.empty() ? std::string("no measured-build qualification") : q),
                   refuse(*why, true);
    }
    // kiln.caps' row (the client gate may hold it): not a verdict for the session
    if (!env().row_available || !env().row_available(kNavRow))
        return *why = "kiln.caps shows ui.entity_screens.nav unavailable (its sigdb feature, or the client gate holds it)",
               false;
    if (!env().feature_open || !env().feature_open(kNavRow))
        return *why = "the sigdb feature ui.entity_screens.nav did not resolve on this game build", refuse(*why, true);
    // the open path: its hook at the player-UI update's merge point tells a session's screen
    std::string base;
    if (!entity_screens_ensure(&base))
        return *why = "the game's screens about an entity are not available: " + base, false;
    if (!env().client_world || !env().component)
        return *why = "the client world's crafting component lookup is not available", refuse(*why, true);
    Layout l;
    if (!sig_symbol("ui/EntityNavTabs", &l.tabs) || !sig_symbol("ui/EntityNavPush", &l.push))
        return *why = "the game's navigation bar provider or its list's push did not resolve", refuse(*why, true);
    int64_t v[std::size(kNavFields)] = {};
    for (size_t i = 0; i < std::size(kNavFields); ++i)  // each its build's measured value (the qualification above)
        if (!sig_constant(kNavFields[i], &v[i]))
            return *why = std::string(kNavFields[i]) + " did not resolve", refuse(*why, true);
    const int64_t npc = v[0], station = v[1], shift = v[3];
    l.count = v[2];
    l.capacity = v[10];
    l.selected = v[4];
    l.text = v[5];
    l.mark_a = v[7];
    l.mark_b = v[8];
    l.mark_c = v[9];
    // the provider's HUD screens are Kiln's; an entry fits Kiln's room and every field Kiln writes is inside it, after the
    // hidden byte; the label's hash follows its view as in the game's string view (Kiln's text::GameText)
    const bool fits = shift > 0 && (int64_t{1} << std::min<int64_t>(shift, 62)) <= static_cast<int64_t>(kEntryRoom);
    l.entry = fits ? size_t{1} << shift : 0;
    const auto inside = [&](int64_t at, int64_t n) { return at > 0 && at + n <= static_cast<int64_t>(l.entry); };
    if (npc != entity_screen_hud(KILN_UI_ENTITY_SCREEN_NPC_CRAFTING) ||
        station != entity_screen_hud(KILN_UI_ENTITY_SCREEN_STATION_CRAFTING) || !fits || l.count <= 0 ||
        l.capacity <= 0 || l.capacity == l.count ||
        !inside(l.selected, 1) || !inside(l.mark_a, 1) || !inside(l.mark_b, 1) || !inside(l.mark_c, 1) ||
        !inside(l.text, static_cast<int64_t>(sizeof(text::GameText))) ||
        v[6] != l.text + static_cast<int64_t>(offsetof(text::GameText, fnv)))
        return *why = "the game's navigation bar does not agree with Kiln's HUD screens or entry room on this build",
               refuse(*why, true);
    int64_t* play[] = {&l.target, &l.hud, &l.entity};
    for (size_t i = 0; i < std::size(kPlayFields); ++i)
        if (!sig_constant(kPlayFields[i], play[i]))
            return *why = std::string(kPlayFields[i]) + " did not resolve", refuse(*why, true);
    // kiln.ui publishes kiln.ui after the core started: not there yet is no verdict
    if (!g_tick) {
        if (!env().subscribe_ui_tick || !env().subscribe_ui_tick(&on_tick, nullptr))
            return *why = "kiln.ui's UI tick is not there (yet): the game's UI integration is off or not started", false;
        g_tick = true;
    }
    g_layout = l;  // everything the link reads, before it can be called
    g_install_requested = true;
    return true;
}

// The kinds a session can be over now (after ensure said yes): the crafting kinds the open path takes.
uint32_t kinds() { return entity_screens_kinds() & kCrafting; }
bool takes(uint32_t kind) { return crafting_kind(kind) && (kinds() & (1u << kind)) != 0; }

// The labels of `nav`, checked: OK and *out their views (interned for the owner's mod when `intern`).
KilnResult labels_of(KilnOwner owner, const KilnUiEntityNav* nav, bool intern, std::vector<text::GameText>* out) {
    if (!nav || nav->size < sizeof(KilnUiEntityNav) || nav->count == 0 || nav->count > KILN_UI_ENTITY_NAV_MAX ||
        nav->selected >= nav->count || !nav->labels)
        return KILN_ERR_INVALID_ARGUMENT;
    std::vector<std::string_view> seen;
    for (uint32_t i = 0; i < nav->count; ++i) {
        const char* p = nav->labels[i];
        if (!p) return KILN_ERR_INVALID_ARGUMENT;
        const size_t n = strnlen(p, KILN_UI_ENTITY_NAV_LABEL + 1);
        const std::string_view label(p, n);
        if (n == 0 || n > KILN_UI_ENTITY_NAV_LABEL || !text::valid_utf8(label)) return KILN_ERR_INVALID_ARGUMENT;
        // the game tells a bar's entries apart by their text (an entry's frame id is its label's hash): never twice
        if (std::find(seen.begin(), seen.end(), label) != seen.end()) return KILN_ERR_INVALID_ARGUMENT;
        seen.push_back(label);
    }
    if (!intern) return KILN_OK;
    const std::string mod = env().owner_name ? env().owner_name(owner) : std::string();
    for (const std::string_view label : seen) {
        KilnUiTextId id = 0;
        const KilnResult rc = text::intern(mod, label, &id);
        if (rc != KILN_OK) return rc;
        text::GameText t{};
        if (!text::game_text(id, &t)) return KILN_ERR_INTERNAL;
        out->push_back(t);
    }
    return KILN_OK;
}

bool open_of(KilnOwner owner, uint64_t session) {  // lock held
    return g->has && g->s.id == session && g->s.owner == owner;
}

}  // namespace entnav

// ---- the table's v3 members ----

KilnResult KILN_CALL entity_nav_status(KilnUiEntityNavStatus* out) {
    using namespace entnav;
    if (!out || out->size < sizeof(KilnUiEntityNavStatus)) return KILN_ERR_INVALID_ARGUMENT;
    try {
        std::string why, base;
        const bool on = ensure(&why);
        const bool base_off = entity_screens_off(&base);
        const uint32_t screens = on && !base_off ? kinds() : 0;
        std::lock_guard lk(g->mu);
        out->available = on && !base_off && g->ready >= 0 && screens ? 1 : 0;  // a scheduled link takes sessions too
        out->screens = out->available ? screens : 0;
        out->open = g->has ? 1 : 0;
        std::string text = why.empty() ? g->reason : why;
        if (base_off) text = "the game's screens about an entity are off: " + base;
        if (on && !base_off && !screens) text = "neither an NPC's nor a station's crafting screen opens on this build";
        copy_reason(out->reason, out->available ? std::string_view() : std::string_view(text));
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

KilnResult KILN_CALL entity_nav_begin(KilnOwner owner, KilnEntity target, uint32_t screen, const KilnUiEntityNav* nav,
                                      KilnUiEntityNavEventFn events, void* user, uint64_t* session) {
    using namespace entnav;
    if (!session) return KILN_ERR_INVALID_ARGUMENT;
    *session = 0;
    if (!owner || !target || !screen || !events) return KILN_ERR_INVALID_ARGUMENT;
    try {
        if (labels_of(owner, nav, false, nullptr) != KILN_OK) return KILN_ERR_INVALID_ARGUMENT;
        if (!env().client_side || !env().client_side()) return KILN_ERR_UNAVAILABLE;
        if (!env().owner_alive || !env().owner_alive(owner)) return KILN_ERR_REVOKED;
        std::string why, base;
        if (!ensure(&why) || entity_screens_off(&base)) return KILN_ERR_UNAVAILABLE;
        const uint8_t hud = entity_screen_hud(screen);
        if (!hud || !takes(screen)) return KILN_ERR_UNAVAILABLE;  // not over this kind (nav_status().screens)
        {
            std::lock_guard lk(g->mu);
            if (g->has) return KILN_ERR_BUFFER_TOO_SMALL;  // before the labels are charged to the mod
        }
        std::vector<text::GameText> labels;
        const KilnResult rc = labels_of(owner, nav, true, &labels);
        if (rc != KILN_OK) return rc;
        ClientNow c{};
        if (env().client) env().client(&c);  // no local player: the UI tick ends it WORLD_CHANGED
        std::lock_guard lk(g->mu);
        if (g->ready < 0) return KILN_ERR_UNAVAILABLE;  // off meanwhile; a scheduled link still takes sessions
        if (g->has) return KILN_ERR_BUFFER_TOO_SMALL;
        // under the lock: an owner retired after this check has its session removed by entity_nav_owner_retired
        if (!env().owner_alive(owner)) return KILN_ERR_REVOKED;
        Session s;
        s.id = ++g->next_id;
        s.owner = owner;
        s.events = events;
        s.user = user;
        s.target = target;
        s.kind = screen;
        s.hud = hud;
        s.world = c.session;
        s.labels = std::move(labels);
        s.selected = nav->selected;
        g->s = std::move(s);
        g->has = true;
        g_sel.store(nav->selected, std::memory_order_release);
        *session = g->s.id;
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

KilnResult KILN_CALL entity_nav_set(KilnOwner owner, uint64_t session, const KilnUiEntityNav* nav) {
    using namespace entnav;
    if (!owner || !session) return KILN_ERR_INVALID_ARGUMENT;
    try {
        if (labels_of(owner, nav, false, nullptr) != KILN_OK) return KILN_ERR_INVALID_ARGUMENT;
        {
            std::lock_guard lk(g->mu);
            if (!open_of(owner, session)) return KILN_ERR_NOT_FOUND;
        }
        std::vector<text::GameText> labels;
        const KilnResult rc = labels_of(owner, nav, true, &labels);
        if (rc != KILN_OK) return rc;
        std::lock_guard lk(g->mu);
        if (!open_of(owner, session)) return KILN_ERR_NOT_FOUND;
        g->s.labels = std::move(labels);
        g->s.selected = nav->selected;
        g_sel.store(nav->selected, std::memory_order_release);  // the mod's selection: not a pick of the player's
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

KilnResult KILN_CALL entity_nav_switch(KilnOwner owner, uint64_t session, KilnEntity target, uint32_t screen,
                                       KilnUiEntityScreenDoneFn done, void* user, uint64_t* id) {
    using namespace entnav;
    if (!id) return KILN_ERR_INVALID_ARGUMENT;
    *id = 0;
    if (!owner || !session || !target || !screen || !done) return KILN_ERR_INVALID_ARGUMENT;
    try {
        {
            std::lock_guard lk(g->mu);
            if (!open_of(owner, session)) return KILN_ERR_NOT_FOUND;
        }
        if (!takes(screen)) return KILN_ERR_UNAVAILABLE;  // a session is over a crafting screen only
        // the open path's request, told to follow at its ask (entity_nav_asked); not under this lock (lock order)
        return entity_screens_request_for(owner, target, screen, done, user, id, session);
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

KilnResult KILN_CALL entity_nav_end(KilnOwner owner, uint64_t session) {
    using namespace entnav;
    if (!owner || !session) return KILN_ERR_INVALID_ARGUMENT;
    try {
        std::lock_guard lk(g->mu);
        if (!open_of(owner, session)) return KILN_ERR_NOT_FOUND;
        end_locked(KILN_UI_ENTITY_NAV_END_BY_MOD, end_text(KILN_UI_ENTITY_NAV_END_BY_MOD));
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

uint64_t entity_nav_update(uintptr_t play, bool before) { return entnav::update(play, before); }

bool entity_nav_source_ready(uintptr_t play, uint64_t session) {
    using namespace entnav;
    uint32_t target = 0;
    {
        std::lock_guard lk(g->mu);
        if (!g->has || g->s.id != session || !g->s.shown) return true;
        target = g->s.target;
    }
    ClientNow c{};
    uint32_t entity = 0;
    if (!env().client || !env().client(&c) || !c.local_player ||
        !game_read(play + g_layout.entity, &entity) || entity != c.local_player)
        return false;
    // The same per-entity component the game's later hydration reads. Its absence is not proof of a close (a live
    // entity can lose the component), so leave this update to the game. If the entity vanished, target maintenance
    // clears it and the next merge observes CLOSED before dispatch. No game pointer or session reference escapes.
    constexpr uint32_t hash = [] {
        uint32_t h = 0x811c9dc5u;
        for (char c : std::string_view("keen::ecs::ClientCraftingInteraction"))
            h = (h ^ static_cast<uint8_t>(c)) * 0x1000193u;
        return h;
    }();
    const uintptr_t world = env().client_world ? env().client_world() : 0;
    return world && env().component && env().component(world, hash, target);
}

// The open path queues a switch of the owner's `session` (its lock held: this lock is taken after it, never before), so
// a close the game's update sees on another thread meanwhile ends the session either before this (the switch is refused)
// or after it (its CLOSED drops the switch): never asked once the session closed.
bool entity_nav_owns(KilnOwner owner, uint64_t session) {
    using namespace entnav;
    std::lock_guard lk(g->mu);
    return open_of(owner, session);
}

// The open path asked the game for a session's switch (its lock held: this lock is taken after it, never before).
void entity_nav_asked(uint64_t session, uint32_t target, uint32_t kind) {
    using namespace entnav;
    std::lock_guard lk(g->mu);
    if (!g->has || g->s.id != session) return;  // ended meanwhile: an ordinary request
    g->s.target = target;
    g->s.kind = kind;
    g->s.hud = entity_screen_hud(kind);
}

void entity_nav_boot() {
    using namespace entnav;
    if (!env().client_side || !env().client_side()) return;
    std::string q;
    if (env().qualified && env().qualified(kNavRow, &q)) return;
    refuse("an entity screen's navigation bar is not measured on this game build: " +
               (q.empty() ? std::string("no measured-build qualification") : q),
           true);
}

void entity_nav_owner_retired(KilnOwner owner) {
    using namespace entnav;
    std::lock_guard lk(g->mu);
    if (g->has && g->s.owner == owner) {  // its session ends without a call; the game's bar is back next frame
        g->has = false;
        g->s = Session{};
    }
    std::erase_if(g->out, [owner](const Event& e) { return e.owner == owner; });
}

void entity_nav_reset_for_tests() {
    using namespace entnav;
    std::lock_guard ik(g_install_mu);
    *g_gf_subs = entnav::EntNavGfSubs{};
    delete g;
    g = new entnav::State;
    g_tick = false;
    g_install_requested = false;
    g_on.store(false);
    g_sel.store(0);
    g_next = nullptr;
    g_layout = entnav::Layout{};
}

}  // namespace kiln::uivalues
