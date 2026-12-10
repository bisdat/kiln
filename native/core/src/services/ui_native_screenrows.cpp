// SPDX-License-Identifier: MIT
// gate: binder localUi (rows a mod draws on the game's own screens on this client, beside kiln.ui.values and its
// siblings: the client-owned kind localUi, schema/registry/localUi.json; Kiln.Ui's GameScreenRows is its managed caller
// and a native plugin may call the table with its own owner; nothing of it reaches another player; DESIGN 8.1 G15)
// kiln.ui.screenrows v1 (abi/services/kiln_ui_screenrows.h, since 0.2.0-dev.32.15, EMBER #14b): a mod's rows on the
// game's own screens, drawn with the game's own widgets; docs/kiln/services/game-screen-rows.md.
//
// A screen is sigdb data (sigdb/symbols/client.d/ui-screen-rows.json): the feature ui.screen_rows.<name>, name a
// keen::HudScreenType name (its value from kiln.types), and under ui/screen_rows.<name>. the sites its rows go to:
//
//   mid values.before / values.after    in the screen's stat list, before or after the game's blocks: Kiln's value rows,
//                                       each drawn with the screen's own block recipe (ScreenValueDraw: the captured
//                                       ValueFrame, ValueWidth with *value_width, ValueRow(label, value, next),
//                                       ValueEnd; the frame is Kiln's buffer, its node at value_node - value_frame)
//   mid actions.before / actions.after  among the screen's menu entries: Kiln's action rows, each the game's menu entry
//                                       ui/SystemMenuEntry(label, 1, 0); its activation is a press for the row's owner
//
// A site the data does not define is a place the screen does not offer. An address two screens share (the Flame
// Altar's stat list serves FlameAltar and AltarUpgrade) is hooked once; a hook draws only the rows of the screen the game
// shows now (UiApp + ui/ui.data -> state, ui/state.ui_state play, state + ui/state.play -> play, play +
// ui/play.hud_screen), read at the draw, so a row never shows on another screen. Every handler changes no register.
//
// Fail closed: no client, no verified build record, a feature that did not resolve or is held, a recipe that does not
// fit Kiln's frame or a refused hook leaves that screen not ready with its reason (one kiln.log line, its row off);
// a fault while drawing turns that screen off. Texts the game is handed live in this thread's ring of copies (several
// frames' worth), never in a caller's buffer.
//
// Presses: the game knows a menu entry by its place among its parent's children (the entry's child frame has id 0), not
// by its label, and reads an activation from the place's last layout. In the one UI frame after the rows at an action
// site changed, a place may still carry what stood there before (the game's own entry, or another row), so a row's press
// counts only when that row, and every row before it at the site, stood in the same places in the site's draw of the UI
// frame before (Screen::placed). Kiln cannot stop the game's own entry from reading a press aimed at a row that just went
// from before it: a row that comes or goes moves the entries after it, as the game's own optional entries do.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <new>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "ui_values_internal.h"
#include "game_functions/ui.g.h"

namespace kiln::uivalues {
namespace sr {

constexpr std::string_view kFeaturePrefix = "ui.screen_rows.";
constexpr const char* kSymbolPrefix = "ui/screen_rows.";
enum Site : uint32_t { kValuesBefore, kValuesAfter, kActionsBefore, kActionsAfter, kSites };
constexpr const char* kSiteNames[kSites] = {"values.before", "values.after", "actions.before", "actions.after"};
constexpr uint32_t kMax = KILN_UI_SCREENROWS_ROWS_MAX;
constexpr uint32_t kText = KILN_UI_SCREENROWS_TEXT;

constexpr uint32_t kind_of(uint32_t site) { return site < kActionsBefore ? KILN_UI_SCREENROW_VALUE : KILN_UI_SCREENROW_ACTION; }
constexpr uint32_t place_of(uint32_t site) { return site % 2 == 0 ? KILN_UI_SCREENROW_BEFORE : KILN_UI_SCREENROW_AFTER; }

struct Placed {  // one action row's place at a site: the owner's row key
    KilnOwner owner = 0;
    uint64_t key = 0;
    bool operator==(const Placed&) const = default;
};
struct Screen {
    std::string name, feature;
    int32_t hud = -1;
    bool tried = false, resolved = false, installed = false, ready = false;
    std::string reason = "not prepared yet";
    uintptr_t site[kSites] = {};
    uintptr_t entry = 0;  // ui/SystemMenuEntry
    ScreenValueDraw value{};
    uint32_t kinds = 0, value_places = 0, action_places = 0;
    // per action site, its last draw: the rows in place order and kiln.ui's UI frame (0 = not known)
    Placed placed[kSites][kMax] = {};
    uint32_t placed_n[kSites] = {};
    uint64_t placed_frame[kSites] = {};
    bool placed_moved[kSites] = {};  // a row came, went or moved at the site in that draw
};
// Where the game keeps the screen it shows (the same reads as kiln.ui.chest's).
struct Now {
    uintptr_t app = 0;
    int64_t data = 0, play = 0, ui_state = 0, hud = 0;
    bool loaded = false;
};

struct Set {  // one owner's rows on one screen
    KilnOwner owner = 0;
    int32_t hud = -1;
    std::vector<KilnUiScreenRow> rows;
};

std::mutex g_mu;  // everything below
Screen g_screens[KILN_UI_SCREENROWS_SCREENS_MAX];
uint32_t g_count = 0;
bool g_listed = false;
Now g_now;
std::set<uintptr_t> g_hooked;
struct ScreenRowsGfSubs {
    std::vector<gf::Subscription> sites;
};
ScreenRowsGfSubs* g_gf_subs = new ScreenRowsGfSubs;
std::vector<Set> g_sets;  // in the order owners first set rows on a screen
std::map<KilnOwner, std::deque<KilnUiScreenRowPress>> g_presses;
std::atomic<uint64_t> g_drawn[KILN_UI_SCREENROWS_SCREENS_MAX];
std::atomic<uint32_t> g_rows{0};  // rows set now, all owners (the hooks' early out)

void copy_text(char* to, size_t cap, std::string_view s) {
    const size_t n = std::min(cap - 1, s.size());
    if (n) std::memcpy(to, s.data(), n);
    to[n] = 0;
}

void refuse(Screen& s, const std::string& why) {
    s.ready = s.resolved = false;
    s.kinds = s.value_places = s.action_places = 0;
    if (s.reason == why) return;
    s.reason = why;
    logf(KILN_LOG_WARN, "%s: not available: %s. Rows mods set on the game's %s screen are not drawn", s.feature.c_str(),
         why.c_str(), s.name.c_str());
    if (env().row_off) env().row_off(s.feature.c_str(), why.c_str());
}

// The screens sigdb defines, once (g_mu held).
void list_screens() {
    if (g_listed || !env().features) return;
    g_listed = true;
    std::vector<std::string> all = env().features();
    std::sort(all.begin(), all.end());
    for (const auto& f : all) {
        if (f.size() <= kFeaturePrefix.size() || f.compare(0, kFeaturePrefix.size(), kFeaturePrefix) != 0) continue;
        const std::string name = f.substr(kFeaturePrefix.size());
        if (name.size() >= KILN_UI_SCREENROWS_NAME || name.find('.') != std::string::npos) continue;
        if (g_count == KILN_UI_SCREENROWS_SCREENS_MAX) {
            logf(KILN_LOG_WARN, "ui.screen_rows: more than %u screens in sigdb; %s and later are left out",
                 KILN_UI_SCREENROWS_SCREENS_MAX, f.c_str());
            break;
        }
        Screen& s = g_screens[g_count++];
        s = Screen{};
        s.name = name;
        s.feature = f;
    }
}

std::string sym(const Screen& s, const char* rest) { return std::string(kSymbolPrefix) + s.name + "." + rest; }

bool load_now(std::string* why) {
    if (g_now.loaded) return true;
    Now n;
    if (!sig_symbol("ui/UiApp", &n.app) || !sig_constant("ui/ui.data", &n.data) || !sig_constant("ui/state.play", &n.play) ||
        !sig_constant("ui/state.ui_state", &n.ui_state) || !sig_constant("ui/play.hud_screen", &n.hud) || n.data < 0 ||
        n.play < 0 || n.ui_state < 0 || n.hud < 0)
        return *why = "where the game keeps the screen it shows (ui/UiApp, ui/ui.data, ui/state.play, ui/state.ui_state, "
                      "ui/play.hud_screen) did not resolve",
               false;
    n.loaded = true;
    g_now = n;
    return true;
}

bool load_values(Screen& s, std::string* why) {
    ScreenValueDraw& v = s.value;
    uintptr_t width_at = 0;
    int64_t frame = 0, node = 0;
    if (!sig_symbol(sym(s, "ValueFrame").c_str(), &v.frame_fn) || !sig_symbol(sym(s, "ValueWidth").c_str(), &v.width_fn) ||
        !sig_symbol(sym(s, "value_width").c_str(), &width_at) || !sig_symbol(sym(s, "ValueRow").c_str(), &v.row_fn) ||
        !sig_symbol(sym(s, "ValueEnd").c_str(), &v.end_fn) || !sig_constant(sym(s, "value_frame").c_str(), &frame) ||
        !sig_constant(sym(s, "value_node").c_str(), &node))
        return *why = "the screen's value row recipe (" + sym(s, "Value*") + ") did not resolve", false;
    v.node = node - frame;
    // kiln-game-value: not a game value: Kiln's own frame buffer (kFrameCopyBytes) must hold the captured node pointer
    if (v.node < 0 || v.node + 8 > kFrameCopyBytes)
        return *why = "the screen's block frame (value_node - value_frame) does not fit Kiln's frame buffer", false;
    float w = 0;
    // kiln-game-value: not a game value: a sanity range for the captured block width (UI units of a 1920x1080 screen)
    if (!game_read(width_at, &w) || !(w >= 16.0f && w <= 1920.0f))
        return *why = "the screen's block width (" + sym(s, "value_width") + ") is not a usable width", false;
    v.width = w;
    return true;
}

void on_site_at(uintptr_t at);
void KILN_CALL on_site(KilnRegisters* r, void* user);

bool subscribe_gf_site(const KilnGateFunctionsApi* api, uintptr_t at, const char* label, gf::Subscription* out) {
    if (!api || !at) return false;
    auto cb = [at](const auto&) { on_site_at(at); };
    if (gf::ui::entityAltarUi::tap_flameAltarValuesBefore::address(api) == at) {
        *out = gf::ui::entityAltarUi::tap_flameAltarValuesBefore::observe(api, 0, cb, 0, 0, label);
        return true;
    }
    if (gf::ui::entityAltarUi::tap_flameAltarValuesAfter::address(api) == at) {
        *out = gf::ui::entityAltarUi::tap_flameAltarValuesAfter::observe(api, 0, cb, 0, 0, label);
        return true;
    }
    if (gf::ui::entityAltarUi::tap_flameAltarActionsBefore::address(api) == at) {
        *out = gf::ui::entityAltarUi::tap_flameAltarActionsBefore::observe(api, 0, cb, 0, 0, label);
        return true;
    }
    if (gf::ui::entityAltarUi::tap_flameAltarActionsAfter::address(api) == at) {
        *out = gf::ui::entityAltarUi::tap_flameAltarActionsAfter::observe(api, 0, cb, 0, 0, label);
        return true;
    }
    if (gf::ui::entityAltarUi::tap_altarUpgradeActionsAfter::address(api) == at) {
        *out = gf::ui::entityAltarUi::tap_altarUpgradeActionsAfter::observe(api, 0, cb, 0, 0, label);
        return true;
    }
    return false;
}

// Resolves a screen (g_mu held; sigdb and kiln.types only). True: try again later (kiln.types does not know the name yet).
bool resolve_screen(Screen& s) {
    std::string why;
    if (!env().layout_supported || !env().layout_supported()) return refuse(s, "this client build has no verified build record"), false;
    if (!env().feature_open || !env().feature_open(s.feature.c_str()))
        return refuse(s, "its sigdb feature did not resolve on this game build, or the client gate holds it"), false;
    if (!load_now(&why)) return refuse(s, why), false;
    for (uint32_t i = 0; i < kSites; ++i) {
        s.site[i] = 0;
        sig_symbol(sym(s, kSiteNames[i]).c_str(), &s.site[i]);
    }
    const bool values = s.site[kValuesBefore] || s.site[kValuesAfter];
    const bool actions = s.site[kActionsBefore] || s.site[kActionsAfter];
    if (!values && !actions) return refuse(s, "sigdb defines no site for its rows (" + sym(s, "values.*/actions.*") + ")"), false;
    if (values && !load_values(s, &why)) return refuse(s, why), false;
    if (actions && !sig_symbol("ui/SystemMenuEntry", &s.entry))
        return refuse(s, "the game's menu entry (ui/SystemMenuEntry) did not resolve"), false;
    s.kinds = (values ? KILN_UI_SCREENROW_VALUE | KILN_UI_SCREENROW_NEXT : 0) | (actions ? KILN_UI_SCREENROW_ACTION : 0);
    s.value_places = (s.site[kValuesBefore] ? KILN_UI_SCREENROW_BEFORE : 0) | (s.site[kValuesAfter] ? KILN_UI_SCREENROW_AFTER : 0);
    s.action_places =
        (s.site[kActionsBefore] ? KILN_UI_SCREENROW_BEFORE : 0) | (s.site[kActionsAfter] ? KILN_UI_SCREENROW_AFTER : 0);
    s.resolved = true;
    s.reason.clear();
    // The screen's number comes from kiln.types by name. Until kiln.types knows it the screen reports what it offers
    // with hud -1, is not hooked and is looked at again on the next prepare (its row stays as it is: not a refusal).
    const int64_t hud = env().hud_value ? env().hud_value(s.name.c_str()) : -1;
    if (hud < 0) return s.hud = -1, true;
    if (hud > 0xFF) return refuse(s, "kiln.types gives keen::HudScreenType " + s.name + " a value past the game's byte"), false;
    s.hud = static_cast<int32_t>(hud);
    return false;
}

// Hooks a resolved screen's sites (g_mu held; the tick or the UI thread), once. An address hooked for another screen is
// not hooked again.
void install_screen(Screen& s) {
    s.installed = true;
    const KilnGateFunctionsApi* api = gf_api();
    if (!api && !env().hook_mid_user) return refuse(s, "kiln.hooks is not there");
    for (uint32_t i = 0; i < kSites; ++i) {
        const uintptr_t at = s.site[i];
        if (!at || g_hooked.count(at)) continue;
        const std::string label = "ui.screenrows/" + s.name + "." + kSiteNames[i];
        gf::Subscription sub;
        if (api && subscribe_gf_site(api, at, label.c_str(), &sub)) {
            if (!sub.ok())
                return refuse(s, std::string("kiln.hooks refused the hook at ") + sym(s, kSiteNames[i]));
            g_gf_subs->sites.push_back(std::move(sub));
        } else {
            if (!env().hook_mid_user) return refuse(s, "kiln.hooks is not there");
            if (env().hook_mid_user(at, label.c_str(), &on_site, reinterpret_cast<void*>(at)) != KILN_OK)
                return refuse(s, std::string("kiln.hooks refused the hook at ") + sym(s, kSiteNames[i]));
        }
        g_hooked.insert(at);
    }
    s.ready = true;
    logf(KILN_LOG_INFO, "%s: Kiln draws mods' rows on the game's %s screen (HudScreenType %d):%s%s%s%s", s.feature.c_str(),
         s.name.c_str(), s.hud, s.site[kValuesBefore] ? " values before" : "", s.site[kValuesAfter] ? " values after" : "",
         s.site[kActionsBefore] ? " actions before" : "", s.site[kActionsAfter] ? " actions after" : "");
}

Screen* screen_of(int32_t hud) {  // g_mu held
    for (uint32_t i = 0; i < g_count; ++i)
        if (g_screens[i].hud == hud && g_screens[i].hud >= 0) return &g_screens[i];
    return nullptr;
}

// ---- the draw (the game's UI thread) ----

bool read_hud(int32_t* hud) {
    const Now& n = g_now;
    uintptr_t app = 0, data = 0, state = 0, play = 0;
    uint8_t ui = 0, h = 0;
    if (!n.loaded || !game_read(n.app, &app) || !game_read(app + static_cast<uintptr_t>(n.data), &data) ||
        !game_read(data, &state) || !game_read(state + static_cast<uintptr_t>(n.ui_state), &ui) ||
        ui != KILN_UI_STATE_PLAY || !game_read(state + static_cast<uintptr_t>(n.play), &play) ||
        !game_read(play + static_cast<uintptr_t>(n.hud), &h))
        return false;
    *hud = h;
    return true;
}

struct Drawn {
    KilnOwner owner;
    KilnUiScreenRow row;
};
// The texts handed to the game: a ring of copies on the UI thread, kRing rows deep (several frames of the most rows a
// screen draws), so a pointer the game keeps until it renders the frame still reads Kiln's text.
constexpr size_t kRing = 64;
struct Ring {
    char text[kRing][3][kText];
    size_t next = 0;
    Drawn pick[kMax];
};
thread_local Ring* t_ring = nullptr;

text::GameText game_text(char* to, const char* from, uint32_t n) {
    std::memcpy(to, from, n);
    return text::GameText{to, n, text::fnv64(to, n)};
}

void disable(int32_t hud, const char* why) {
    std::lock_guard lk(g_mu);
    if (Screen* s = screen_of(hud)) refuse(*s, why);
}

void on_site_at(uintptr_t at) {
    if (!g_rows.load(std::memory_order_acquire)) return;
    int32_t hud = -1;
    if (!read_hud(&hud)) return;
    if (!t_ring) t_ring = new (std::nothrow) Ring;  // the UI thread's, kept for the process
    Ring* ring = t_ring;
    if (!ring) return;
    // the UI frame being drawn (kiln.ui's last finished one + 1; 0 = not known): a press's frame, and whether an action
    // site's last draw was this frame's or the one before
    KilnUiScreen shown{};
    shown.size = sizeof shown;
    const uint64_t frame = env().screen && env().screen(&shown) ? shown.frame + 1 : 0;
    for (uint32_t site = 0; site < kSites; ++site) {
        uint32_t n = 0, stable = 0;  // action rows [0, stable) stand where they stood in the site's last draw
        ScreenValueDraw recipe{};
        uintptr_t entry = 0;
        uint32_t index = 0;
        {
            std::lock_guard lk(g_mu);
            Screen* s = screen_of(hud);
            if (!s || !s->ready || s->site[site] != at) continue;
            recipe = s->value;
            entry = s->entry;
            index = static_cast<uint32_t>(s - g_screens);
            const uint32_t kind = kind_of(site), place = place_of(site);
            uint32_t seen = 0;  // rows of this kind on this screen, all places (the first kMax are drawn)
            for (const Set& set : g_sets) {
                if (set.hud != hud) continue;
                for (const KilnUiScreenRow& row : set.rows) {
                    if (row.kind != kind || seen++ >= kMax) continue;
                    if (row.place == place) ring->pick[n++] = Drawn{set.owner, row};
                }
            }
            if (kind == KILN_UI_SCREENROW_ACTION) {
                Placed* last = s->placed[site];
                const uint64_t then = s->placed_frame[site];
                const bool continued = !frame || !then || frame - then <= 1;  // not known: the places alone
                while (continued && stable < n && stable < s->placed_n[site] &&
                       last[stable] == Placed{ring->pick[stable].owner, ring->pick[stable].row.key})
                    ++stable;
                const bool moved = !(continued && stable == n && n == s->placed_n[site]);
                // the after site's rows come after the before site's (and the game's entries between them): a row that
                // came, went or moved there in this frame moved these too
                const uint32_t first = site - site % 2;
                if (site != first && s->site[first] && (!frame || s->placed_frame[first] == frame) && s->placed_moved[first])
                    stable = 0;
                for (uint32_t i = 0; i < n; ++i) last[i] = Placed{ring->pick[i].owner, ring->pick[i].row.key};
                s->placed_n[site] = n;
                s->placed_frame[site] = frame;
                s->placed_moved[site] = moved;
            }
        }
        for (uint32_t i = 0; i < n; ++i) {
            const KilnUiScreenRow& row = ring->pick[i].row;
            auto& slot = ring->text[ring->next++ % kRing];
            if (kind_of(site) == KILN_UI_SCREENROW_VALUE) {
                ScreenValueDraw d = recipe;
                d.label = game_text(slot[0], row.label, row.label_len);
                d.value = game_text(slot[1], row.value, row.value_len);
                d.next = game_text(slot[2], row.next, row.next_len);
                if (!env().draw_screen_value || !env().draw_screen_value(&d))
                    return disable(hud, "a value row faulted while the game drew it");
            } else {
                const text::GameText label = game_text(slot[0], row.label, row.label_len);
                bool pressed = false;
                if (!env().draw_screen_action || !env().draw_screen_action(entry, &label, &pressed))
                    return disable(hud, "an action row faulted while the game drew it");
                // a row that just came or moved may be reading a press aimed at what stood in its place before
                if (pressed && i >= stable)
                    logf(KILN_LOG_DEBUG, "ui.screenrows: a press on a row that has just taken its place on the game's "
                                         "screen %d is not counted (key %llu)",
                         hud, static_cast<unsigned long long>(row.key));
                if (pressed && i < stable) {
                    KilnUiScreenRowPress p{};
                    p.key = row.key;
                    p.hud = hud;
                    p.frame = frame;
                    std::lock_guard lk(g_mu);
                    auto& q = g_presses[ring->pick[i].owner];
                    if (q.size() == KILN_UI_SCREENROWS_PRESSES_MAX) q.pop_front();
                    q.push_back(p);
                }
            }
            g_drawn[index].fetch_add(1, std::memory_order_relaxed);
        }
    }
}

void KILN_CALL on_site(KilnRegisters*, void* user) { on_site_at(reinterpret_cast<uintptr_t>(user)); }

// ---- the table ----

void report(const Screen& s, uint32_t i, KilnUiScreenRowsScreen* out) {
    std::memset(out, 0, sizeof *out);
    copy_text(out->name, sizeof out->name, s.name);
    out->hud = s.hud;
    out->ready = s.ready ? 1 : 0;
    out->kinds = s.resolved ? s.kinds : 0;
    out->value_places = s.resolved ? s.value_places : 0;
    out->action_places = s.resolved ? s.action_places : 0;
    out->max_rows = kMax;
    out->drawn = g_drawn[i].load(std::memory_order_relaxed);
    copy_text(out->reason, sizeof out->reason, s.resolved ? std::string_view() : std::string_view(s.reason));
}

KilnResult KILN_CALL prepare(uint32_t flags, KilnUiScreenRowsScreen* screens, uint32_t capacity, uint32_t* count) {
    if (!count || (capacity && !screens) || (flags & ~KILN_UI_SCREENROWS_INSTALL)) return KILN_ERR_INVALID_ARGUMENT;
    *count = 0;
    if (!env().client_side || !env().client_side()) return KILN_ERR_UNAVAILABLE;
    try {
        std::lock_guard lk(g_mu);
        list_screens();
        for (uint32_t i = 0; i < g_count; ++i) {
            Screen& s = g_screens[i];
            if (!s.tried) s.tried = !resolve_screen(s);
            if ((flags & KILN_UI_SCREENROWS_INSTALL) && s.resolved && s.hud >= 0 && !s.installed) install_screen(s);
        }
        for (uint32_t i = 0; i < g_count && i < capacity; ++i) report(g_screens[i], i, &screens[i]);
        *count = g_count;
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

bool text_ok(const char* p, uint32_t n, bool required) {
    if (n > kText || (required && !n)) return false;
    return !n || text::valid_utf8(std::string_view(p, n));
}

KilnResult KILN_CALL set_rows(KilnOwner owner, int32_t hud, const KilnUiScreenRow* rows, uint32_t count) {
    if (count && !rows) return KILN_ERR_INVALID_ARGUMENT;
    uint32_t values = 0, actions = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const KilnUiScreenRow& r = rows[i];
        const bool value = r.kind == KILN_UI_SCREENROW_VALUE, action = r.kind == KILN_UI_SCREENROW_ACTION;
        if ((!value && !action) || (r.place != KILN_UI_SCREENROW_BEFORE && r.place != KILN_UI_SCREENROW_AFTER) ||
            !text_ok(r.label, r.label_len, true) || !text_ok(r.value, r.value_len, false) ||
            !text_ok(r.next, r.next_len, false) || !text_ok(r.tooltip, r.tooltip_len, false) ||
            (action && (r.value_len || r.next_len)))
            return KILN_ERR_INVALID_ARGUMENT;
        (value ? values : actions)++;
    }
    if (values > kMax || actions > kMax) return KILN_ERR_BUFFER_TOO_SMALL;
    if (!env().client_side || !env().client_side()) return KILN_ERR_UNAVAILABLE;
    if (!owner || !env().owner_alive || !env().owner_alive(owner)) return KILN_ERR_REVOKED;
    try {
        std::lock_guard lk(g_mu);
        auto it = std::find_if(g_sets.begin(), g_sets.end(), [&](const Set& x) { return x.owner == owner && x.hud == hud; });
        if (!count) {  // clearing needs no screen: rows left on a screen turned off must still go
            if (it != g_sets.end()) {
                g_rows.fetch_sub(static_cast<uint32_t>(it->rows.size()), std::memory_order_acq_rel);
                g_sets.erase(it);
            }
            return KILN_OK;
        }
        const Screen* s = screen_of(hud);
        if (!s || !s->ready) return KILN_ERR_UNAVAILABLE;
        for (uint32_t i = 0; i < count; ++i) {
            const KilnUiScreenRow& r = rows[i];
            const uint32_t places = r.kind == KILN_UI_SCREENROW_VALUE ? s->value_places : s->action_places;
            if (!(s->kinds & r.kind) || !(places & r.place) || (r.next_len && !(s->kinds & KILN_UI_SCREENROW_NEXT)) ||
                (r.tooltip_len && !(s->kinds & KILN_UI_SCREENROW_TOOLTIP)))
                return KILN_ERR_UNAVAILABLE;
        }
        const uint32_t before = it == g_sets.end() ? 0 : static_cast<uint32_t>(it->rows.size());
        if (it == g_sets.end()) it = g_sets.insert(g_sets.end(), Set{owner, hud, {}});
        it->rows.assign(rows, rows + count);
        // the copy is Kiln's: texts past their length are cleared (never drawn, never compared)
        for (KilnUiScreenRow& r : it->rows) {
            std::memset(r.label + r.label_len, 0, kText - r.label_len);
            std::memset(r.value + r.value_len, 0, kText - r.value_len);
            std::memset(r.next + r.next_len, 0, kText - r.next_len);
            std::memset(r.tooltip + r.tooltip_len, 0, kText - r.tooltip_len);
        }
        g_rows.fetch_add(count, std::memory_order_acq_rel);
        g_rows.fetch_sub(before, std::memory_order_acq_rel);
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

KilnResult KILN_CALL take_presses(KilnOwner owner, KilnUiScreenRowPress* out, uint32_t capacity, uint32_t* count) {
    if (!count || (capacity && !out)) return KILN_ERR_INVALID_ARGUMENT;
    *count = 0;
    try {
        std::lock_guard lk(g_mu);
        const auto it = g_presses.find(owner);
        if (it == g_presses.end()) return KILN_OK;
        auto& q = it->second;
        uint32_t n = 0;
        while (n < capacity && !q.empty()) {
            out[n++] = q.front();
            q.pop_front();
        }
        if (q.empty()) g_presses.erase(it);
        *count = n;
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

const KilnUiScreenRowsApi g_api = {{sizeof(KilnUiScreenRowsApi), KILN_UI_SCREENROWS_VERSION}, &prepare, &set_rows,
                                    &take_presses};

}  // namespace sr

const KilnUiScreenRowsApi* screenrows_table() { return &sr::g_api; }

void screenrows_owner_retired(KilnOwner owner) {
    std::lock_guard lk(sr::g_mu);
    uint32_t gone = 0;
    for (auto it = sr::g_sets.begin(); it != sr::g_sets.end();) {
        if (it->owner == owner) {
            gone += static_cast<uint32_t>(it->rows.size());
            it = sr::g_sets.erase(it);
        } else {
            ++it;
        }
    }
    sr::g_rows.fetch_sub(gone, std::memory_order_acq_rel);
    sr::g_presses.erase(owner);
}

void screenrows_reset_for_tests() {
    std::lock_guard lk(sr::g_mu);
    *sr::g_gf_subs = sr::ScreenRowsGfSubs{};
    for (auto& s : sr::g_screens) s = sr::Screen{};
    for (auto& d : sr::g_drawn) d.store(0);
    sr::g_count = 0;
    sr::g_listed = false;
    sr::g_now = sr::Now{};
    sr::g_hooked.clear();
    sr::g_sets.clear();
    sr::g_presses.clear();
    sr::g_rows.store(0);
}

}  // namespace kiln::uivalues
