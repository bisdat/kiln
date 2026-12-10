// SPDX-License-Identifier: MIT
// gate: binder localUi (the game's own UI memory kiln.ui.values and its siblings read and draw into on this client:
// the client-owned kind localUi, schema/registry/localUi.json (mods' providers recorded with their owner, nothing of
// it reaches another player); DESIGN 8.1 G15)
// Read-only GEMS grid entry capture. The game's temporary pointers never leave the wrapper.
#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <mutex>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <vector>
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif
#include "game_functions/ui.g.h"
#include "ui_values_internal.h"

namespace kiln::uivalues {
namespace {
constexpr uint32_t kGemMax = 4096;
constexpr size_t kGemBytes = 3 * 1024 * 1024; // copied input, output and guarded-read work together
using GemRawView = std::array<uint8_t, kViewBytes>;
using GemGridFn = void (*)(void*, void*, void*, void*, float, uint8_t);
using GemFrameFn = void (*)(void*, void*);
GemGridFn g_gem_grid_next = nullptr;
GemFrameFn g_gem_frame_next = nullptr;
ViewLayout g_gem_view;
uintptr_t g_gem_app = 0;
// Where the copy reads, all of it the build's sigdb constants (captures, or values a pattern of ui.gemforge.inspect
// pins; tools/sigport/tests/test_client_checked_values.py): the UiApp chain to the play data, the play data's local
// entity and inventory models, a model's owner and socket views, the grid's selection state and candidate array header.
struct GemLayout {
    size_t data = 0, ui_state = 0, play = 0, hud = 0, local = 0, models = 0, models_count = 0, owner = 0, stride = 0;
    size_t sockets = 0, socket_count = 0, mode = 0, selected = 0, slot = 0, weapon = 0, arr_data = 0, arr_count = 0,
           arr_capacity = 0;
};
GemLayout g_gem_l;  // written by install_gemforge before its hooks go in
std::atomic<bool> g_gem_failed{false};
struct GemFrame {
    KilnUiGemForgeFrame meta{};
    std::vector<KilnUiGemForgeCandidate> rows;
};
struct GemRing {
    std::mutex mu;
    std::shared_ptr<const GemFrame> latest, previous;
    uint64_t generation = 0;
    bool drawing = false;
};
GemRing& gem_ring() { static auto* r = new GemRing; return *r; }
struct GemSelection {
    uint8_t mode = 0;
    uint32_t page = 0;
    uint8_t slot = 0;
    GemRawView weapon{};
    bool operator==(const GemSelection&) const = default;
};
struct GemCapture {
    GemFrame frame;
    ClientNow client{};
    GemSelection selection;
    uint64_t before_frame = 0;
    bool seen = false, menu_checked = false;
};
#if defined(__clang__) || defined(__GNUC__)
__attribute__((noinline)) uintptr_t gem_frame_sp() noexcept {
    return reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
}
#elif defined(_MSC_VER)
__declspec(noinline) uintptr_t gem_frame_sp() noexcept {
    return reinterpret_cast<uintptr_t>(_AddressOfReturnAddress());
}
#else
uintptr_t gem_frame_sp() noexcept {
    volatile uintptr_t anchor = 0;
    return reinterpret_cast<uintptr_t>(&anchor);
}
#endif

struct GemFrameDepth {
    static constexpr uint32_t kMaxSp = 32;
    uint32_t depth = 0;
    uintptr_t sp[kMaxSp]{};

    bool enter(uintptr_t cur_sp) noexcept {
        while (depth > 0 && depth <= kMaxSp && cur_sp >= sp[depth - 1]) --depth;
        if (depth < kMaxSp) sp[depth] = cur_sp;
        return depth++ == 0;
    }
    bool leave(uintptr_t cur_sp) noexcept {
        if (depth == 0) return false;
        while (depth > 1 && depth <= kMaxSp && cur_sp > sp[depth - 1]) {
            const uintptr_t above_inner = cur_sp - sp[depth - 1];
            const uintptr_t dist_to_parent =
                cur_sp >= sp[depth - 2] ? (cur_sp - sp[depth - 2]) : (sp[depth - 2] - cur_sp);
            if (dist_to_parent >= above_inner) break;
            --depth;
        }
        if (depth > 1) {
            --depth;
            return false;
        }
        depth = 0;
        return true;
    }
    void reset() noexcept { depth = 0; }
};
static_assert(std::is_trivially_destructible_v<GemFrameDepth>);
thread_local GemCapture* t_gem = nullptr;
thread_local GemCapture* t_gem_slot = nullptr;  // allocated once per UI thread: no TLS destructor in kiln-core
thread_local GemFrameDepth t_gem_frames{};

struct GemGfSubs {
    gf::Subscription grid_before;
    gf::Subscription grid_after;
    gf::Subscription end_tap;
    gf::Subscription before;
    gf::Subscription after;
};
GemGfSubs& gem_frame_subs() {
    static auto* s = new GemGfSubs;  // never destroyed: UI thread may publish while process exits
    return *s;
}

bool gem_on() {
    return !g_gem_failed.load(std::memory_order_acquire) && env().row_available &&
        env().row_available("ui.gemforge.inspect") && env().row_available("ui.screens");
}
void gem_clear_locked(GemRing& r) {
    if (r.latest || r.previous) ++r.generation;
    r.latest.reset(); r.previous.reset();
}
// Why a drawn GEMS grid published no snapshot, once per cause and process: an open forge with no list must be
// explainable from kiln.log (the real client showed a silent refusal on 2026-11-16).
void gem_note(const char* why) {
    static std::mutex mu;
    static std::vector<const char*> said;
    {
        std::lock_guard lk(mu);
        if (std::find(said.begin(), said.end(), why) != said.end() || said.size() >= 32) return;
        said.push_back(why);
    }
    logf(KILN_LOG_INFO, "ui.values: a Gem Forge frame is unavailable: %s (said once)", why);
}
void gem_fail(const char* why) {
    g_gem_failed.store(true, std::memory_order_release);
    { auto& r = gem_ring(); std::lock_guard lk(r.mu); gem_clear_locked(r); }
    disable_kind(kListGemForge, why);
}
// Includes the final ABI records in the budget; every memory operation checks the entire address range.
struct GemReader {
    size_t remaining = kGemBytes;
    bool charge(size_t n) { if (n > remaining) return false; remaining -= n; return true; }
    static bool range(uintptr_t p, uint64_t n, size_t stride) {
        return n <= SIZE_MAX / stride && (!n || (p && p <= UINTPTR_MAX - static_cast<size_t>(n) * stride));
    }
    bool bytes(uintptr_t base, size_t off, void* out, size_t n) {
        if (!base || off > UINTPTR_MAX - base || !range(base + off, n, 1) || !charge(n)) return false;
        return env().read && env().read(out, base + off, n);
    }
    template<class T> bool get(uintptr_t base, size_t off, T& out) { return bytes(base, off, &out, sizeof out); }
};
struct GemContext { uintptr_t play = 0, model = 0; uint32_t player = 0; };
// 0: normally not in the forge; -1: broken measured contract; 1: forge and local model.
int gem_context(GemReader& rd, const ClientNow& now, GemContext& c) {
    const GemLayout& L = g_gem_l;
    uintptr_t app = 0, data = 0, state = 0;
    uint8_t ui = 0, hud = 0;
    if (!rd.get(g_gem_app, 0, app) || !rd.get(app, L.data, data) || !rd.get(data, 0, state) ||
        !rd.get(state, L.ui_state, ui)) return -1;
    if (ui != KILN_UI_STATE_PLAY) return 0;
    if (!rd.get(state, L.play, c.play) || !rd.get(c.play, L.hud, hud)) return -1;
    if (hud != 45) return 0;
    if (!rd.get(c.play, L.local, c.player) || c.player != now.local_player || !c.player) return -1;
    uintptr_t models = 0; uint64_t count = 0;
    if (!rd.get(c.play, L.models, models) || !rd.get(c.play, L.models_count, count) || count > 64 ||
        !GemReader::range(models, count, L.stride)) return -1;
    // Like the game, choose the first model with the local owner. Never scan other owners' views.
    for (uint64_t i = 0; i < count; ++i) {
        const uintptr_t model = models + static_cast<size_t>(i) * L.stride;
        uint32_t owner = 0;
        if (!rd.get(model, L.owner, owner)) return -1;
        if (owner == c.player) { c.model = model; return 1; }
    }
    return -1;
}
bool gem_selection(GemReader& rd, uintptr_t state, GemSelection& s) {
    const GemLayout& L = g_gem_l;
    return rd.get(state, L.mode, s.mode) && s.mode <= 4 && rd.get(state, L.selected, s.page) &&
        rd.get(state, L.slot, s.slot) && (!s.page || s.slot < 8) && rd.get(state, L.weapon, s.weapon);
}
struct GemArray { uintptr_t data = 0; uint64_t count = 0, capacity = 0; bool operator==(const GemArray&) const = default; };
bool gem_array(GemReader& rd, uintptr_t header, GemArray& a) {
    const GemLayout& L = g_gem_l;
    return rd.get(header, L.arr_data, a.data) && rd.get(header, L.arr_count, a.count) &&
        rd.get(header, L.arr_capacity, a.capacity) && a.count <= kGemMax && a.count <= a.capacity &&
        GemReader::range(a.data, a.capacity, kViewBytes);
}
KilnUiItemView gem_view(const GemRawView& raw) {
    KilnUiItemView v{}; v.size = sizeof v;
    fill_view(raw.data(), g_gem_view, 0, &v);
    v.units_per_charge = 1; // gems and their carriers have no water-charge conversion
    return v;
}
// Kiln's catalog entry for an item: 1 known (cat set), 0 not in the catalog, -1 no catalog. An item outside the
// catalog is normal: a mod's item while its mod is not loaded stays in a save as a placeholder (inbox: a Kiln
// Equipment wand selected in the forge disabled the feature on the real client).
int gem_lookup(uint32_t id, uint8_t& cat) {
    return id && env().item_category ? env().item_category(id, &cat) : -1;
}
// A category the producer's carrier pass lists: Weapons (2), or one gems.sockets added in this process (a list the
// game built before a mod narrowed the mask again may still hold it).
bool gem_carrier_category(uint8_t cat) { return cat == 2 || (cat < 32 && ((sockets_seen() >> cat) & 1u)); }
enum GemRows { kRowsBroken = -1, kRowsNoCatalog = 0, kRowsOk = 1 };
// The producer lists only loose WeaponGem (15) items and carriers that hold a gem: Weapons (2), plus the categories
// gems.sockets widened (docs/re: 0xd27cb0). A row the catalog does not know is classified like the game did: a carrier
// when the model has a socket gem for its pide, otherwise a loose gem. A known item of another category, or a known
// carrier without its gem, breaks the contract.
GemRows gem_rows(GemReader& rd, const GemContext& c, const GemArray& a, GemFrame& frame) {
    uintptr_t sockets = 0; uint64_t count = 0;
    if (!rd.get(c.model, g_gem_l.sockets, sockets) || !rd.get(c.model, g_gem_l.socket_count, count) || count > kGemMax ||
        !GemReader::range(sockets, count, kViewBytes) || !rd.charge(static_cast<size_t>(a.count) * sizeof(KilnUiGemForgeCandidate)))
        return kRowsBroken;
    std::unordered_map<uint32_t, KilnUiItemView> gems;
    for (uint64_t i = 0; i < count; ++i) {
        GemRawView raw{};
        if (!rd.get(sockets, static_cast<size_t>(i) * kViewBytes, raw)) return kRowsBroken;
        auto v = gem_view(raw);
        if (!v.inventory_page || v.slot_index || !gems.emplace(v.inventory_page, v).second) return kRowsBroken;
    }
    frame.rows.reserve(static_cast<size_t>(a.count));
    for (uint32_t i = 0; i < a.count; ++i) {
        GemRawView raw{};
        if (!rd.get(a.data, static_cast<size_t>(i) * kViewBytes, raw)) return kRowsBroken;
        KilnUiGemForgeCandidate row{}; row.size = sizeof row; row.index = i;
        row.source_row = gem_view(raw);
        const auto& v = row.source_row;
        if (!v.inventory_page || v.slot_index >= 8 || !v.item || !v.count) return kRowsBroken;
        uint8_t cat = 0;
        const int known = gem_lookup(v.item, cat);
        if (known < 0) return kRowsNoCatalog;
        if (known && cat != 15 && !gem_carrier_category(cat)) return kRowsBroken;
        const auto it = v.client_entity ? gems.find(v.client_entity) : gems.end();
        const bool loose = known ? cat == 15 : it == gems.end();
        if (loose) {
            row.displayed_gem = v;
        } else {
            if (!v.client_entity || it == gems.end() || it->second.count != 1 || !it->second.client_entity) return kRowsBroken;
            uint8_t gem_cat = 0;
            const int gem_known = gem_lookup(it->second.item, gem_cat);
            if (gem_known < 0) return kRowsNoCatalog;
            if (gem_known && gem_cat != 15) return kRowsBroken;
            row.has_weapon_carrier = 1; row.weapon_carrier = v; row.displayed_gem = it->second;
        }
        frame.rows.push_back(row);
    }
    return kRowsOk;
}
void gem_capture_before(GemCapture& cap, uintptr_t state, uintptr_t header, GemReader& rd,
                        GemSelection& selection, GemContext& context, GemArray& array) {
    if (cap.seen) { gem_fail("more than one GEMS grid in a frame"); return; }
    cap.seen = true;
    if (!env().client || !env().client(&cap.client) || !cap.client.local_player) { gem_note("no client world or local player"); return; }
    KilnUiScreen before{};
    if (!env().screen || !env().screen(&before)) { gem_note("no screen state"); return; }
    cap.before_frame = before.frame;
    const int in_forge = gem_context(rd, cap.client, context);
    if (!in_forge) { gem_note("the GEMS grid drew outside the Play state's forge screen"); return; }
    const GemRows rows = in_forge < 0 || !gem_selection(rd, state, selection) || !gem_array(rd, header, array)
        ? kRowsBroken : gem_rows(rd, context, array, cap.frame);
    if (rows == kRowsBroken) { gem_fail("Gem Forge list, selection or local model is unreadable or invalid"); return; }
    if (rows == kRowsNoCatalog) { // this frame stays unavailable; the next may copy
        gem_note("Kiln's item catalog could not be asked about a row"); cap.frame.rows.clear(); return;
    }
    auto& m = cap.frame.meta;
    cap.selection = selection;
    m.size = sizeof m; m.ok = 1; m.count = static_cast<uint32_t>(array.count);
    m.local_player = context.player; m.mode = selection.mode;
    m.has_selected_row = selection.page != 0;
    m.selected_page = selection.page; m.selected_index = selection.slot;
    m.selected_weapon = gem_view(selection.weapon);
    m.has_selected_weapon = m.selected_weapon.item != 0;
    if (m.has_selected_weapon) {
        uint8_t cat = 0;
        const int known = gem_lookup(m.selected_weapon.item, cat);
        if (known < 0) {
            gem_note("Kiln's item catalog could not be asked about the selected weapon");
            m = {}; cap.frame.rows.clear(); // no catalog: this frame stays unavailable
        } else if ((known && !gem_carrier_category(cat)) || !m.selected_weapon.client_entity) {
            gem_fail("Gem Forge selected weapon is incoherent"); m.ok = 0;
        }
    }
}
struct GemGridCall {
    bool capture = false;
    uintptr_t state = 0;
    uintptr_t header = 0;
    GemReader rd{};
    GemSelection before{};
    GemContext context{};
    GemArray array{};
};
static_assert(std::is_trivially_destructible_v<GemGridCall>);
struct GemGridStack {
    static constexpr size_t kMax = 8;
    GemGridCall items[kMax]{};
    size_t depth = 0;
    uint32_t overflow = 0;
};
static_assert(std::is_trivially_destructible_v<GemGridStack>);
thread_local GemGridStack t_gem_grid_stack{};

void gem_grid_before_impl(uintptr_t state, uintptr_t header, uint8_t weapons) {
    if (t_gem_grid_stack.depth >= GemGridStack::kMax) {
        ++t_gem_grid_stack.overflow;
        return;
    }
    GemGridCall& gc = t_gem_grid_stack.items[t_gem_grid_stack.depth++];
    gc = GemGridCall{};
    gc.state = state;
    gc.header = header;
    GemCapture* cap = t_gem;
    gc.capture = cap && !weapons && gem_on();
    if (gc.capture) {
        try {
            gem_capture_before(*cap, state, header, gc.rd, gc.before, gc.context, gc.array);
        } catch (...) {
            gem_fail("Gem Forge copy could not be allocated");
        }
    }
}

void gem_grid_after_impl() {
    if (t_gem_grid_stack.overflow > 0) {
        --t_gem_grid_stack.overflow;
        return;
    }
    if (t_gem_grid_stack.depth == 0) return;
    GemGridCall& gc = t_gem_grid_stack.items[--t_gem_grid_stack.depth];
    GemCapture* cap = t_gem;
    if (gc.capture && cap && cap->frame.meta.ok && gem_on()) {
        GemSelection after;
        GemArray after_array;
        GemContext after_context;
        ClientNow now{};
        if (!gem_selection(gc.rd, gc.state, after) || !gem_array(gc.rd, gc.header, after_array)) {
            gem_fail("Gem Forge context became unreadable");
        } else if (!(after == gc.before)) {
            gem_note("the selection or mode changed during the GEMS grid");
            cap->frame.meta.ok = 0;
            cap->frame.meta.reason = KUI_STALE_FRAME;
        } else if (!(after_array == gc.array)) {
            gem_fail("Gem Forge input array changed during its grid call");
        } else if (!env().client(&now) || now.session != cap->client.session ||
                   now.local_player != cap->client.local_player) {
            gem_note("the session or local player changed during the GEMS grid");
            cap->frame.meta.ok = 0;
            cap->frame.meta.reason = KUI_STALE_FRAME;
        } else {
            const int valid = gem_context(gc.rd, now, after_context);
            if (valid < 0) gem_fail("Gem Forge local model became unreadable");
            if (valid != 1 || gc.context.play != after_context.play || gc.context.model != after_context.model) {
                gem_note("the forge's play state or local model changed during the GEMS grid");
                cap->frame.meta.ok = 0;
                cap->frame.meta.reason = KUI_STALE_FRAME;
            }
        }
    }
}

void hk_gem_grid(void* state, void* header, void* rect, void* actions, float lower, uint8_t weapons) {
    gem_grid_before_impl(reinterpret_cast<uintptr_t>(state), reinterpret_cast<uintptr_t>(header), weapons);
    g_gem_grid_next(state, header, rect, actions, lower, weapons);  // exactly once, including every refusal
    gem_grid_after_impl();
}
// RDI still names the selector before the menu restores its saved registers. Later grids and menu actions can
// change the selection after GEMS returns. Copy and compare here; never retain the selector pointer.
void on_gem_end_impl(uintptr_t selector) {
    GemCapture* cap = t_gem;
    if (!cap || !cap->frame.meta.ok || !gem_on()) return;
    GemReader rd;
    GemSelection after;
    if (!gem_selection(rd, selector, after)) {
        gem_fail("Gem Forge final selection became unreadable");
    } else if (!(after == cap->selection)) {
        gem_note("the selection or mode changed after the GEMS grid, before the menu ended");
        cap->frame.meta.ok = 0;
        cap->frame.meta.reason = KUI_STALE_FRAME;
    } else {
        cap->menu_checked = true;
    }
}
void KILN_CALL on_gem_end(KilnRegisters* r, void*) { on_gem_end_impl(r->rdi); }
bool gem_screen(const KilnUiScreen& s) { return s.available && s.ui_state == KILN_UI_STATE_PLAY && s.hud_screen == 45; }
bool gem_same(const GemFrame& a, const GemFrame& b) {
    // Frame stamps and C struct padding are not list identity.
    auto key = [](const KilnUiItemView& v) {
        return std::tie(v.flags, v.client_entity, v.server_entity, v.item, v.inventory_page, v.slot_index, v.count,
            v.durability, v.durability_max, v.fuel, v.fuel_max, v.units_per_charge, v.level, v.rarity);
    };
    const auto& am = a.meta; const auto& bm = b.meta;
    if (std::tie(am.local_player, am.mode, am.role, am.has_selected_row, am.has_selected_weapon, am.selected_page, am.selected_index) !=
        std::tie(bm.local_player, bm.mode, bm.role, bm.has_selected_row, bm.has_selected_weapon, bm.selected_page, bm.selected_index) ||
        key(am.selected_weapon) != key(bm.selected_weapon) || a.rows.size() != b.rows.size()) return false;
    for (size_t i = 0; i < a.rows.size(); ++i) {
        const auto& ar = a.rows[i]; const auto& br = b.rows[i];
        if (ar.index != br.index || ar.has_weapon_carrier != br.has_weapon_carrier ||
            key(ar.source_row) != key(br.source_row) || key(ar.displayed_gem) != key(br.displayed_gem) ||
            key(ar.weapon_carrier) != key(br.weapon_carrier)) return false;
    }
    return true;
}
void gem_publish(GemCapture& cap) {
    auto f = std::make_shared<GemFrame>(std::move(cap.frame));
    auto& m = f->meta;
    KilnUiScreen screen{}; ClientNow now{};
    const bool have_screen = env().screen && env().screen(&screen);
    const bool have_client = env().client && env().client(&now);
    const bool valid = gem_on() && m.ok && cap.menu_checked && have_screen && gem_screen(screen) &&
        have_client && now.session == cap.client.session && now.local_player == cap.client.local_player &&
        screen.frame == cap.before_frame + 1;
    m.size = sizeof m;
    m.session = now.session; m.frame = screen.frame;
    m.capture_ms = env().tick_ms ? env().tick_ms() : 0;
    if (!valid && cap.seen && m.ok) { // a coherent capture that publication refused: say which check
        gem_note(!gem_on() ? "the feature went off during the frame" :
                 !cap.menu_checked ? "the menu's end check did not run after the GEMS grid" :
                 !have_screen || !gem_screen(screen) ? "the screen was no longer the forge at publication" :
                 !have_client || now.session != cap.client.session || now.local_player != cap.client.local_player ?
                     "the session or local player changed before publication" :
                 "the UI frame counter did not advance by one");
    }
    if (!valid) {
        const uint32_t reason = m.reason ? m.reason : uint32_t(KUI_NO_FRAME);
        m = {}; m.size = sizeof m; m.reason = reason; m.session = now.session; m.frame = screen.frame;
        f->rows.clear();
    }
    {
        auto& r = gem_ring(); std::lock_guard lk(r.mu);
        if (!valid || !r.latest || r.latest->meta.session != m.session || !gem_same(*f, *r.latest)) {
            gem_clear_locked(r); ++r.generation;
        }
        m.generation = r.generation;
        auto stamp = [&](KilnUiItemView& v) { v.local_player = m.local_player; v.screen = screen; v.session = m.session; v.frame = m.frame; };
        if (valid) {
            if (m.has_selected_weapon) stamp(m.selected_weapon);
            for (auto& row : f->rows) { stamp(row.source_row); stamp(row.displayed_gem); if (row.has_weapon_carrier) stamp(row.weapon_carrier); }
            r.previous = std::move(r.latest); r.latest = f;
        }
        r.drawing = false;
    }
    const auto subs = providers(kListGemForge);
    for (const auto& p : *subs) {
        if (!provider_live(*p)) continue;
        if (env().call_gemforge && env().call_gemforge(reinterpret_cast<KilnUiGemForgeFn>(p->fn), &m, f->rows.data(), m.count, p->user)) succeeded(*p);
        else fault(*p, "faulted");
    }
}
#if defined(__clang__) || defined(__GNUC__)
__attribute__((noinline))
#elif defined(_MSC_VER)
__declspec(noinline)
#endif
bool gem_frame_begin_init() {
    if (!t_gem_slot) {
        try { t_gem_slot = new GemCapture; }
        catch (...) { gem_fail("Gem Forge frame buffer could not be allocated"); return false; }
    }
    auto& r = gem_ring();
    *t_gem_slot = GemCapture{};
    { std::lock_guard lk(r.mu); r.drawing = true; }
    t_gem = t_gem_slot;
    return true;
}
#if defined(__clang__) || defined(__GNUC__)
__attribute__((noinline))
#elif defined(_MSC_VER)
__declspec(noinline)
#endif
void gem_frame_finish(GemCapture* cap) {
    if (!cap) return;
    try { gem_publish(*cap); }
    catch (...) {
        gem_fail("Gem Forge frame could not be published");
        auto& r = gem_ring(); std::lock_guard lk(r.mu); r.drawing = false;
    }
    cap->frame.rows.clear();
}
#if defined(__clang__) || defined(__GNUC__)
__attribute__((noinline))
#elif defined(_MSC_VER)
__declspec(noinline)
#endif
void gem_frame_begin() {
    if (!t_gem_frames.enter(gem_frame_sp())) return;
    if (!gem_frame_begin_init()) t_gem_frames.reset();
}
#if defined(__clang__) || defined(__GNUC__)
__attribute__((noinline))
#elif defined(_MSC_VER)
__declspec(noinline)
#endif
void gem_frame_end() {
    if (!t_gem_frames.leave(gem_frame_sp())) return;
    GemCapture* cap = t_gem;
    t_gem = nullptr;
    gem_frame_finish(cap);
}
#if defined(__clang__) || defined(__GNUC__)
__attribute__((noinline))
#elif defined(_MSC_VER)
__declspec(noinline)
#endif
void gem_frame_abort() {
    if (!t_gem_frames.leave(gem_frame_sp())) return;
    GemCapture* cap = t_gem;
    t_gem = nullptr;
    if (cap) cap->frame.rows.clear();
    auto& r = gem_ring(); std::lock_guard lk(r.mu); r.drawing = false;
}
void hk_gem_frame(void* arg, void* other) {
    struct AbortGuard {
        bool done = false;
        ~AbortGuard() { if (!done) gem_frame_abort(); }
    } guard;
    gem_frame_begin();
    g_gem_frame_next(arg, other);
    guard.done = true;
    gem_frame_end();
}
bool install_gemforge(uint32_t list) {
    if (list != kListGemForge || !env().row_available || !env().row_available("ui.screens") ||
        !env().gemforge_abi || !env().gemforge_abi() || !load_view_layout(&g_gem_view)) {
        logf(KILN_LOG_ERROR, "ui.values: Gem Forge screen backend, untouched entry, ABI fingerprint or call edges unavailable");
        return false;
    }
    // The build's own layout (sigdb, per build: 0x18 for the local entity on client 26430625, 0x20 on 27054636). What
    // is checked is its shape: the places exist, a model holds its owner and socket list, the selection's slot byte and
    // the weapon view fit around the selected InventorySlotId (page u32, slot byte at the view's +slotIndex), the
    // header's three words are distinct.
    GemLayout l;
    struct Need { const char* name; size_t* out; };
    const Need need[] = {
        {"ui/ui.data", &l.data}, {"ui/state.ui_state", &l.ui_state}, {"ui/state.play", &l.play},
        {"ui/play.hud_screen", &l.hud}, {"ui/play.localEntity", &l.local}, {"ui/play.models", &l.models},
        {"ui/play.modelsCount", &l.models_count}, {"ui/model.owner", &l.owner}, {"ui/model.stride", &l.stride},
        {"ui/gemforge.sockets", &l.sockets}, {"ui/gemforge.socketCount", &l.socket_count}, {"ui/gemforge.mode", &l.mode},
        {"ui/gemforge.selected", &l.selected}, {"ui/gemforge.weapon", &l.weapon},
        {"ui/gemforge.arrayData", &l.arr_data}, {"ui/gemforge.arrayCount", &l.arr_count},
        {"ui/gemforge.arrayCapacity", &l.arr_capacity}};
    for (const Need& n : need) {
        int64_t v = 0;
        if (!sig_constant(n.name, &v) || v < 0) { logf(KILN_LOG_ERROR, "ui.values: Gem Forge: %s did not resolve", n.name); return false; }
        *n.out = static_cast<size_t>(v);
    }
    l.slot = l.selected + static_cast<size_t>(g_gem_view.index - g_gem_view.page);
    const auto apart = [](size_t a, size_t an, size_t b, size_t bn) { return a + an <= b || b + bn <= a; };
    if (l.stride < 4 || l.owner + 4 > l.stride || l.sockets + 8 > l.stride || l.socket_count + 8 > l.stride ||
        !apart(l.sockets, 8, l.socket_count, 8) || !apart(l.models, 8, l.models_count, 8) ||
        g_gem_view.index < g_gem_view.page || !apart(l.mode, 1, l.selected, 8) || !apart(l.weapon, kViewBytes, l.mode, 1) ||
        !apart(l.weapon, kViewBytes, l.selected, 8) || !apart(l.arr_data, 8, l.arr_count, 8) ||
        !apart(l.arr_data, 8, l.arr_capacity, 8) || !apart(l.arr_count, 8, l.arr_capacity, 8)) {
        logf(KILN_LOG_ERROR, "ui.values: Gem Forge: the build's play data, model or selection layout is not one Kiln reads");
        return false;
    }
    g_gem_l = l;
    uintptr_t grid = 0, frame = 0, end = 0, unused = 0;
    for (const char* name : {"ui/GemForgeMenu", "ui/GemForgeLists", "ui/GemForgeCandidates", "ui/GemForgeSourceRet",
         "ui/GemForgeSlotRet", "ui/GemForgeScreenCall", "ui/GemForgeListsCall", "ui/GemForgeGemsCall",
         "ui/GemForgeWeaponsCall", "ui/GemForgeSwitch", "ui/GemForgeLowerBoundary", "ui/PlayStateUi"})
        if (!sig_symbol(name, &unused)) return false;
    if (!sig_symbol("ui/UiApp", &g_gem_app) || !sig_symbol("ui/GemForgeGrid", &grid) ||
        !sig_symbol("ui/GemForgeEnd", &end) || !sig_symbol("ui/GameUiFrame", &frame)) return false;
    const KilnGateFunctionsApi* api = gf_api();
    gf::Subscription grid_after, grid_before, end_tap;
    if (gf_use_or_prod(api, api && gf::ui::gemForgeGrid::is_resolved(api) &&
                                gf::ui::gemForgeMenu::tap_end::is_resolved(api))) {
        // Subscribe after first, then before, for each paired hook.
        grid_after = gf::ui::gemForgeGrid::after(
            api, 0, [](const gf::ui::gemForgeGrid::AfterEvent&) { gem_grid_after_impl(); },
            0, 0, "ui.values/GemForgeGrid");
        if (grid_after) {
            grid_before = gf::ui::gemForgeGrid::before(
                api, 0, [](const gf::ui::gemForgeGrid::BeforeEvent& ev) {
                    gem_grid_before_impl(reinterpret_cast<uintptr_t>(ev.state),
                                         reinterpret_cast<uintptr_t>(ev.header), ev.weapons);
                },
                0, 0, "ui.values/GemForgeGrid");
        }
        if (grid_before) {
            end_tap = gf::ui::gemForgeMenu::tap_end::observe(
                api, 0, [](const gf::ui::gemForgeMenu::tap_end::Event& ev) {
                    on_gem_end_impl(reinterpret_cast<uintptr_t>(ev.forgeState));
                },
                0, 0, "ui.values/GemForgeEnd");
        }
        if (!grid_after || !grid_before || !end_tap) {
            end_tap.reset();
            grid_before.reset();
            grid_after.reset();
            return false;
        }
    } else {
        if (!env().hook_raw || !env().hook_mid) return false;
        auto rc = env().hook_raw(grid, "ui.values/GemForgeGrid", 0, reinterpret_cast<void*>(&hk_gem_grid),
                                 reinterpret_cast<void**>(&g_gem_grid_next));
        if (rc == KILN_OK) rc = env().hook_mid(end, "ui.values/GemForgeEnd", &on_gem_end);
        if (rc != KILN_OK || !g_gem_grid_next) return false;
    }
    if (api) {
        auto frame_after = gf::ui::gameUiFrame::after(
            api, 0, [](const gf::ui::gameUiFrame::AfterEvent&) { gem_frame_end(); }, /*priority=*/110, 0,
            "ui.values/GemForgeFrame");
        gf::Subscription frame_before;
        if (frame_after) {
            frame_before = gf::ui::gameUiFrame::before(
                api, 0, [](const gf::ui::gameUiFrame::BeforeEvent&) { gem_frame_begin(); }, /*priority=*/110, 0,
                "ui.values/GemForgeFrame");
        }
        if (!frame_after || !frame_before) {
            frame_before.reset();
            frame_after.reset();
            end_tap.reset();
            grid_before.reset();
            grid_after.reset();
            return false;
        }
        auto& subs = gem_frame_subs();
        subs.grid_after = std::move(grid_after);
        subs.grid_before = std::move(grid_before);
        subs.end_tap = std::move(end_tap);
        subs.after = std::move(frame_after);
        subs.before = std::move(frame_before);
        return true;
    }
    if (!env().hook_raw) return false;
    auto rc = env().hook_raw(frame, "ui.values/GemForgeFrame", 110, reinterpret_cast<void*>(&hk_gem_frame),
                             reinterpret_cast<void**>(&g_gem_frame_next));
    return rc == KILN_OK && g_gem_frame_next;
}
struct GemInstaller { GemInstaller() { set_installer(kListGemForge, &install_gemforge); } } g_gem_installer;
} // namespace

KilnResult gemforge_copy(KilnOwner owner, uint64_t session, uint64_t frame, KilnUiGemForgeFrame* out,
                        KilnUiGemForgeCandidate* rows, uint32_t capacity, uint32_t* required) {
    *required = 0;
    if (!env().client_side || !env().client_side()) return KILN_ERR_UNAVAILABLE;
    if (!env().owner_alive(owner)) return KILN_ERR_REVOKED;
    if (!ensure_installed(kListGemForge) || !gem_on()) {
        auto& r = gem_ring(); std::lock_guard lk(r.mu); gem_clear_locked(r);
        return KILN_ERR_UNAVAILABLE;
    }
    const uint32_t size = out->size, stride = capacity ? rows[0].size : 0;
    if (capacity && (stride > kGemBytes || !GemReader::range(reinterpret_cast<uintptr_t>(rows), capacity, stride))) return KILN_ERR_INVALID_ARGUMENT;
    *out = {}; out->size = size; out->reason = KUI_NO_FRAME;
    std::shared_ptr<const GemFrame> pick;
    {
        auto& r = gem_ring(); std::lock_guard lk(r.mu);
        // A frame in progress is temporarily unavailable, not an invalidation of retained copies.
        if (r.drawing) { out->reason = KUI_STALE_FRAME; return KILN_OK; }
        // Sample under the frame lock so a completed publication cannot overtake these stamps.
        ClientNow now{}; KilnUiScreen screen{};
        const bool current = env().client && env().client(&now) && now.local_player && env().screen && env().screen(&screen) && gem_screen(screen);
        const uint64_t ticks = env().tick_ms ? env().tick_ms() : 0;
        if (!current || (r.latest && (r.latest->meta.session != now.session || r.latest->meta.local_player != now.local_player ||
            r.latest->meta.frame != screen.frame || ticks < r.latest->meta.capture_ms || ticks - r.latest->meta.capture_ms > 1000))) {
            gem_clear_locked(r); out->reason = KUI_STALE_FRAME; return KILN_OK;
        }
        if (!session && !frame) pick = r.latest;
        else for (const auto& f : {r.latest, r.previous}) if (f && f->meta.session == session && f->meta.frame == frame) pick = f;
        if (pick && (ticks < pick->meta.capture_ms || ticks - pick->meta.capture_ms > 1000)) {
            out->reason = KUI_STALE_FRAME;
            return KILN_OK;
        }
    }
    if (!pick) { if (session || frame) out->reason = KUI_STALE_FRAME; return KILN_OK; }
    *out = pick->meta; out->size = size; *required = out->count;
    if (capacity < out->count) return KILN_ERR_BUFFER_TOO_SMALL;
    for (size_t i = 0; i < out->count; ++i) std::memcpy(reinterpret_cast<uint8_t*>(rows) + i * stride, &pick->rows[i], sizeof(*rows));
    return KILN_OK;
}
bool gemforge_grid_hooked() { return g_gem_grid_next != nullptr || static_cast<bool>(gem_frame_subs().grid_before); }

void gemforge_reset_for_tests() {
    auto& subs = gem_frame_subs();
    subs.before.reset();
    subs.after.reset();
    subs.end_tap.reset();
    subs.grid_before.reset();
    subs.grid_after.reset();
    t_gem_grid_stack.depth = 0;
    t_gem_grid_stack.overflow = 0;
    t_gem = nullptr;
    t_gem_frames.reset();
    auto& r = gem_ring(); std::lock_guard lk(r.mu);
    r.latest.reset(); r.previous.reset(); r.generation = 0; r.drawing = false;
    g_gem_failed = false; g_gem_app = 0; g_gem_grid_next = nullptr; g_gem_frame_next = nullptr; g_gem_view = {};
    g_gem_l = {};
}
} // namespace kiln::uivalues
