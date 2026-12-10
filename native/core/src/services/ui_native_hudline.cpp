// SPDX-License-Identifier: MIT
// gate: binder localUi (the game's own HUD memory kiln.ui.hudline hooks and draws into on this client, beside
// kiln.ui.values and its siblings: the client-owned kind localUi, schema/registry/localUi.json; its texts are Kiln.Blocks'
// notices, it has no mod caller of its own (an internal service), and nothing of it reaches another player; DESIGN 8.1 G15)
// kiln.ui.hudline v1 (abi/services/kiln_ui_hudline.h, since 0.2.0-dev.31.35; Living Legends #41): Kiln's lines in the
// game's +XP column and its centre banner, for Kiln.Blocks' notices (NoticePlace.GameLine, NoticePlace.Banner). The rules
// are in ui_hudline_core.h; this gives them the game (client 26430625: sigdb/symbols/client.d/ui-game-hud.json, the
// evidence in docs/re/game-ui.md "The HUD's experience line").
//
//   mid ui/LootLogXpUpdateCall (0xc240f1)  LootLogWindow's call of XpLineUpdate(state) -> bool. Kiln makes the call itself
//                                          (the target the site's own bytes name, so a module that redirected the call
//                                          stays in it) and returns past it with the game's answer OR "Kiln has a line on
//                                          screen": a yes opens the column and reaches the draw call. Banners go into the
//                                          game's centre ring from here (inside the game's UI frame, where UiApp is set).
//   mid ui/LootLogXpDrawCall (0xc2442f)    the call of XpLineDraw(state), taken when the answer was yes. Kiln calls the
//                                          game's line only when the game's own answer was yes (else it would draw XP +0),
//                                          then draws its rows the way XpLineDraw draws its label, one child frame each,
//                                          and returns past the call.
// Both sites are 5-byte E8 calls; no function entry is touched, and the game's line state (the 0xf8-byte block of
// "lootLogRoot") is passed through as it came and never written. The window is not built on menu screens (an NPC's
// dialogue, the inventory, the map): nothing here runs then, so a line or banner posted under a menu waits and shows
// when the menu closes (Living Legends #42).
//
// Fail safe: a kind whose feature did not resolve, another client build (ui.values' layout_supported), a site that is not
// the game's E8 call, a refused hook, or a hook kiln.hooks wrote as a 14-byte jump (the byte after the call is then inside
// it) leaves that kind off (one kiln.log line, the row off). A draw or a call of the game that faults turns the kinds it
// serves off for the session; the hooks then leave the game's calls to run as they are. A row's begin and end frame calls
// are inside one guarded draw; a fault between them ends the row's child frame under a guard of its own (best effort: an
// open frame is the game's fatal layout assert at the column's end), and the lines stay off instead of retrying.
#include <algorithm>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>

#include "ui_hudline_core.h"
#include "ui_values_internal.h"
#include "game_functions/ui.g.h"

namespace kiln::uivalues {
namespace hl {

constexpr const char* kLinesRow = "ui.hud.lines";
constexpr const char* kBannerRow = "ui.hud.banner";
constexpr uint64_t kFnvBasis = 0xcbf29ce484222325ull;
// kiln-game-value: not a game value: Kiln's own stack buffer for one centre entry; the build's entry
// (ui/center.entryBytes) and the fields Kiln writes in it (ui/center.new, main, second, sound) must fit
constexpr int64_t kEntryCap = 0x100;
constexpr size_t kSoundBytes = 16;  // the sound reference both drawers' patterns copy whole (one movups)
constexpr uint32_t kBoth = KILN_UI_HUDLINE_LINES | KILN_UI_HUDLINE_BANNER;
const char kEmpty[] = "";

struct Layout {
    NativeTextLayout text_layout;
    uintptr_t update_site = 0, draw_site = 0, update_fn = 0, draw_fn = 0;  // the targets the sites' bytes name
    uintptr_t child = 0, plate = 0, margins_fn = 0, line = 0, text_draw = 0, frame_end = 0, ui_app = 0, push = 0;
    uintptr_t child_ret = 0, setup_ret = 0;  // NativeTextLine's child frame interval (a fault's unwind)
    int32_t frame_open = 0, frame_closed = 0;
    int64_t config = 0, data = 0, style = 0, shown = 0, small = 0, node = 0, flags = 0, size = 0;
    int64_t ring = 0, head = 0, tail = 0, capacity = 0, door_type = 0, door_sound = 0;
    int64_t entry = 0, e_new = 0, e_main = 0, e_second = 0, e_sound = 0;  // the centre entry's size and fields (sigdb)
    uint8_t margins[16] = {};
};
Layout g_l;
hudline::Queue* g_q = new hudline::Queue;  // never destroyed: the UI thread may draw while the process ends
std::mutex g_mu;                           // prepare
std::atomic<uint32_t> g_ready{0};          // the kinds on now
uint32_t g_tried = 0;                      // the kinds prepare looked at (g_mu)
// A site's hook: not in; in and Kiln's own (a 5-byte jump over the call: Kiln returns to the byte after it); in but left to
// the game (kiln.hooks wrote a 14-byte jump, which covers the byte after the call too: the handler never moves rip there).
enum Hooked : uint8_t { kNotIn = 0, kOurs, kLeft };
Hooked g_update_hooked = kNotIn, g_draw_hooked = kNotIn;  // written under g_mu before g_ready's release

struct HudLineGfSubs {
    gf::Subscription draw_call;
    gf::Subscription update_call;

    // Tear down update_call before draw_call (reverse install order).
    void reset() noexcept {
        update_call.reset();
        draw_call.reset();
    }
};
HudLineGfSubs* g_gf_subs = new HudLineGfSubs;

struct Site {  // this thread's HUD frame between the two calls
    bool armed = false;  // the update call ran in this frame (the draw call pairs with it)
    bool game = false;   // the game's own answer
    bool kiln = false;   // Kiln has a line on screen this frame
};
thread_local Site t_site;

void off(uint32_t kinds, const char* why) {
    const uint32_t was = g_ready.fetch_and(~kinds, std::memory_order_acq_rel);
    if (was & kinds & KILN_UI_HUDLINE_LINES) {
        logf(KILN_LOG_ERROR, "ui.hud.lines: Kiln's lines in the game's +XP column are off for this session: %s. Notices "
                             "placed there show at the top of the screen instead", why);
        if (env().row_off) env().row_off(kLinesRow, why);
    }
    if (was & kinds & KILN_UI_HUDLINE_BANNER) {
        logf(KILN_LOG_ERROR, "ui.hud.banner: Kiln's banners in the game's centre messages are off for this session: %s. "
                             "Notices placed there show at the top of the screen instead", why);
        if (env().row_off) env().row_off(kBannerRow, why);
    }
}

// Not installed: the reason, once per kind, and the row off.
void refuse(uint32_t kinds, const char* why) {
    for (uint32_t k : {KILN_UI_HUDLINE_LINES, KILN_UI_HUDLINE_BANNER}) {
        if (!(kinds & k)) continue;
        const char* row = k == KILN_UI_HUDLINE_LINES ? kLinesRow : kBannerRow;
        logf(KILN_LOG_WARN, "%s: not available: %s. Notices placed %s show at the top of the screen instead", row, why,
             k == KILN_UI_HUDLINE_LINES ? "in the game's +XP column" : "as a banner");
        if (env().row_off) env().row_off(row, why);
    }
}

// The target of the game's own E8 call at `site` (5 bytes, read from live memory); 0 when it is not one.
uintptr_t call_target(uintptr_t site) {
    uint8_t b[5] = {};
    if (!env().read || !env().read(b, site, sizeof b) || b[0] != 0xE8) return 0;
    int32_t rel = 0;
    std::memcpy(&rel, b + 1, 4);
    return static_cast<uintptr_t>(static_cast<intptr_t>(site + 5) + rel);
}

// After kiln.hooks put its hook on `site`: true when the site starts with the 5-byte jump (E9; E8 = nothing written over
// the call, the host tests' fake), so the byte after the call is still an instruction of the game's. Without memory near
// the game kiln.hooks writes a 14-byte jump (FF 25 + an address) that covers the next instructions too.
bool returns_past(uintptr_t site) {
    uint8_t b = 0;
    return env().read && env().read(&b, site, 1) && (b == 0xE9 || b == 0xE8);
}

bool load_update(std::string* why) {
    uintptr_t update = 0, update_fn = 0;
    if (!sig_symbol("ui/LootLogXpUpdateCall", &update) || !sig_symbol("ui/XpLineUpdate", &update_fn))
        return *why = "LootLogWindow's call of the game's experience line (ui/LootLogXpUpdateCall) did not resolve", false;
    const uintptr_t target = call_target(update);
    if (!target)
        return *why = "ui/LootLogXpUpdateCall is not a call any more (another module patched it)", false;
    // Either kind uses these fields on the UI thread. Resolve them once before publishing the update hook.
    if (!sig_symbol("ui/UiApp", &g_l.ui_app) || !sig_constant("ui/ui.config", &g_l.config) || g_l.config < 0)
        return *why = "the game's UI config did not resolve", false;
    g_l.update_site = update;
    g_l.update_fn = target;
    if (g_l.update_fn != update_fn)
        logf(KILN_LOG_INFO, "ui.hud: LootLogWindow's call of XpLineUpdate leads to 0x%llx, not the game's 0x%llx (another "
                            "module redirected it): Kiln calls through it", static_cast<unsigned long long>(g_l.update_fn),
             static_cast<unsigned long long>(update_fn));
    return true;
}

bool load_lines(std::string* why) {
    Layout& l = g_l;
    if (!load_native_text_layout(&l.text_layout))
        return *why = "the native text/frame constructor extent is missing or too large", false;
    const int32_t bytes = l.text_layout.text_bytes;
    uintptr_t margins = 0;
    int64_t text_obj = 0;
    uintptr_t draw_fn = 0;
    if (!sig_symbol("ui/LootLogXpDrawCall", &l.draw_site) || !sig_symbol("ui/XpLineDraw", &draw_fn) ||
        !(l.draw_fn = call_target(l.draw_site)))
        return *why = "LootLogWindow's call of XpLineDraw (ui/LootLogXpDrawCall) did not resolve or is not a call", false;
    if (l.draw_fn != draw_fn)
        logf(KILN_LOG_INFO, "ui.hud: XpLineDraw leads to 0x%llx, not the game's 0x%llx: Kiln calls through it",
             static_cast<unsigned long long>(l.draw_fn), static_cast<unsigned long long>(draw_fn));
    if (!sig_symbol("ui/UiChildFrame", &l.child) || !sig_symbol("ui/UiPlate", &l.plate) ||
        !sig_symbol("ui/UiNodeMargins", &l.margins_fn) || !sig_symbol("ui/XpLabelMargins", &margins) ||
        !sig_symbol("ui/NativeTextLine", &l.line) || !sig_symbol("ui/NativeTextDraw", &l.text_draw) ||
        !sig_symbol("ui/UiFrameEnd", &l.frame_end))
        return *why = "a function of the label's recipe did not resolve", false;
    if (!sig_constant("ui/xp.textObj", &text_obj) ||
        !sig_constant("ui/xp.labelStyle", &l.style) || !sig_constant("ui/xp.textShown", &l.shown) ||
        !sig_constant("ui/xp.smallSize", &l.small) || !sig_constant("ui/xp.textNode", &l.node) ||
        !sig_constant("ui/xp.textFlags", &l.flags) || !sig_constant("ui/xp.textSize", &l.size))
        return *why = "a field of the label's recipe did not resolve", false;
    // the captures are relative to XpLineDraw's frame; the fields are the object's
    l.shown -= text_obj, l.node -= text_obj, l.flags -= text_obj, l.size -= text_obj;
    if (l.style < 0 || l.small < 0 || l.shown < 0 || l.shown >= bytes || l.node < 0 ||
        l.node + 8 > bytes || l.flags < 0 || l.flags + 2 > bytes || l.size < 0 ||
        l.size + 4 > bytes)
        return *why = "a field of the label's recipe lies outside the text object", false;
    if (!env().read || !env().read(l.margins, margins, sizeof l.margins))
        return *why = "the label's margins (ui/XpLabelMargins) cannot be read", false;
    // a fault inside a row unwinds NativeTextLine's own child frame only where the build says it is open
    int64_t open = 0, closed = 0;
    if (!sig_symbol("ui/NativeTextLineChildRet", &l.child_ret) || !sig_symbol("ui/NativeTextLineSetupRet", &l.setup_ret) ||
        !sig_constant("ui/frame.open", &open) || !sig_constant("ui/textline.closed", &closed))
        return *why = "NativeTextLine's child frame interval or flags did not resolve", false;
    if (l.child_ret <= l.line || l.setup_ret <= l.child_ret || l.setup_ret - l.line > 0x1000 || open < 0 ||
        open >= bytes || closed < 0 || closed >= bytes || open == closed)
        return *why = "NativeTextLine's child frame interval or flags are not ones Kiln can unwind", false;
    l.frame_open = static_cast<int32_t>(open), l.frame_closed = static_cast<int32_t>(closed);
    return true;
}

// The entry as Kiln fills it: type (u32 at +0), the new byte, the main and the second text (GameText each) and the sound
// reference, each inside the build's entry, none overlapping another, the entry inside Kiln's buffer.
bool entry_fits(int64_t entry, int64_t at_new, int64_t at_main, int64_t at_second, int64_t at_sound) {
    if (entry <= 0 || entry > kEntryCap) return false;
    struct Span { int64_t at, n; };
    const int64_t text = static_cast<int64_t>(sizeof(text::GameText));
    const Span f[] = {{0, 4}, {at_new, 1}, {at_main, text}, {at_second, text}, {at_sound, int64_t(kSoundBytes)}};
    for (size_t i = 0; i < std::size(f); ++i) {
        if (f[i].at < 0 || f[i].at > entry - f[i].n) return false;
        for (size_t j = 0; j < i; ++j)
            if (f[i].at < f[j].at + f[j].n && f[j].at < f[i].at + f[i].n) return false;
    }
    return true;
}

bool load_banner(std::string* why) {
    Layout& l = g_l;
    int64_t entry = 0;
    if (!sig_symbol("ui/CenterMessagePush", &l.push))
        return *why = "the centre messages' push (ui/CenterMessagePush) did not resolve", false;
    if (!sig_constant("ui/ui.data", &l.data) ||
        !sig_constant("ui/center.ring", &l.ring) || !sig_constant("ui/center.head", &l.head) ||
        !sig_constant("ui/center.tail", &l.tail) || !sig_constant("ui/center.capacity", &l.capacity) ||
        !sig_constant("ui/center.entryBytes", &entry) || !sig_constant("ui/center.doorType", &l.door_type) ||
        !sig_constant("ui/center.doorSound", &l.door_sound))
        return *why = "a constant of the centre ring did not resolve", false;
    if (!sig_constant("ui/center.new", &l.e_new) || !sig_constant("ui/center.main", &l.e_main) ||
        !sig_constant("ui/center.second", &l.e_second) || !sig_constant("ui/center.sound", &l.e_sound))
        return *why = "the centre entry's fields (the drawers' ui/center.new, main, second, sound) did not resolve", false;
    if (l.capacity <= 0 || l.capacity > 64 || l.door_type < 0 || l.door_type > 16 || l.ring < 0 || l.head < 0 ||
        l.tail < 0 || l.door_sound < 0 || l.data < 0)
        return *why = "the centre ring's layout is not one Kiln can use (a ring of 1..64, a type 0..16)", false;
    if (!entry_fits(entry, l.e_new, l.e_main, l.e_second, l.e_sound))
        return *why = "the centre entry's fields do not fit its size on this build, or overlap", false;
    l.entry = entry;
    return true;
}

// ---- the game's UI thread ----

// The game's centre ring as CenterMessagePush reads it: its UI data block (the ring's identity) and the ring's counters.
struct Ring {
    uintptr_t data = 0;
    uint64_t head = 0, tail = 0;
};
bool read_ring(Ring* out) {
    uintptr_t app = 0, data = 0;
    uint64_t valid = 0;
    if (!game_read(g_l.ui_app, &app) || !game_read(app + static_cast<uintptr_t>(g_l.data), &data) || !game_read(data, &valid) ||
        !valid)
        return false;
    const uintptr_t ring = data + static_cast<uintptr_t>(g_l.ring);
    out->data = data;
    return game_read(ring + static_cast<uintptr_t>(g_l.head), &out->head) &&
           game_read(ring + static_cast<uintptr_t>(g_l.tail), &out->tail);
}

// The banners: those the game has popped let go of their texts; then one more into the ring when it has room (the
// door-unlocked message's entry with Kiln's text). Called only while a banner waits or is in the ring.
void push_banner() {
    Ring ring;
    if (!read_ring(&ring)) return;
    const auto capacity = static_cast<uint64_t>(g_l.capacity);
    if (ring.head < ring.tail || ring.head - ring.tail > capacity) return;
    if (!g_q->ring_seen(ring.data, ring.head, ring.tail, capacity) || ring.head - ring.tail == capacity) return;
    uintptr_t app = 0, cfg = 0;
    alignas(16) uint8_t e[kEntryCap] = {};
    if (!game_read(g_l.ui_app, &app) || !game_read(app + static_cast<uintptr_t>(g_l.config), &cfg) || !cfg ||
        !env().read(e + g_l.e_sound, cfg + static_cast<uintptr_t>(g_l.door_sound), kSoundBytes)) return;
    hudline::Row r;
    if (!g_q->next_banner(&r)) return;
    const uint32_t type = static_cast<uint32_t>(g_l.door_type);
    std::memcpy(e, &type, 4);
    e[g_l.e_new] = 1;  // new: the drawer plays the sound once and starts the message
    const text::GameText main{r.p, r.n, r.fnv}, second{kEmpty, 0, kFnvBasis};
    std::memcpy(e + g_l.e_main, &main, sizeof main);
    std::memcpy(e + g_l.e_second, &second, sizeof second);
    // The entry keeps the text pointer in this physical slot until popped.
    g_q->in_ring(r, ring.data, ring.head % capacity);
    uint64_t rax = 0;
    if (!env().call_game || !env().call_game(g_l.push, reinterpret_cast<uintptr_t>(e), 0, &rax))
        off(KILN_UI_HUDLINE_BANNER, "the game's centre message push faulted");  // its text stays: the ring may hold it
}

bool draw_row(const hudline::Row& r, uintptr_t cfg) {
    HudLineDraw d;
    d.layout = g_l.text_layout;
    d.child_fn = g_l.child, d.line_fn = g_l.line, d.margins_fn = g_l.margins_fn, d.plate_fn = g_l.plate;
    d.draw_fn = g_l.text_draw, d.end_fn = g_l.frame_end;
    d.style = cfg + static_cast<uintptr_t>(g_l.style);
    d.text = text::GameText{r.p, r.n, r.fnv};
    d.shown = static_cast<int32_t>(g_l.shown), d.node = static_cast<int32_t>(g_l.node);
    d.flags = static_cast<int32_t>(g_l.flags), d.size_field = static_cast<int32_t>(g_l.size);
    d.child_ret = g_l.child_ret, d.setup_ret = g_l.setup_ret, d.frame_open = g_l.frame_open, d.frame_closed = g_l.frame_closed;
    std::memcpy(d.margins, g_l.margins, sizeof d.margins);
    if (!env().read || !env().read(&d.small_size, cfg + static_cast<uintptr_t>(g_l.small), 4)) return false;
    return env().draw_hud_line && env().draw_hud_line(&d);
}

void handle_update_call(uintptr_t xp_state, uint64_t& should_draw, uint64_t& next_ip) {
    t_site = Site{};
    const uint32_t ready = g_ready.load(std::memory_order_acquire);
    if (!(ready & kBoth)) return;  // off: the game's own call runs (the trampoline)
    uint64_t rax = 0;
    if (!env().call_game || !env().call_game(g_l.update_fn, xp_state, 0, &rax)) {
        // the game's function faulted inside Kiln's call: it ran (part of it), so it is not run again
        off(kBoth, "the game's experience line update faulted inside Kiln's call");
        should_draw = 0;
        next_ip = g_l.update_site + 5;
        return;
    }
    Site s;
    s.armed = (ready & KILN_UI_HUDLINE_LINES) != 0;
    s.game = (rax & 0xFF) != 0;
    const double now = env().now_ms ? env().now_ms() : 0;
    bool banners = false;
    const bool on_screen = g_q->frame(now, &banners);
    s.kiln = s.armed && on_screen;
    t_site = s;
    if ((ready & KILN_UI_HUDLINE_BANNER) && banners) push_banner();
    should_draw = s.game || s.kiln ? 1 : 0;
    next_ip = g_l.update_site + 5;
}

void KILN_CALL on_update_call(KilnRegisters* r, void*) {
    if (!r) return;
    handle_update_call(r->rcx, r->rax, r->rip);
}

void handle_draw_call(uintptr_t xp_state, uint64_t& next_ip) {
    const Site s = t_site;
    t_site = Site{};
    // Only an update with the lines hook installed and published can arm this frame.
    if (!s.armed) return;
    if (s.game) {
        uint64_t rax = 0;
        if (!env().call_game || !env().call_game(g_l.draw_fn, xp_state, 0, &rax)) {
            off(kBoth, "the game's experience line draw faulted inside Kiln's call");
            next_ip = g_l.draw_site + 5;
            return;
        }
    }
    if (s.kiln && (g_ready.load(std::memory_order_acquire) & KILN_UI_HUDLINE_LINES)) {
        uintptr_t app = 0, cfg = 0;
        if (game_read(g_l.ui_app, &app) && game_read(app + static_cast<uintptr_t>(g_l.config), &cfg) && cfg) {
            const double now = env().now_ms ? env().now_ms() : 0;
            bool failed = false;
            g_q->draw(now, [&](const hudline::Row& row) {
                if (draw_row(row, cfg)) return true;
                failed = true;
                return false;
            });
            if (failed) {
                off(KILN_UI_HUDLINE_LINES, "drawing a line in the +XP column faulted");
                g_q->clear_display(false);
            }
        }
    }
    next_ip = g_l.draw_site + 5;
}

void KILN_CALL on_draw_call(KilnRegisters* r, void*) {
    if (!r) return;
    handle_draw_call(r->rcx, r->rip);
}

// ---- the table ----

KilnResult KILN_CALL prepare(uint32_t kinds, KilnUiHudLineState* out) {
    if (!out || out->size < sizeof(KilnUiHudLineState)) return KILN_ERR_INVALID_ARGUMENT;
    if (!env().client_side || !env().client_side()) return KILN_ERR_UNAVAILABLE;
    try {
        std::lock_guard lk(g_mu);
        const uint32_t want = kinds & kBoth & ~g_tried;
        if (want) {
            g_tried |= want;
            uint32_t ok = 0;
            std::string why;
            const bool layout = env().layout_supported && env().layout_supported();
            if (!layout) {
                refuse(want, "the HUD's private layout is not measured for this client build");
            } else {
                uint32_t open = 0;
                for (uint32_t k : {KILN_UI_HUDLINE_LINES, KILN_UI_HUDLINE_BANNER}) {
                    const char* row = k == KILN_UI_HUDLINE_LINES ? kLinesRow : kBannerRow;
                    if (!(want & k)) continue;
                    if (env().feature_open && env().feature_open(row)) open |= k;
                    else refuse(k, "its sigdb feature did not resolve on this game build, or the client gate holds it");
                }
                if (open && g_update_hooked == kNotIn && !load_update(&why)) {
                    refuse(open, why.c_str());
                    open = 0;
                }
                if ((open & KILN_UI_HUDLINE_LINES) && !load_lines(&why)) {
                    refuse(KILN_UI_HUDLINE_LINES, why.c_str());
                    open &= ~KILN_UI_HUDLINE_LINES;
                }
                if ((open & KILN_UI_HUDLINE_BANNER) && !load_banner(&why)) {
                    refuse(KILN_UI_HUDLINE_BANNER, why.c_str());
                    open &= ~KILN_UI_HUDLINE_BANNER;
                }
                // the draw call first: no frame may answer yes for Kiln's lines without Kiln's draw behind it
                const KilnGateFunctionsApi* api = gf_api();
                if ((open & KILN_UI_HUDLINE_LINES) && g_draw_hooked == kNotIn) {
                    bool hooked = false;
                    if (api) {
                        g_gf_subs->draw_call = gf::ui::lootLogWindow::tap_xpDrawCall::modify(
                            api, 0,
                            [](gf::ui::lootLogWindow::tap_xpDrawCall::ModifyEvent& ev) {
                                handle_draw_call(reinterpret_cast<uintptr_t>(ev.xpState), ev.nextIp);
                            },
                            0, 0, "ui.hudline/LootLogXpDrawCall");
                        hooked = g_gf_subs->draw_call.ok();
                    } else {
                        hooked = env().hook_mid &&
                                 env().hook_mid(g_l.draw_site, "ui.hudline/LootLogXpDrawCall", &on_draw_call) == KILN_OK;
                    }
                    if (hooked) {
                        g_draw_hooked = returns_past(g_l.draw_site) ? kOurs : kLeft;
                        if (g_draw_hooked == kLeft) g_gf_subs->draw_call.reset();
                    } else {
                        refuse(KILN_UI_HUDLINE_LINES, "kiln.hooks refused the hook on LootLogWindow's call of XpLineDraw");
                    }
                }
                if ((open & KILN_UI_HUDLINE_LINES) && g_draw_hooked != kOurs) {
                    if (g_draw_hooked == kLeft)
                        refuse(KILN_UI_HUDLINE_LINES, "kiln.hooks wrote a 14-byte jump over LootLogWindow's call of XpLineDraw "
                                                      "(no memory near the game): Kiln cannot return past the call");
                    open &= ~KILN_UI_HUDLINE_LINES;
                }
                if (open && g_update_hooked == kNotIn) {
                    bool hooked = false;
                    if (api) {
                        g_gf_subs->update_call = gf::ui::lootLogWindow::tap_xpUpdateCall::modify(
                            api, 0,
                            [](gf::ui::lootLogWindow::tap_xpUpdateCall::ModifyEvent& ev) {
                                handle_update_call(reinterpret_cast<uintptr_t>(ev.xpState), ev.shouldDraw, ev.nextIp);
                            },
                            0, 0, "ui.hudline/LootLogXpUpdateCall");
                        hooked = g_gf_subs->update_call.ok();
                    } else {
                        hooked = env().hook_mid &&
                                 env().hook_mid(g_l.update_site, "ui.hudline/LootLogXpUpdateCall", &on_update_call) == KILN_OK;
                    }
                    if (hooked) {
                        g_update_hooked = returns_past(g_l.update_site) ? kOurs : kLeft;
                        if (g_update_hooked == kLeft) g_gf_subs->update_call.reset();
                    } else {
                        refuse(open, "kiln.hooks refused the hook on LootLogWindow's call of XpLineUpdate");
                    }
                }
                if (open && g_update_hooked != kOurs) {
                    if (g_update_hooked == kLeft)
                        refuse(open, "kiln.hooks wrote a 14-byte jump over LootLogWindow's call of XpLineUpdate (no memory "
                                     "near the game): Kiln cannot return past the call");
                    open = 0;
                }
                ok = open;
            }
            if (ok) {
                g_ready.fetch_or(ok, std::memory_order_acq_rel);
                logf(KILN_LOG_INFO, "ui.hud: %s%s%s: kiln-core hooks LootLogWindow's calls of the game's experience line "
                                    "(no function entry; the game's line state is never written)",
                     ok & KILN_UI_HUDLINE_LINES ? "lines in the +XP column" : "", ok == kBoth ? " and " : "",
                     ok & KILN_UI_HUDLINE_BANNER ? "banners in the centre messages" : "");
            }
        }
        const auto c = g_q->counts();
        out->ready = g_ready.load(std::memory_order_acquire);
        out->waiting = c.waiting;
        out->shown = c.shown;
        out->banners = c.banners;
        out->reserved = 0;
        out->drawn = c.drawn;
        out->pushed = c.pushed;
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

bool text_ok(KilnStr t) {
    return t.ptr && t.len > 0 && t.len <= KILN_UI_HUDLINE_TEXT && text::valid_utf8(std::string_view(t.ptr, t.len));
}

KilnResult KILN_CALL post_line(KilnStr t, uint32_t tenths) {
    if (!text_ok(t) || tenths < hudline::kMinTenths || tenths > hudline::kMaxTenths) return KILN_ERR_INVALID_ARGUMENT;
    try {
        const auto spans = hudline::split_rows(t.ptr, t.len);
        if (spans.empty()) return KILN_ERR_INVALID_ARGUMENT;
        if (!(g_ready.load(std::memory_order_acquire) & KILN_UI_HUDLINE_LINES)) return KILN_ERR_UNAVAILABLE;
        std::vector<std::string> texts;
        for (size_t i = 0; i < spans.size(); ++i) {
            std::string s(t.ptr + spans[i].at, spans[i].len);
            if (i >= hudline::kRowsPerLine) texts.back() += ' ' + s;  // more rows than a line has: they join its last
            else texts.push_back(std::move(s));
        }
        const std::vector<std::string_view> rows(texts.begin(), texts.end());
        return g_q->post(rows, tenths) ? KILN_OK : KILN_ERR_BUFFER_TOO_SMALL;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

KilnResult KILN_CALL post_banner(KilnStr t) {
    if (!text_ok(t)) return KILN_ERR_INVALID_ARGUMENT;
    try {
        std::string s(t.ptr, t.len);
        std::replace(s.begin(), s.end(), '\n', ' ');
        if (s.find_first_not_of(' ') == std::string::npos) return KILN_ERR_INVALID_ARGUMENT;
        if (!(g_ready.load(std::memory_order_acquire) & KILN_UI_HUDLINE_BANNER)) return KILN_ERR_UNAVAILABLE;
        return g_q->post_banner(s) ? KILN_OK : KILN_ERR_BUFFER_TOO_SMALL;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

const KilnUiHudLineApi g_api = {{sizeof(KilnUiHudLineApi), KILN_UI_HUDLINE_VERSION}, &prepare, &post_line, &post_banner};

}  // namespace hl

const KilnUiHudLineApi* hudline_table() { return &hl::g_api; }

void KILN_CALL hudline_world_event(const KilnWorldEvent* event, void*) {
    if (event && event->kind == KILN_WORLD_CLIENT) hl::g_q->clear_display(true);
}

void hudline_reset_for_tests() {
    std::lock_guard lk(hl::g_mu);
    hl::g_gf_subs->reset();
    delete hl::g_q;
    hl::g_q = new hudline::Queue;
    hl::g_l = hl::Layout{};
    hl::g_ready.store(0);
    hl::g_tried = 0;
    hl::g_update_hooked = hl::g_draw_hooked = hl::kNotIn;
    hl::t_site = hl::Site{};
}

size_t hudline_texts_for_tests() { return hl::g_q->counts().texts; }

}  // namespace kiln::uivalues
