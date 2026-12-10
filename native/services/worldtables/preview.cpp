// SPDX-License-Identifier: MIT
// gate: binder hooks (kiln.worldtables' large shape previews: two client mid hooks give a fresh preview object, and the rotation's stack copy of it, Kiln's allocator; they write only the storage words sigdb names)
// See preview.h. What the hooks write, and when:
//  - worldtables/PreviewSizeCheck, the fill's size check: a fresh object (inline room, no allocator, empty) whose fill wants more
//    cells than the inline room and at most kMaxPreviewCells gets Kiln's storage for kMaxPreviewCells cells and bits, with Kiln's
//    allocator in its two allocator words. The game's compare then passes, and its destructor frees both through that allocator.
//  - worldtables/PreviewRotate, after the rotation zeroed its stack array's allocator word: when the object holds more cells than
//    the inline room, that word gets Kiln's allocator (tagged: it may allocate), so the game's own grow allocates there and its
//    epilogue frees there, where it would otherwise stop the game for a missing allocator.
// Anything else (an object already grown, a fill the game's own room holds, a word that isn't what a fresh object has) is left
// as the game has it. The hooks go in only on a client, and only when a shape of this start needs them (worldtables.cpp).
#include "preview.h"

#include <windows.h>
#include <malloc.h>

#include <atomic>
#include <cstring>

#include "game_functions/worldtables.g.h"
#include "services/kiln_caps.h"
#include "services/kiln_hooks.h"

namespace kwt::preview {
namespace {

namespace gf = kiln::gate::functions;

Layout g_l;
std::atomic<bool> g_active{false};
std::atomic<uint64_t> g_grown{0};
uintptr_t g_size_site = 0, g_rotate_site = 0;

// Kiln's allocator, in the game's allocator interface: an object whose first word is its function table. The game calls the
// alloc slot as (this, bytes, alignment, ...) and the free slot as (this, pointer, ...); the slot offsets are the build's.
void* alloc_fn(void*, size_t bytes, size_t align, uint64_t) {
    if (align < 16 || (align & (align - 1))) align = 16;
    return _aligned_malloc(bytes ? bytes : 1, align);
}
void free_fn(void*, void* p, uint64_t) { _aligned_free(p); }
void* none_fn(void*) { return nullptr; }
void* g_table[32];
struct alignas(16) Allocator {
    void** table;
} g_alloc{g_table};

uintptr_t tagged() { return reinterpret_cast<uintptr_t>(&g_alloc) | static_cast<uintptr_t>(g_l.tag); }

template <class T>
T get(uintptr_t at) {
    T v;
    std::memcpy(&v, reinterpret_cast<const void*>(at), sizeof v);
    return v;
}
template <class T>
void put(uintptr_t at, T v) {
    std::memcpy(reinterpret_cast<void*>(at), &v, sizeof v);
}

// The object as the pool's constructor leaves it: inline cells and bits, no allocator, nothing in it yet.
bool fresh(uintptr_t o) {
    return get<uintptr_t>(o + g_l.data) == o + static_cast<uintptr_t>(g_l.inline_data) && get<uint64_t>(o + g_l.count) == 0 &&
           get<uint64_t>(o + g_l.capacity) == static_cast<uint64_t>(g_l.inline_cap) && get<uintptr_t>(o + g_l.allocator) == 0 &&
           get<uintptr_t>(o + g_l.bits) == o + static_cast<uintptr_t>(g_l.bits_inline) &&
           get<uint64_t>(o + g_l.bits_capacity) == static_cast<uint64_t>(g_l.bits_inline_cap) && get<uintptr_t>(o + g_l.bits_allocator) == 0;
}

bool guarded_fresh(uintptr_t o) {
    __try {
        return fresh(o);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool guarded_give(uintptr_t o, void* data, void* bits, uint64_t cells) {
    __try {
        put<uintptr_t>(o + g_l.data, reinterpret_cast<uintptr_t>(data));
        put<uint64_t>(o + g_l.capacity, cells);
        put<uintptr_t>(o + g_l.allocator, tagged());
        put<uintptr_t>(o + g_l.bits, reinterpret_cast<uintptr_t>(bits));
        put<uint64_t>(o + g_l.bits_capacity, cells);
        put<uintptr_t>(o + g_l.bits_allocator, reinterpret_cast<uintptr_t>(&g_alloc));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// imul eax, r15d; cmp rax, [rcx + capacity]: eax holds X * Y, r15d Z, rcx the object.
void on_size_check(const gf::worldtables::previewFill::tap_sizeCheck::Event& ev) {
    if (!g_active.load(std::memory_order_acquire)) return;
    const uint64_t cells = static_cast<uint32_t>(ev.xyCells * ev.zCells);
    const Room room = room_for(g_l, cells);
    const uintptr_t obj = reinterpret_cast<uintptr_t>(ev.previewObj);
    if (!room.cells || !obj || !guarded_fresh(obj)) return;
    void* data = _aligned_malloc(room.data_bytes, 16);
    void* bits = _aligned_malloc(room.bits_bytes, 16);
    if (!data || !bits) {
        _aligned_free(data);
        _aligned_free(bits);
        return;
    }
    std::memset(data, 0, room.data_bytes);
    std::memset(bits, 0, room.bits_bytes);
    if (!guarded_give(obj, data, bits, room.cells)) return;  // nothing of the object was readable a moment ago: left, not freed
    g_grown.fetch_add(1, std::memory_order_relaxed);
}

bool guarded_rotate(uintptr_t slot) {
    __try {
        if (get<uintptr_t>(slot) != 0) return false;
        put<uintptr_t>(slot, tagged());
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// After mov qword [rsp + rotate.allocator], 0: rdi holds the object's cell count.
void on_rotate(const gf::worldtables::previewRotate::tap_rotateAllocator::Event& ev) {
    if (!g_active.load(std::memory_order_acquire)) return;
    if (ev.cellCount <= static_cast<uint64_t>(g_l.inline_cap) || ev.cellCount > kMaxPreviewCells) return;
    guarded_rotate(reinterpret_cast<uintptr_t>(ev.stackPtr) + static_cast<uintptr_t>(g_l.rotate_allocator));
}

KilnStr str(const char* s) { return {s, std::strlen(s)}; }

bool original(const KilnHooksApi* h, uintptr_t at, size_t n) {
    uint32_t state = KILN_CODE_UNKNOWN;
    uint64_t generation = 0;
    return h && h->code_state(at, n, &state, &generation) == KILN_OK && state == KILN_CODE_ORIGINAL;
}

// Code the hooks may cover past their sites (a 14-byte detour and the instruction it ends in).
constexpr size_t kSiteSpan = 20;

}  // namespace

Probe probe(const KilnApi* api) {
    Probe p;
    if (api->side() != KILN_SIDE_CLIENT) return p.reason = KILN_CAP_REASON_WRONG_SIDE, p.text = "a dedicated server draws no shape previews", p;
    const auto* caps = static_cast<const KilnCapsApi*>(api->service(str(KILN_CAPS_SERVICE), KILN_CAPS_VERSION));
    if (!caps || caps->header.size < offsetof(KilnCapsApi, report) + sizeof(caps->report) || !caps->find)
        return p.reason = KILN_CAP_REASON_SERVICE_MISSING, p.text = "kiln.caps is missing", p;
    for (const char* name : {"kiln.hooks", "hooks.read_original", "hooks.code_state", "worldtables.preview_layout"}) {
        KilnCapRow row{};
        row.size = sizeof row;
        if (caps->find(str(name), &row) != KILN_OK) return p.reason = KILN_CAP_REASON_SERVICE_MISSING, p.text = std::string("no capability ") + name, p;
        if (row.state != KILN_CAP_AVAILABLE) {
            p.reason = row.reason;
            p.text = std::string(name) + " is unavailable";
            if (row.text.ptr && row.text.len) p.text += ": " + std::string(row.text.ptr, row.text.len);
            return p;
        }
    }
    const KilnGateFunctionsApi* gf_api = gf::bound() ? gf::bound() : gf::bind_from(api);
    Layout l;
    const auto cst = [&](const char* name, int64_t& v) { return api->constant(str(name), &v) == KILN_OK; };
    const uintptr_t size_site = gf::worldtables::previewFill::tap_sizeCheck::address(gf_api);
    const uintptr_t rotate_site = gf::worldtables::previewRotate::tap_rotateAllocator::address(gf_api);
    if (!api->feature(str("worldtables.preview_layout")) || !size_site || !rotate_site || !cst("worldtables/preview.data", l.data) ||
        !cst("worldtables/preview.count", l.count) || !cst("worldtables/preview.capacity", l.capacity) || !cst("worldtables/preview.allocator", l.allocator) ||
        !cst("worldtables/preview.inline", l.inline_data) || !cst("worldtables/preview.inline_cap", l.inline_cap) ||
        !cst("worldtables/preview.inline_bytes", l.inline_bytes) || !cst("worldtables/preview.bits", l.bits) ||
        !cst("worldtables/preview.bits_capacity", l.bits_capacity) || !cst("worldtables/preview.bits_allocator", l.bits_allocator) ||
        !cst("worldtables/preview.bits_inline", l.bits_inline) || !cst("worldtables/preview.bits_inline_cap", l.bits_inline_cap) ||
        !cst("worldtables/rotate.allocator", l.rotate_allocator) || !cst("worldtables/alloc.alloc", l.alloc_slot) ||
        !cst("worldtables/alloc.free", l.free_slot) || !cst("worldtables/alloc.tag", l.tag))
        return p.reason = KILN_CAP_REASON_SYMBOL_MISSING, p.text = "the shape preview's code or layout was not found on this game build", p;
    if (std::string why = check(l); !why.empty()) return p.reason = KILN_CAP_REASON_SYMBOL_MISSING, p.text = why + " on this game build", p;
    const auto* h = static_cast<const KilnHooksApi*>(api->service(str(KILN_HOOKS_SERVICE), KILN_HOOKS_VERSION));
    if (!h || h->header.size < offsetof(KilnHooksApi, code_state) + sizeof(h->code_state) || !h->code_state)
        return p.reason = KILN_CAP_REASON_SERVICE_OLDER, p.text = "kiln.hooks has no code_state", p;
    if (!g_active.load() && (!original(h, size_site, kSiteSpan) || !original(h, rotate_site, kSiteSpan)))
        return p.reason = KILN_CAP_REASON_FAULTED, p.text = "the shape preview's code is not the game's own (another module changed it)", p;
    g_l = l;
    g_size_site = size_site, g_rotate_site = rotate_site;
    p.ready = true;
    p.game_cells = static_cast<uint64_t>(l.inline_cap);
    p.text = "the client draws a shape's ghost of up to " + std::to_string(kMaxPreviewCells) + " cells (the game's own room: " + std::to_string(l.inline_cap) + ")";
    return p;
}

bool arm(const KilnApi* api, KilnOwner owner, std::string* why) {
    if (g_active.load()) return true;
    if (!g_size_site || !g_rotate_site || !check(g_l).empty()) return *why = "the shape preview was not probed", false;
    const KilnGateFunctionsApi* gf_api = gf::bound() ? gf::bound() : gf::bind_from(api);
    if (!gf_api) return *why = "kiln.gate.functions is unavailable", false;
    for (void*& f : g_table) f = reinterpret_cast<void*>(&none_fn);
    g_table[g_l.alloc_slot / 8] = reinterpret_cast<void*>(&alloc_fn);
    g_table[g_l.free_slot / 8] = reinterpret_cast<void*>(&free_fn);
    gf::Subscription rotate_sub = gf::worldtables::previewRotate::tap_rotateAllocator::observe(
        gf_api, owner, &on_rotate, 0, KILN_GF_SUB_CHECKED, "worldtables/PreviewRotate");
    if (!rotate_sub)
        return *why = "the rotation hook: refused (" + std::to_string(static_cast<int>(rotate_sub.status())) + ")", false;
    gf::Subscription size_sub = gf::worldtables::previewFill::tap_sizeCheck::observe(
        gf_api, owner, &on_size_check, 0, KILN_GF_SUB_CHECKED, "worldtables/PreviewSizeCheck");
    if (!size_sub) {
        rotate_sub.reset();
        return *why = "the size-check hook: refused (" + std::to_string(static_cast<int>(size_sub.status())) + ")", false;
    }
    (void)rotate_sub.detach();
    (void)size_sub.detach();
    g_active.store(true, std::memory_order_release);
    return true;
}

bool armed() { return g_active.load(std::memory_order_acquire); }
uint64_t grown() { return g_grown.load(std::memory_order_relaxed); }

}  // namespace kwt::preview
