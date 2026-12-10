// SPDX-License-Identifier: MIT
// gate: binder localUi (the game's own key-hint bar kiln.ui.gamehud hooks on this client, beside kiln.ui.values and its
// siblings: the client-owned kind localUi, schema/registry/localUi.json; its entries are Kiln.Ui's GameHints, it has no
// mod caller of its own (an internal service), and nothing of it reaches another player; DESIGN 8.1 G15)
// kiln.ui.gamehud v1 (abi/services/kiln_ui_gamehud.h, since 0.2.0-dev.32.13): Kiln.Ui's GameHints in the game's key-hint
// bar and the game compass's layout for GameCompass. The rules are in ui_gamehud_core.h; this gives them the game
// (sigdb/symbols/client.d/ui-game-hud.json). After Greeneye's MIT mods (GreeneyeDS / Greeneye0: Quick Deposit
// src/hints.cpp, The Worst Map Mod common/game_hints.h, Find src/find.cpp); docs/kiln/services/game-hud.md.
//
//   mid ui/ActionHints (entry)      the bar's draw(span, options). On the screen's main bar (the most game entries;
//                                   gamehud::MainBar) with a shown entry to copy, Kiln points rcx at a span of its own on
//                                   this thread: Kiln's entries first, then copies of the game's (gamehud::combine). The
//                                   game's span and entries are read, never written.
//   mid ui/ActionHint (entry)       one entry's draw(entry, params): which entry this thread draws (rcx).
//   mid ui/ActionHintCopied         inside it, after the action's binding record was copied onto its stack frame
//                                   (rbp + ui/hint.copy): for one of Kiln's entries, Kiln's binding goes into that copy
//                                   (gamehud::write_record), so the game draws Kiln's key cap or controller glyph, the
//                                   half for the device in use as for its own. The game's binding table is never written.
//
// Fail safe: a kind whose feature did not resolve, a build without a verified record (ui.values' layout_supported), a
// layout that does not fit (the guards in load_hints) or a refused hook leaves that kind off (one kiln.log line, the row
// off). The mid hooks run under kiln.hooks' structured-exception guard; a read of the game's bar that fails draws the
// game's bar as it is.
#include <atomic>
#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <string_view>

#include "ui_gamehud_core.h"
#include "ui_values_internal.h"
#include "game_functions/ui.g.h"

namespace kiln::uivalues {
namespace gh {

constexpr const char* kHintsRow = "ui.game_hints";
constexpr const char* kCompassRow = "ui.game_compass";
constexpr uint32_t kBoth = KILN_UI_GAMEHUD_HINTS | KILN_UI_GAMEHUD_COMPASS;
constexpr int64_t kMaxStride = 0x100;  // the largest bar stride Kiln copies (the bar's entries are 0x48 or 0x50)

struct Layout {
    uintptr_t bar = 0, hint = 0, copied = 0;  // ui/ActionHints, ui/ActionHint, ui/ActionHintCopied
    int64_t copy = 0;                         // ui/hint.copy: rbp + this
    gamehud::EntryLayout entry;
    gamehud::RecordLayout record;
    float compass_y = 0, compass_units = 0, compass_span = 0;
};
Layout g_l;
std::mutex g_mu;                  // prepare
std::atomic<uint32_t> g_ready{0};  // the kinds on now
uint32_t g_tried = 0;             // the kinds prepare looked at (g_mu)
std::atomic<uint64_t> g_bars{0};

struct GameHudGfSubs {
    gf::Subscription copied;
    gf::Subscription hint;
    gf::Subscription bar;

    // Tear down outer bar entry first, then inner ActionHint hooks.
    void reset() noexcept {
        bar.reset();
        hint.reset();
        copied.reset();
    }
};
GameHudGfSubs* g_gf_subs = new GameHudGfSubs;

// The entries set now (set_hints), copied into the frame by the bar's hook.
std::mutex g_set_mu;
KilnUiGameHint g_set[KILN_UI_GAMEHUD_HINTS_MAX];
uint32_t g_count = 0;
std::atomic<uint32_t> g_count_hint{0};  // g_count without the lock (the hook's early out)
gamehud::MainBar g_main;               // g_set_mu

struct Span {
    uint8_t* data;
    uint64_t count;
};
// This thread's bar while the game draws it (the UI thread's, allocated at its first bar with Kiln's entries).
struct Frame {
    alignas(16) uint8_t game[KILN_UI_GAMEHUD_BAR_MAX * kMaxStride];
    alignas(16) uint8_t bar[KILN_UI_GAMEHUD_BAR_MAX * kMaxStride];
    Span span{};
    KilnUiGameHint hints[KILN_UI_GAMEHUD_HINTS_MAX];
    gamehud::TextView labels[KILN_UI_GAMEHUD_HINTS_MAX];
    uint32_t kiln = 0;      // Kiln's entries at the front of bar
    uintptr_t entry = 0;    // the entry ActionHint draws now
};
thread_local Frame* t_frame = nullptr;

void refuse(uint32_t kinds, const char* why) {
    if (kinds & KILN_UI_GAMEHUD_HINTS) {
        logf(KILN_LOG_WARN, "ui.game_hints: not available: %s. Kiln.Ui's GameHints are not shown in the game's key-hint "
                            "bar", why);
        if (env().row_off) env().row_off(kHintsRow, why);
    }
    if (kinds & KILN_UI_GAMEHUD_COMPASS) {
        logf(KILN_LOG_WARN, "ui.game_compass: not available: %s. Kiln.Ui's GameCompass marks are not drawn", why);
        if (env().row_off) env().row_off(kCompassRow, why);
    }
}

bool constant(const char* name, int64_t* out) { return sig_constant(name, out); }

bool load_hints(std::string* why) {
    Layout& l = g_l;
    if (!sig_symbol("ui/ActionHints", &l.bar) || !sig_symbol("ui/ActionHint", &l.hint) ||
        !sig_symbol("ui/ActionHintCopied", &l.copied))
        return *why = "the game's hint bar functions (ui/ActionHints, ui/ActionHint, ui/ActionHintCopied) did not resolve",
               false;
    int64_t shown = 0, record_last = 0;
    gamehud::EntryLayout& e = l.entry;
    gamehud::RecordLayout& r = l.record;
    static const struct {
        const char* name;
        int64_t* to;
    } kConstants[] = {
        {"ui/hint.size", &e.size}, {"ui/hint.flags", &e.flags}, {"ui/hint.shown", &shown},
        {"ui/hint.template_bits", &e.template_bits}, {"ui/hint.text", &e.text}, {"ui/hint.text_flag", &e.text_flag},
        {"ui/hint.copy", &l.copy}, {"ui/hint.binding_size", &r.size}, {"ui/hint.record_last", &record_last},
        {"ui/hintkey.combo", &r.combo}, {"ui/hintkey.op", &r.op}, {"ui/hintkey.keys", &r.keys},
        {"ui/hintkey.pads", &r.pads}, {"ui/hintkey.kind_key", &r.kind_key}, {"ui/hintkey.kind_mouse", &r.kind_mouse},
        {"ui/hintkey.kind_pad", &r.kind_pad}, {"ui/hintkey.key_code", &r.key_code},
        {"ui/hintkey.mouse_code", &r.mouse_code}, {"ui/hintkey.pad_code", &r.pad_code},
        {"ui/hintmouse.middle", &r.mouse_middle}, {"ui/hintmouse.x1", &r.mouse_x1}, {"ui/hintmouse.x2", &r.mouse_x2},
        // KILN_UI_VK_PAD_UP + i (kiln_ui.h): up, down, left, right, start (menu), back (view), LS, RS, LB, RB, A, B, X,
        // Y, LT, RT; the codes 0x20A and 0x20B are not buttons
        {"ui/hintpad.up", &r.pad[0]}, {"ui/hintpad.down", &r.pad[1]}, {"ui/hintpad.left", &r.pad[2]},
        {"ui/hintpad.right", &r.pad[3]}, {"ui/hintpad.menu", &r.pad[4]}, {"ui/hintpad.view", &r.pad[5]},
        {"ui/hintpad.ls", &r.pad[6]}, {"ui/hintpad.rs", &r.pad[7]}, {"ui/hintpad.lb", &r.pad[8]},
        {"ui/hintpad.rb", &r.pad[9]}, {"ui/hintpad.a", &r.pad[12]}, {"ui/hintpad.b", &r.pad[13]},
        {"ui/hintpad.x", &r.pad[14]}, {"ui/hintpad.y", &r.pad[15]}, {"ui/hintpad.lt", &r.pad[16]},
        {"ui/hintpad.rt", &r.pad[17]},
    };
    for (const auto& c : kConstants)
        if (!constant(c.name, c.to)) return *why = std::string("sigdb constant ") + c.name + " did not resolve", false;
    // The guards: the copy's last dword closes the record (the captured imul size and the captured copy agree), the
    // fixed record layout fits inside it, a shown entry is one Kiln copies, and the entry's fields fit in its stride.
    if (record_last + 4 != r.size)
        return *why = "the binding record's copy (ui/hint.record_last) does not end at its size (ui/hint.binding_size)", false;
    if (!gamehud::fits(r)) return *why = "the binding record layout (ui/hintkey.*) does not fit the record", false;
    if (shown <= 0 || shown > 0xFF || (e.template_bits & shown) != shown)
        return *why = "an entry Kiln copies would not be a shown one (ui/hint.shown, ui/hint.template_bits)", false;
    if (!gamehud::fits(e) || e.size > kMaxStride)
        return *why = "the bar entry layout (ui/hint.*) does not fit its stride", false;
    if (l.copy == 0 || l.copy < -0x10000 || l.copy > 0x10000)
        return *why = "ActionHint's stack copy (ui/hint.copy) is out of range", false;
    return true;
}

bool load_compass(std::string* why) {
    int64_t y = 0, quarter = 0, span = 0;
    if (!constant("ui/compass.y", &y) || !constant("ui/compass.quarter", &quarter) ||
        !constant("ui/compass.half_span_mrad", &span))
        return *why = "the game compass's layout (ui/compass.*) did not resolve", false;
    if (y <= 0 || y > 1080 || quarter <= 0 || quarter > 1920 || span <= 0 || span > 3142)
        return *why = "the game compass's layout (ui/compass.*) is out of range", false;
    constexpr double kQuarterTurn = 1.5707963267948966;  // radians in 90 degrees
    g_l.compass_y = static_cast<float>(y);
    g_l.compass_units = static_cast<float>(static_cast<double>(quarter) / kQuarterTurn);
    g_l.compass_span = static_cast<float>(static_cast<double>(span) / 1000.0);
    return true;
}

Frame* frame() {
    if (!t_frame) t_frame = new (std::nothrow) Frame;  // the UI thread's, kept for the process
    return t_frame;
}

void handle_bar(uintptr_t& span_ptr, uintptr_t rsp) {
    if (t_frame) t_frame->kiln = 0, t_frame->entry = 0;
    if (!(g_ready.load(std::memory_order_acquire) & KILN_UI_GAMEHUD_HINTS) || !g_count_hint.load(std::memory_order_relaxed))
        return;
    Span game{};
    uintptr_t site = 0;
    if (!game_read(span_ptr, &game) || !game.data || !game.count || game.count >= KILN_UI_GAMEHUD_BAR_MAX ||
        !game_read(rsp, &site))
        return;
    const gamehud::EntryLayout& el = g_l.entry;
    Frame* f = frame();
    if (!f) return;
    const size_t bytes = static_cast<size_t>(game.count * static_cast<uint64_t>(el.size));
    if (!env().read || !env().read(f->game, reinterpret_cast<uintptr_t>(game.data), bytes)) return;
    const int tmpl = gamehud::template_entry(f->game, game.count, el);
    uint32_t n = 0;
    {
        std::lock_guard lk(g_set_mu);
        const uint64_t now = env().tick_ms ? env().tick_ms() : 0;
        if (!g_main.drawn(site, game.count, now) || tmpl < 0) return;
        n = g_count;
        std::memcpy(f->hints, g_set, n * sizeof(KilnUiGameHint));
    }
    for (uint32_t i = 0; i < n; ++i)
        f->labels[i] = {f->hints[i].label, f->hints[i].label_len, gamehud::fnv64(f->hints[i].label, f->hints[i].label_len)};
    uint32_t kiln = 0;
    const uint64_t count = gamehud::combine(f->bar, f->game, game.count, tmpl, el, f->labels, n, &kiln);
    if (!count || !kiln) return;
    f->kiln = kiln;
    f->span = Span{f->bar, count};
    span_ptr = reinterpret_cast<uintptr_t>(&f->span);
    g_bars.fetch_add(1, std::memory_order_relaxed);
}

void KILN_CALL on_bar(KilnRegisters* r, void*) {
    if (!r) return;
    uintptr_t span_ptr = r->rcx;
    handle_bar(span_ptr, r->rsp);
    r->rcx = span_ptr;
}

void handle_hint(uintptr_t entry) {
    if (t_frame) t_frame->entry = entry;
}

void KILN_CALL on_hint(KilnRegisters* r, void*) {
    if (!r) return;
    handle_hint(r->rcx);
}

void handle_copied(uintptr_t rbp) {
    Frame* f = t_frame;
    if (!f || !f->kiln || !f->entry) return;
    const auto stride = static_cast<uintptr_t>(g_l.entry.size);
    const auto base = reinterpret_cast<uintptr_t>(f->bar);
    if (f->entry < base || f->entry >= base + f->kiln * stride || (f->entry - base) % stride) return;
    const auto i = static_cast<uint32_t>((f->entry - base) / stride);
    f->entry = 0;
    const uintptr_t at = rbp + static_cast<uintptr_t>(g_l.copy);
    // kiln-game-value: not a game value: Kiln's own copy capacity; ui/hint.binding_size must fit it (gamehud::fits)
    uint8_t rec[0x1000];
    const auto n = static_cast<size_t>(g_l.record.size);
    if (!env().read || !env().read(rec, at, n) || !gamehud::write_record(rec, g_l.record, f->hints[i])) return;
    if (env().write) env().write(at, rec, n);
}

void KILN_CALL on_copied(KilnRegisters* r, void*) {
    if (!r) return;
    handle_copied(r->rbp);
}

// ---- the table ----

KilnResult KILN_CALL prepare(uint32_t kinds, KilnUiGameHudState* out) {
    if (!out || out->size < sizeof(KilnUiGameHudState)) return KILN_ERR_INVALID_ARGUMENT;
    if (!env().client_side || !env().client_side()) return KILN_ERR_UNAVAILABLE;
    try {
        std::lock_guard lk(g_mu);
        const uint32_t want = kinds & kBoth & ~g_tried;
        if (want) {
            g_tried |= want;
            uint32_t ok = 0;
            std::string why;
            if (!env().layout_supported || !env().layout_supported()) {
                refuse(want, "this client build has no verified build record");
            } else {
                for (uint32_t k : {KILN_UI_GAMEHUD_HINTS, KILN_UI_GAMEHUD_COMPASS}) {
                    if (!(want & k)) continue;
                    const char* row = k == KILN_UI_GAMEHUD_HINTS ? kHintsRow : kCompassRow;
                    if (!env().feature_open || !env().feature_open(row)) {
                        refuse(k, "its sigdb feature did not resolve on this game build, or the client gate holds it");
                        continue;
                    }
                    if (k == KILN_UI_GAMEHUD_COMPASS) {
                        if (load_compass(&why)) ok |= k;
                        else refuse(k, why.c_str());
                        continue;
                    }
                    if (!load_hints(&why)) {
                        refuse(k, why.c_str());
                        continue;
                    }
                    // the inner sites first: no bar may carry Kiln's entries before their bindings can be written
                    if (const KilnGateFunctionsApi* api = gf_api()) {
                        g_gf_subs->copied = gf::ui::actionHint::tap_copied::observe(
                            api, 0,
                            [](const gf::ui::actionHint::tap_copied::Event& ev) {
                                handle_copied(reinterpret_cast<uintptr_t>(ev.frameBase));
                            },
                            0, 0, "ui.gamehud/ActionHintCopied");
                        g_gf_subs->hint = gf::ui::actionHint::tap_entry::observe(
                            api, 0,
                            [](const gf::ui::actionHint::tap_entry::Event& ev) {
                                handle_hint(reinterpret_cast<uintptr_t>(ev.entry));
                            },
                            0, 0, "ui.gamehud/ActionHint");
                        if (!g_gf_subs->copied.ok() || !g_gf_subs->hint.ok()) {
                            g_gf_subs->reset();
                            refuse(k, "kiln.hooks refused a hook inside the game's hint draw (ActionHint)");
                            continue;
                        }
                        g_gf_subs->bar = gf::ui::actionHints::tap_entry::modify(
                            api, 0,
                            [](gf::ui::actionHints::tap_entry::ModifyEvent& ev) {
                                uintptr_t span_ptr = reinterpret_cast<uintptr_t>(ev.span);
                                handle_bar(span_ptr, reinterpret_cast<uintptr_t>(ev.stackPtr));
                                ev.span = reinterpret_cast<void*>(span_ptr);
                            },
                            0, 0, "ui.gamehud/ActionHints");
                        if (!g_gf_subs->bar.ok()) {
                            g_gf_subs->reset();
                            refuse(k, "kiln.hooks refused the hook on the game's hint bar (ActionHints)");
                            continue;
                        }
                    } else {
                        if (!env().hook_mid ||
                            env().hook_mid(g_l.copied, "ui.gamehud/ActionHintCopied", &on_copied) != KILN_OK ||
                            env().hook_mid(g_l.hint, "ui.gamehud/ActionHint", &on_hint) != KILN_OK) {
                            refuse(k, "kiln.hooks refused a hook inside the game's hint draw (ActionHint)");
                            continue;
                        }
                        if (env().hook_mid(g_l.bar, "ui.gamehud/ActionHints", &on_bar) != KILN_OK) {
                            refuse(k, "kiln.hooks refused the hook on the game's hint bar (ActionHints)");
                            continue;
                        }
                    }
                    ok |= k;
                }
            }
            if (ok) {
                g_ready.fetch_or(ok, std::memory_order_acq_rel);
                if (ok & KILN_UI_GAMEHUD_HINTS)
                    logf(KILN_LOG_INFO, "ui.game_hints: kiln-core hooks the game's key-hint bar (Kiln's entries go into its "
                                        "draw's own copies; the game's bindings are never written)");
                if (ok & KILN_UI_GAMEHUD_COMPASS)
                    logf(KILN_LOG_INFO, "ui.game_compass: the game compass's layout is %g units from the top, %g units a "
                                        "radian, %g radians either side", g_l.compass_y, g_l.compass_units, g_l.compass_span);
            }
        }
        const uint32_t ready = g_ready.load(std::memory_order_acquire);
        out->ready = ready;
        out->hints = g_count_hint.load(std::memory_order_relaxed);
        out->reserved = 0;
        out->bars = g_bars.load(std::memory_order_relaxed);
        const bool compass = (ready & KILN_UI_GAMEHUD_COMPASS) != 0;
        out->compass_y = compass ? g_l.compass_y : 0;
        out->compass_units_per_radian = compass ? g_l.compass_units : 0;
        out->compass_half_span = compass ? g_l.compass_span : 0;
        out->reserved2 = 0;
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

KilnResult KILN_CALL set_hints(const KilnUiGameHint* hints, uint32_t count) {
    if (count && !hints) return KILN_ERR_INVALID_ARGUMENT;
    if (count > KILN_UI_GAMEHUD_HINTS_MAX) return KILN_ERR_BUFFER_TOO_SMALL;
    if (!(g_ready.load(std::memory_order_acquire) & KILN_UI_GAMEHUD_HINTS)) return KILN_ERR_UNAVAILABLE;
    for (uint32_t i = 0; i < count; ++i) {
        const KilnUiGameHint& h = hints[i];
        if (h.reserved || !h.label_len || h.label_len > KILN_UI_GAMEHUD_LABEL ||
            !text::valid_utf8(std::string_view(h.label, h.label_len)) || (!h.key && !h.pad) || (!h.key && h.key_mods) ||
            (!h.pad && h.pad_mods))
            return KILN_ERR_INVALID_ARGUMENT;
    }
    std::lock_guard lk(g_set_mu);
    if (count) std::memcpy(g_set, hints, count * sizeof(KilnUiGameHint));
    g_count = count;
    g_count_hint.store(count, std::memory_order_relaxed);
    return KILN_OK;
}

const KilnUiGameHudApi g_api = {{sizeof(KilnUiGameHudApi), KILN_UI_GAMEHUD_VERSION}, &prepare, &set_hints};

}  // namespace gh

const KilnUiGameHudApi* gamehud_table() { return &gh::g_api; }

}  // namespace kiln::uivalues
