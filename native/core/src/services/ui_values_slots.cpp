// SPDX-License-Identifier: MIT
// gate: binder localUi (the game's own UI memory kiln.ui.values and its siblings read and draw into on this client:
// the client-owned kind localUi, schema/registry/localUi.json (mods' providers recorded with their owner, nothing of
// it reaches another player); DESIGN 8.1 G15)
// kiln.ui.values: the inventory slots the game drew in each completed UI frame (chapter 05a §2 "Slot geometry and
// hover", §5.3; capability ui.slots.inspect; geometry verification remains check 05a-c5).
//
//   ui.gameUiFrame before/after at priority +100  via kiln.gate.functions (raw link fallback in host tests), outside
//                                                 kiln.ui's own subscriptions (0): begins this thread's frame collector,
//                                                 lets the game and kiln.ui run (kiln.ui publishes its screen in after@0),
//                                                 then publishes the frame;
//   raw link on ui/ItemSlot                       void* item_slot(void* out32, void* descriptor, const void* options,
//                                                 void* context): pushes a slot collector (a nested call gets its own
//                                                 and gives the outer one back), calls on, then copies the 0x20-byte
//                                                 result (outer xywh, 16 state bytes) and the descriptor's view;
//   mid ui/SlotGeometry                           rax -> the inner bounds {x,y,w,h}, r15 = the descriptor: fills the
//                                                 innermost collector of that descriptor.
// A frame holds at most 4096 slot draws; more publish an unavailable frame (KUI_FRAME_BUDGET), never a partial list.
// The last two completed frames are kept as immutable snapshots for copy_slots; subscribe_slots observers get each one
// on the UI thread after the frame. Only values are copied: no descriptor, view or result pointer leaves a callback.
//
// The holder (ruling 9, for 13d-shroudlink's slot marks): at the frame's first slot, while the game's UiApp frame
// context is valid, the play data's inventory models give each page's holder (the model's owner) and the page's
// position among that holder's pages. Kiln gives every holder a lifetime serial: a new one when it first shows in a
// client session or shows again after a frame in which the models were read without it.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <memory>
#include <mutex>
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

constexpr uint32_t kSlotsBudget = 4096;
constexpr size_t kRecordMin = offsetof(KilnUiVisibleSlotV2, holder);  // the chapter's record (88 bytes)

struct SlotsLayout {
    ViewLayout view;
    int64_t state = 0;         // the result's state bytes (ui/slot.hoverCandidate)
    int64_t result_bytes = 0;  // ui/slot.resultBytes
    int64_t frame_arg = 0, canvas_w = 0, canvas_h = 0, viewport = 0, ppu = 0;
    // the holders, through the frame's play data (optional: no holder when one is missing)
    uintptr_t ui_app = 0;
    int64_t data = 0, play = 0, models = 0, models_count = 0, owner = 0, stride = 0, views = 0, views_count = 0;
    bool holders = false;
};
SlotsLayout g_sl;
using ItemSlotFn = void* (*)(void*, void*, const void*, void*);
using FrameFn = void (*)(void*, void*);
ItemSlotFn g_item_slot_next = nullptr;
FrameFn g_frame_next = nullptr;

// ---- the thread's collectors ----
struct SlotCollector {
    uintptr_t descriptor = 0;
    float inner[4] = {};
    bool inner_seen = false;
};
static_assert(std::is_trivially_destructible_v<SlotCollector>);
struct SlotStack {
    static constexpr size_t kMax = 16;
    SlotCollector items[kMax]{};
    SlotCollector* prev[kMax]{};
    size_t depth = 0;
    uint32_t overflow = 0;
};
static_assert(std::is_trivially_destructible_v<SlotStack>);
thread_local SlotCollector* t_slot = nullptr;
thread_local SlotStack t_slot_stack{};

struct PageInfo {
    uint32_t holder = 0, ordinal = 0;
};
struct FrameCollector {
    std::vector<KilnUiVisibleSlotV2>* slots = nullptr;  // reused buffer of the UI thread
    bool overflow = false;
    bool holders_read = false;
    bool holders_valid = false;
    std::unordered_map<uint32_t, PageInfo>* pages = nullptr;
};
static_assert(std::is_trivially_destructible_v<FrameCollector>);
#if defined(__clang__) || defined(__GNUC__)
__attribute__((noinline)) uintptr_t slots_frame_sp() noexcept {
    return reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
}
#elif defined(_MSC_VER)
__declspec(noinline) uintptr_t slots_frame_sp() noexcept {
    return reinterpret_cast<uintptr_t>(_AddressOfReturnAddress());
}
#else
uintptr_t slots_frame_sp() noexcept {
    volatile uintptr_t anchor = 0;
    return reinterpret_cast<uintptr_t>(&anchor);
}
#endif

struct SlotsFrameDepth {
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
static_assert(std::is_trivially_destructible_v<SlotsFrameDepth>);
thread_local FrameCollector* t_frame = nullptr;
thread_local FrameCollector t_frame_storage{};
thread_local SlotsFrameDepth t_frame_frames{};

struct SlotsGfSubs {
    gf::Subscription geometry;
    gf::Subscription slot_before;
    gf::Subscription slot_after;
    gf::Subscription before;
    gf::Subscription after;
};
SlotsGfSubs& slots_frame_subs() {
    static auto* s = new SlotsGfSubs;  // never destroyed: the UI thread may publish while the process ends
    return *s;
}

using Frame = SlotsSnapshot;
struct Ring {
    std::mutex mu;
    std::shared_ptr<const Frame> latest, previous;
    // holders' lifetime serials
    std::unordered_map<uint32_t, std::pair<uint64_t, uint64_t>> holders;  // holder -> (serial, models read index)
    uint64_t holders_session = 0, reads = 0, next_serial = 1;
};
Ring& ring() {
    static Ring* r = new Ring;  // never destroyed: the UI thread may publish while the process ends
    return *r;
}

bool rect_ok(const float* r) {
    for (int i = 0; i < 4; ++i)
        if (!std::isfinite(r[i])) return false;
    return r[2] > 0 && r[3] > 0;
}

// The pages of the frame's play data: holder and ordinal of each page entity.
bool read_holders(std::unordered_map<uint32_t, PageInfo>& pages) {
    const SlotsLayout& L = g_sl;
    if (!L.holders) return false;
    uintptr_t app = 0, data = 0, state = 0, play = 0, models = 0;
    uint64_t count = 0;
    if (!game_read(L.ui_app, &app) || !game_read(app + L.data, &data) || !game_read(data, &state) ||
        !game_read(state + L.play, &play) || !game_read(play + L.models, &models) ||
        !game_read(play + L.models_count, &count) || count > 64 || (count && !models))
        return false;
    struct OwnerOrdinal {
        uint32_t owner = 0;
        uint32_t ordinal = 0;
    };
    OwnerOrdinal ordinals[64]{};
    size_t ordinal_count = 0;
    constexpr uint64_t kViewBatch = 64;
    uint8_t batch[kViewBatch * kViewBytes];
    for (uint64_t m = 0; m < count; ++m) {
        const uintptr_t model = models + m * static_cast<uint64_t>(L.stride);
        uint32_t owner = 0;
        uintptr_t views = 0;
        uint64_t n = 0;
        if (!game_read(model + L.owner, &owner) || !game_read(model + L.views, &views) ||
            !game_read(model + L.views_count, &n) || n > 4096 || (n && !views))
            return false;
        uint32_t* ordinal = nullptr;
        if (owner != 0) {
            for (size_t k = 0; k < ordinal_count; ++k) {
                if (ordinals[k].owner == owner) {
                    ordinal = &ordinals[k].ordinal;
                    break;
                }
            }
            if (!ordinal) {
                ordinals[ordinal_count] = OwnerOrdinal{owner, 0};
                ordinal = &ordinals[ordinal_count].ordinal;
                ++ordinal_count;
            }
        }
        for (uint64_t i = 0; i < n;) {
            const uint64_t chunk = (std::min)(n - i, kViewBatch);
            if (!env().read(batch, views + i * kViewBytes, static_cast<size_t>(chunk * kViewBytes))) return false;
            if (ordinal) {
                for (uint64_t k = 0; k < chunk; ++k) {
                    uint32_t page = 0;
                    std::memcpy(&page, batch + k * kViewBytes + L.view.page, 4);
                    if (page && pages.try_emplace(page, PageInfo{owner, *ordinal}).second) ++(*ordinal);
                }
            }
            i += chunk;
        }
    }
    return true;
}

void record(FrameCollector& f, const SlotCollector& c, uintptr_t out) {
    if (f.overflow) return;
    if (f.slots->size() >= kSlotsBudget) {
        f.overflow = true;
        return;
    }
    KilnUiVisibleSlotV2 s{};
    s.size = sizeof s;
    s.occurrence = static_cast<uint32_t>(f.slots->size());
    constexpr size_t kOutReadMax = 64;
    uint8_t out_buf[kOutReadMax];
    if (out && g_sl.result_bytes > 0 && static_cast<size_t>(g_sl.result_bytes) <= kOutReadMax && env().read &&
        env().read(out_buf, out, static_cast<size_t>(g_sl.result_bytes))) {
        float outer[4];
        std::memcpy(outer, out_buf, sizeof outer);
        if (rect_ok(outer)) {
            s.available |= KUI_OUTER_RECT;
            s.outer_ui = KilnUiRect{outer[0], outer[1], outer[2], outer[3]};
        }
        std::memcpy(s.native_state, out_buf + static_cast<size_t>(g_sl.state), sizeof s.native_state);
        s.available |= KUI_NATIVE_STATE;
    } else {
        float outer[4];
        if (game_read(out, &outer)) {
            if (rect_ok(outer)) {
                s.available |= KUI_OUTER_RECT;
                s.outer_ui = KilnUiRect{outer[0], outer[1], outer[2], outer[3]};
            }
        }
        if (env().read(s.native_state, out + static_cast<uintptr_t>(g_sl.state), sizeof s.native_state))
            s.available |= KUI_NATIVE_STATE;
    }
    if (c.inner_seen && rect_ok(c.inner)) {
        s.available |= KUI_INNER_RECT;
        s.inner_ui = KilnUiRect{c.inner[0], c.inner[1], c.inner[2], c.inner[3]};
    }
    uintptr_t view = 0;
    uint8_t raw[kViewBytes];
    if (game_read(c.descriptor, &view) && env().read(raw, view, sizeof raw)) {
        KilnUiItemView v{};
        fill_view(raw, g_sl.view, 0, &v);
        uint32_t page;
        std::memcpy(&page, raw + g_sl.view.page, 4);
        s.inventory_page = page;
        s.slot_index = raw[g_sl.view.index];
        s.item = v.item;
        s.count = v.count;
        s.client_entity = v.client_entity;
        s.view_flags = v.flags;
        if (v.item != 0) {  // dev.30.5 (#121): the level and rarity the game draws the slot with (the tooltip's values)
            s.level = v.level;
            s.rarity = v.rarity;
            s.available |= KUI_ITEM_VALUES;
        }
        if (!f.holders_read) {
            f.holders_read = true;
            f.holders_valid = read_holders(*f.pages);  // UiApp exists only while the frame runs
            if (!f.holders_valid) f.pages->clear();  // never publish a partial holder map
        }
        const auto it = f.pages->find(page);
        if (page && it != f.pages->end()) {
            s.holder = it->second.holder;
            s.page_ordinal = it->second.ordinal;
            s.holder_flags = KUI_HOLDER_KNOWN | KUI_HOLDER_ORDINAL;
        }
    }
    f.slots->push_back(s);
}

void slot_before_impl(uintptr_t descriptor) {
    if (t_slot_stack.depth >= SlotStack::kMax) {
        ++t_slot_stack.overflow;
        return;
    }
    SlotCollector& c = t_slot_stack.items[t_slot_stack.depth];
    c = SlotCollector{};
    c.descriptor = descriptor;
    t_slot_stack.prev[t_slot_stack.depth] = t_slot;
    t_slot = &c;
    ++t_slot_stack.depth;
}

void slot_after_impl(uintptr_t out) {
    if (t_slot_stack.overflow > 0) {
        --t_slot_stack.overflow;
        return;
    }
    if (t_slot_stack.depth == 0) return;
    --t_slot_stack.depth;
    const SlotCollector c = t_slot_stack.items[t_slot_stack.depth];
    t_slot = t_slot_stack.prev[t_slot_stack.depth];
    if (FrameCollector* f = t_frame) record(*f, c, out);
}

void* hk_item_slot(void* out, void* descriptor, const void* options, void* context) {
    SlotCollector c;
    c.descriptor = reinterpret_cast<uintptr_t>(descriptor);
    SlotCollector* outer = t_slot;
    struct SlotGuard {
        SlotCollector* saved;
        ~SlotGuard() { t_slot = saved; }
    } sg{outer};
    t_slot = &c;
    void* result = g_item_slot_next(out, descriptor, options, context);
    t_slot = outer;
    if (FrameCollector* f = t_frame) record(*f, c, reinterpret_cast<uintptr_t>(out));
    return result;
}

void on_geometry_impl(uintptr_t node, uintptr_t rect_ptr) {
    SlotCollector* c = t_slot;
    if (!c || c->descriptor != node) return;
    c->inner_seen = game_read(rect_ptr, &c->inner);
}

void KILN_CALL on_geometry(KilnRegisters* r, void*) { on_geometry_impl(r->r15, r->rax); }

void publish(FrameCollector& f, uintptr_t sys10) {
    auto frame = std::make_shared<Frame>();
    KilnUiSlotsFrame& m = frame->meta;
    m.size = sizeof m;
    ClientNow now{};
    if (env().client) env().client(&now);
    m.local_player = now.local_player;
    m.session = now.session;
    KilnUiScreen screen{};
    if (env().screen && env().screen(&screen)) {
        m.screen = screen;  // kiln.ui published this frame's screen inside the chain
        m.frame = screen.frame;
    }
    m.capture_ms = env().tick_ms ? env().tick_ms() : 0;
    // the open container (dev.30.5): kiln.ui's screen_target, published inside the chain for this frame, only on the
    // screens it is read for (22 storage chest, 41 the chest-style transfer screen, 28 a factory station)
    uint32_t container = 0;
    if (m.screen.size && m.screen.ui_state == KILN_UI_STATE_PLAY &&
        (m.screen.hud_screen == 22 || m.screen.hud_screen == 41 || m.screen.hud_screen == 28) && env().screen_target)
        container = env().screen_target();
    const uintptr_t sys = sys10 - static_cast<uintptr_t>(g_sl.frame_arg);
    float vp[4] = {};
    if (sys10 && game_read(sys + g_sl.canvas_w, &m.canvas_width) && game_read(sys + g_sl.canvas_h, &m.canvas_height) &&
        game_read(sys + g_sl.ppu, &m.pixels_per_unit) && game_read(sys + g_sl.viewport, &vp)) {
        m.viewport_px = KilnUiRect{vp[0], vp[1], vp[2], vp[3]};
        auto in = [](float v, float lo, float hi) { return std::isfinite(v) && v >= lo && v <= hi; };
        if (in(m.pixels_per_unit, 0.05f, 50.0f) && in(m.canvas_width, 100.0f, 100000.0f) &&
            in(m.canvas_height, 100.0f, 100000.0f) && in(vp[2], 1.0f, 65536.0f) && in(vp[3], 1.0f, 65536.0f) &&
            in(vp[0], -65536.0f, 65536.0f) && in(vp[1], -65536.0f, 65536.0f))
            m.transform_flags = KUI_VIEWPORT;  // KUI_PIXEL_MAPPING_VERIFIED waits for check 05a-c5
    }
    if (f.overflow) {
        m.ok = 0;
        m.reason = KUI_FRAME_BUDGET;
    } else {
        m.ok = 1;
        if (!f.slots->empty()) frame->slots = *f.slots;
        m.count = static_cast<uint32_t>(frame->slots.size());
    }
    {
        Ring& r = ring();
        std::lock_guard lk(r.mu);
        // holders' lifetime serials
        if (r.holders_session != now.session) {
            r.holders.clear();
            r.holders_session = now.session;
        }
        if (f.holders_read && !f.holders_valid) r.holders.clear();
        if (f.holders_valid) {
            const uint64_t read = ++r.reads;
            for (const auto& [page, info] : *f.pages) {  // every holder of this frame's models, drawn or not
                auto [it, fresh] = r.holders.try_emplace(info.holder, std::make_pair(0ull, 0ull));
                if (fresh || it->second.second + 1 < read) it->second.first = r.next_serial++;  // new, or back again
                it->second.second = read;
            }
            std::erase_if(r.holders, [&](const auto& kv) { return kv.second.second != read; });
            for (auto& s : frame->slots) {
                if (!(s.holder_flags & KUI_HOLDER_KNOWN)) continue;
                s.holder_serial = r.holders[s.holder].first;
                if (now.local_player && s.holder == now.local_player) s.holder_flags |= KUI_HOLDER_LOCAL_PLAYER;
                // dev.30.5 (#121): the local player and the open container are the server's entities of those ids, and
                // so are their item entities (a joined client keeps every replicated id and makes none of its own)
                if (s.holder && ((s.holder_flags & KUI_HOLDER_LOCAL_PLAYER) || s.holder == container)) {
                    s.holder_flags |= KUI_HOLDER_SERVER_PROVEN;
                    if ((s.view_flags & KUI_CLIENT_ENTITY) && s.client_entity) {
                        s.server_entity = s.client_entity;
                        s.view_flags |= KUI_SERVER_ENTITY;
                    }
                }
            }
        }
        for (auto& s : frame->slots)
            if (m.transform_flags & KUI_VIEWPORT) s.available |= KUI_VIEWPORT;
        r.previous = std::move(r.latest);
        r.latest = frame;
    }
    // slot clicks pressed since the last frame (ui_values_inventory.cpp), then the subscribers, on this (the UI)
    // thread after the frame
    clicks_frame_published(m.session);
    if (!any(kListSlots)) return;
    thread_local std::vector<KilnUiVisibleSlot>* t_legacy = nullptr;  // never freed: no TLS destructor in kiln-core
    bool legacy_built = false;
    const auto subs = providers(kListSlots);
    for (const auto& sp : *subs) {
        Provider& p = *sp;
        if (!provider_live(p)) continue;
        bool called = false;
        if (p.flags == sizeof(KilnUiVisibleSlotV2)) {
            called = env().call_slots_v2 && env().call_slots_v2(reinterpret_cast<KilnUiSlotsFnV2>(p.fn),
                &m, frame->slots.data(), m.count, p.user);
        } else {
            if (!legacy_built) {
                if (!t_legacy) t_legacy = new std::vector<KilnUiVisibleSlot>();
                t_legacy->resize(m.count);
                for (uint32_t i = 0; i < m.count; ++i) {
                    std::memcpy(&(*t_legacy)[i], &frame->slots[i], sizeof(KilnUiVisibleSlot));
                    (*t_legacy)[i].size = sizeof(KilnUiVisibleSlot);
                    (*t_legacy)[i].available &= ~KUI_ITEM_VALUES;
                }
                legacy_built = true;
            }
            called = env().call_slots && env().call_slots(reinterpret_cast<KilnUiSlotsFn>(p.fn),
                &m, t_legacy->data(), m.count, p.user);
        }
        if (called) succeeded(p); else fault(p, "faulted");
    }
}

#if defined(__clang__) || defined(__GNUC__)
__attribute__((noinline))
#elif defined(_MSC_VER)
__declspec(noinline)
#endif
bool slots_frame_begin_init() {
    thread_local std::vector<KilnUiVisibleSlotV2>* t_buffer = nullptr;  // never freed: no TLS destructor in kiln-core
    thread_local std::unordered_map<uint32_t, PageInfo>* t_pages = nullptr;
    try {
        if (!t_buffer) {
            auto buf = std::make_unique<std::vector<KilnUiVisibleSlotV2>>();
            buf->reserve(256);
            t_buffer = buf.release();
        }
        if (!t_pages) t_pages = new std::unordered_map<uint32_t, PageInfo>;
    } catch (...) {
        return false;
    }
    t_buffer->clear();
    t_pages->clear();
    t_frame_storage = FrameCollector{};
    t_frame_storage.slots = t_buffer;
    t_frame_storage.pages = t_pages;
    t_frame = &t_frame_storage;
    return true;
}

#if defined(__clang__) || defined(__GNUC__)
__attribute__((noinline))
#elif defined(_MSC_VER)
__declspec(noinline)
#endif
void slots_frame_finish(FrameCollector* f, uintptr_t sys10) {
    if (f) publish(*f, sys10);
}

#if defined(__clang__) || defined(__GNUC__)
__attribute__((noinline))
#elif defined(_MSC_VER)
__declspec(noinline)
#endif
void slots_frame_begin() {
    if (!t_frame_frames.enter(slots_frame_sp())) return;  // a frame inside a frame (not seen): not collected separately
    if (!slots_frame_begin_init()) t_frame_frames.reset();
}

#if defined(__clang__) || defined(__GNUC__)
__attribute__((noinline))
#elif defined(_MSC_VER)
__declspec(noinline)
#endif
void slots_frame_end(uintptr_t sys10) {
    if (!t_frame_frames.leave(slots_frame_sp())) return;
    FrameCollector* f = t_frame;
    t_frame = nullptr;
    slots_frame_finish(f, sys10);
}

#if defined(__clang__) || defined(__GNUC__)
__attribute__((noinline))
#elif defined(_MSC_VER)
__declspec(noinline)
#endif
void slots_frame_abort() {
    if (!t_frame_frames.leave(slots_frame_sp())) return;
    t_frame = nullptr;
}

void hk_frame(void* sys10, void* p2) {
    struct AbortGuard {
        bool done = false;
        ~AbortGuard() { if (!done) slots_frame_abort(); }
    } guard;
    slots_frame_begin();
    g_frame_next(sys10, p2);
    guard.done = true;
    slots_frame_end(reinterpret_cast<uintptr_t>(sys10));
}

bool install_slots(uint32_t list) {
    if (list != kListSlots) return false;
    if (!env().row_available || !env().row_available("ui.screens")) {
        logf(KILN_LOG_ERROR, "ui.values: ui.screens (kiln.ui's frame backend) is not available: no slot inspection");
        return false;
    }
    SlotsLayout& L = g_sl;
    int64_t result = 0;
    uintptr_t item_slot = 0, geometry = 0, frame = 0;
    // the result's size is the build's (sigdb ui/slot.resultBytes, pinned by ui/ItemSlotResult's two 16-byte stores;
    // since 0.2.0-dev.32.16 no size of Kiln's): the state bytes Kiln reads must lie inside it, after the rect
    if (!load_view_layout(&L.view) || !sig_constant("ui/slot.resultBytes", &result) ||
        !sig_constant("ui/slot.hoverCandidate", &L.state) ||
        L.state < 16 || L.state + 16 > result || !sig_constant("ui/sys.frame_arg", &L.frame_arg) ||
        !sig_constant("ui/sys.canvas_w", &L.canvas_w) || !sig_constant("ui/sys.canvas_h", &L.canvas_h) ||
        !sig_constant("ui/sys.viewport", &L.viewport) || !sig_constant("ui/sys.px_per_unit", &L.ppu) ||
        !sig_symbol("ui/ItemSlot", &item_slot) || !sig_symbol("ui/SlotGeometry", &geometry) ||
        !sig_symbol("ui/GameUiFrame", &frame)) {
        logf(KILN_LOG_ERROR, "ui.values: the slot symbols or constants did not resolve");
        return false;
    }
    L.result_bytes = result;
    L.holders = sig_symbol("ui/UiApp", &L.ui_app) && sig_constant("ui/ui.data", &L.data) &&
                sig_constant("ui/state.play", &L.play) && sig_constant("ui/play.models", &L.models) &&
                sig_constant("ui/play.modelsCount", &L.models_count) && sig_constant("ui/model.owner", &L.owner) &&
                sig_constant("ui/model.stride", &L.stride) && sig_constant("ui/model.views", &L.views) &&
                sig_constant("ui/model.viewsCount", &L.views_count) && L.stride > 0;
    if (!L.holders) logf(KILN_LOG_WARN, "ui.values: the inventory models are not readable: slots carry no holder");
    // the geometry mid first, then the slot wrapper, then the frame: each one only records into the one after it
    const KilnGateFunctionsApi* api = gf_api();
    gf::Subscription geom, slot_after, slot_before;
    if (gf_use_or_prod(api, api && gf::ui::itemSlot::tap_geometry::is_resolved(api))) {
        geom = gf::ui::itemSlot::tap_geometry::observe(
            api, 0, [](const gf::ui::itemSlot::tap_geometry::Event& ev) {
                on_geometry_impl(reinterpret_cast<uintptr_t>(ev.slotNode), reinterpret_cast<uintptr_t>(ev.rectPtr));
            },
            0, 0, "ui.values/SlotGeometry");
        if (!geom) {
            logf(KILN_LOG_ERROR, "ui.values: hooking the slot sites failed (%d)", geom.status());
            return false;
        }
    } else {
        const KilnResult rc =
            env().hook_mid ? env().hook_mid(geometry, "ui.values/SlotGeometry", &on_geometry) : KILN_ERR_UNAVAILABLE;
        if (rc != KILN_OK) {
            logf(KILN_LOG_ERROR, "ui.values: hooking the slot sites failed (%d)", rc);
            return false;
        }
    }
    if (gf_use_or_prod(api, api && gf::ui::itemSlot::is_resolved(api))) {
        // Subscribe after first, then before, for each paired hook.
        slot_after = gf::ui::itemSlot::after(
            api, 0, [](const gf::ui::itemSlot::AfterEvent& ev) {
                slot_after_impl(reinterpret_cast<uintptr_t>(ev.out));
            },
            0, 0, "ui.values/ItemSlot");
        if (slot_after) {
            slot_before = gf::ui::itemSlot::before(
                api, 0, [](const gf::ui::itemSlot::BeforeEvent& ev) {
                    slot_before_impl(reinterpret_cast<uintptr_t>(ev.descriptor));
                },
                0, 0, "ui.values/ItemSlot");
        }
        if (!slot_after || !slot_before) {
            const KilnResult err = !slot_after ? slot_after.status() : slot_before.status();
            slot_before.reset();
            slot_after.reset();
            geom.reset();
            logf(KILN_LOG_ERROR, "ui.values: hooking the slot sites failed (%d)", err);
            return false;
        }
    } else {
        const KilnResult rc =
            env().hook_raw ? env().hook_raw(item_slot, "ui.values/ItemSlot", 0, reinterpret_cast<void*>(&hk_item_slot),
                                            reinterpret_cast<void**>(&g_item_slot_next))
                           : KILN_ERR_UNAVAILABLE;
        if (rc != KILN_OK || !g_item_slot_next) {
            geom.reset();
            logf(KILN_LOG_ERROR, "ui.values: hooking the slot sites failed (%d)", rc);
            return false;
        }
    }
    if (api) {
        auto frame_after = gf::ui::gameUiFrame::after(
            api, 0, [](const gf::ui::gameUiFrame::AfterEvent& ev) {
                slots_frame_end(reinterpret_cast<uintptr_t>(ev.uiSystem));
            },
            /*priority=*/100, 0, "ui.values/GameUiFrame");
        gf::Subscription frame_before;
        if (frame_after) {
            frame_before = gf::ui::gameUiFrame::before(
                api, 0, [](const gf::ui::gameUiFrame::BeforeEvent&) { slots_frame_begin(); }, /*priority=*/100, 0,
                "ui.values/GameUiFrame");
        }
        if (!frame_after || !frame_before) {
            const KilnResult err = !frame_after ? frame_after.status() : frame_before.status();
            frame_before.reset();
            frame_after.reset();
            slot_before.reset();
            slot_after.reset();
            geom.reset();
            logf(KILN_LOG_ERROR, "ui.values: hooking the slot sites failed (%d)", err);
            return false;
        }
        auto& subs = slots_frame_subs();
        subs.geometry = std::move(geom);
        subs.slot_after = std::move(slot_after);
        subs.slot_before = std::move(slot_before);
        subs.after = std::move(frame_after);
        subs.before = std::move(frame_before);
        return true;
    }
    const KilnResult rc =
        env().hook_raw ? env().hook_raw(frame, "ui.values/GameUiFrame", 100, reinterpret_cast<void*>(&hk_frame),
                                        reinterpret_cast<void**>(&g_frame_next))
                       : KILN_ERR_UNAVAILABLE;
    if (rc != KILN_OK || !g_frame_next) {
        logf(KILN_LOG_ERROR, "ui.values: hooking the slot sites failed (%d)", rc);
        return false;
    }
    return true;
}

struct SlotsInstaller {
    SlotsInstaller() { set_installer(kListSlots, &install_slots); }
} g_slots_installer;

}  // namespace

KilnResult slots_copy(KilnOwner owner, uint64_t expected_session, uint64_t expected_frame, KilnUiSlotsFrame* frame,
                      KilnUiVisibleSlotV2* slots, uint32_t capacity, uint32_t* required) {
    const uint32_t stride = capacity ? slots[0].size : static_cast<uint32_t>(sizeof(KilnUiVisibleSlotV2));
    if (capacity && stride < kRecordMin) return KILN_ERR_INVALID_ARGUMENT;
    if (!env().client_side || !env().client_side()) return KILN_ERR_UNAVAILABLE;
    if (!env().owner_alive(owner)) return KILN_ERR_REVOKED;
    if (!ensure_installed(kListSlots)) return KILN_ERR_UNAVAILABLE;
    *required = 0;
    ClientNow now{};
    const bool have_client = env().client && env().client(&now);
    std::shared_ptr<const Frame> pick;
    {
        Ring& r = ring();
        std::lock_guard lk(r.mu);
        if (!r.latest) {
            const uint32_t size = frame->size;
            *frame = KilnUiSlotsFrame{};
            frame->size = size;
            frame->reason = KUI_NO_FRAME;
            return KILN_OK;
        }
        if (expected_session == 0 && expected_frame == 0) {
            pick = r.latest;
        } else {
            for (const auto& f : {r.latest, r.previous})
                if (f && f->meta.session == expected_session && f->meta.frame == expected_frame) pick = f;
        }
    }
    if (!have_client || (pick && pick->meta.session != now.session)) pick.reset();
    const uint32_t size = frame->size;
    if (!pick) {
        *frame = KilnUiSlotsFrame{};
        frame->size = size;
        frame->reason = KUI_STALE_FRAME;
        return KILN_OK;
    }
    *frame = pick->meta;  // the whole metadata, also when the records do not fit
    frame->size = size;
    *required = pick->meta.count;
    if (!pick->meta.ok) return KILN_OK;
    if (capacity < pick->meta.count) return KILN_ERR_BUFFER_TOO_SMALL;
    const size_t n = std::min<size_t>(stride, sizeof(KilnUiVisibleSlotV2));
    auto* out = reinterpret_cast<uint8_t*>(slots);
    for (uint32_t i = 0; i < pick->meta.count; ++i) {
        KilnUiVisibleSlotV2 s = pick->slots[i];
        s.size = static_cast<uint32_t>(n);
        std::memcpy(out + static_cast<size_t>(i) * stride, &s, n);
    }
    return KILN_OK;
}

std::shared_ptr<const SlotsSnapshot> slots_latest() {
    Ring& r = ring();
    std::lock_guard lk(r.mu);
    return r.latest;
}

void prove_detail_server_entity(KilnUiItemView* v) {
    constexpr uint32_t kNeed = KUI_DETAIL_COPY | KUI_CLIENT_ENTITY;
    if ((v->flags & (kNeed | KUI_SYNTHETIC | KUI_SERVER_ENTITY)) != kNeed || !v->client_entity || !v->item) return;
    // the table is the frame kiln.ui last completed, of this session: the frame this detail is built in follows it
    if (!v->session || !v->screen.size) return;
    const auto frame = slots_latest();
    if (!frame || !frame->meta.ok || frame->meta.session != v->session || frame->meta.frame != v->screen.frame) return;
    bool proven = false;
    for (const KilnUiVisibleSlotV2& s : frame->slots) {
        if (!(s.view_flags & KUI_CLIENT_ENTITY) || s.client_entity != v->client_entity || s.item != v->item) continue;
        if ((v->flags & KUI_INVENTORY_SLOT) && s.inventory_page != v->inventory_page) continue;  // drawn elsewhere
        // publish() gave the slot its server entity under the #121 rule; a slot of the entity that did not get one
        // (a holder that is not proven) leaves the entity unproven, whatever else draws it
        if (!(s.holder_flags & KUI_HOLDER_SERVER_PROVEN) || !(s.view_flags & KUI_SERVER_ENTITY) ||
            s.server_entity != v->client_entity)
            return;
        proven = true;
    }
    if (!proven) return;
    v->server_entity = v->client_entity;
    v->flags |= KUI_SERVER_ENTITY;
}

void slots_reset_for_tests() {
    auto& subs = slots_frame_subs();
    subs.before.reset();
    subs.after.reset();
    subs.slot_before.reset();
    subs.slot_after.reset();
    subs.geometry.reset();
    t_slot = nullptr;
    t_slot_stack.depth = 0;
    t_slot_stack.overflow = 0;
    t_frame = nullptr;
    t_frame_frames.reset();
    Ring& r = ring();
    std::lock_guard lk(r.mu);
    r.latest.reset();
    r.previous.reset();
    r.holders.clear();
    r.holders_session = r.reads = 0;
    r.next_serial = 1;
    g_sl = {};
    g_item_slot_next = nullptr;
    g_frame_next = nullptr;
}

}  // namespace kiln::uivalues
