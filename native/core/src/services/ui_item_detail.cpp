// SPDX-License-Identifier: MIT
// gate: binder localUi (the game's own UI memory kiln.ui.values and its siblings read and draw into on this client:
// the client-owned kind localUi, schema/registry/localUi.json (mods' providers recorded with their owner, nothing of
// it reaches another player); DESIGN 8.1 G15)
// #120. The only game pointers are borrowed inside the existing ItemDetail TLS scope.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>
#include "game_functions/ui.g.h"
#include "ui_values_internal.h"

namespace kiln::uivalues {
struct ItemDetailCapture {
    KilnUiItemDetailSnapshot meta{};
    std::vector<KilnUiItemDetailLine> lines;
    size_t bytes = 0;
    bool rejected = false;
};
namespace itemdetail {
constexpr const char* row = "ui.item_detail";
std::mutex mu, install_mu;
std::deque<std::shared_ptr<const ItemDetailCapture>> cache;
std::atomic<bool> on{false};
int installed = 0;
thread_local bool has_value = false;
thread_local DetailCopy* value_owner = nullptr;
thread_local float stat_value = 0;

struct StatFrame {
    bool old_has = false;
    DetailCopy* old_owner = nullptr;
    float old_value = 0;
    DetailCopy* cur = nullptr;
    float value = 0;
    size_t before_lines = 0;
};
constexpr size_t kStatStackMax = 16;
thread_local StatFrame t_stat_stack[kStatStackMax]{};
thread_local size_t t_stat_depth = 0;
thread_local uint32_t t_stat_overflow = 0;

struct ItemDetailGfSubs {
    gf::Subscription text_body;
};
ItemDetailGfSubs& item_detail_gf_subs() {
    static auto* s = new ItemDetailGfSubs();
    return *s;
}

// ui/NativeTextLineBody: NativeTextLine(object, text, style, mode)'s first instruction after its prologue (entry + 0x1c),
// where rbx holds the text. A mid hook there, not a detour on the entry: Building Tools (0.34.0) finds the function by its
// first 28 bytes once, 4 s after it loads, and its menu stays off when they are not the game's (since 0.2.0-dev.31.13).
void capture_line(const text::GameText* text) {
    if (auto* c = current_detail(); c && c->capture && !c->suppress_capture) {
        text::GameText t{};
        if (!env().read(&t, reinterpret_cast<uintptr_t>(text), sizeof t) || t.n > KILN_UI_ITEM_DETAIL_TEXT_BYTES) {
            c->capture->rejected = true;
        } else if (t.n) {
            char bytes[KILN_UI_ITEM_DETAIL_TEXT_BYTES];
            if (env().read(bytes, reinterpret_cast<uintptr_t>(t.p), static_cast<size_t>(t.n)))
                item_detail_text(*c, bytes, static_cast<size_t>(t.n), has_value && value_owner == c, stat_value);
            else c->capture->rejected = true;
            if (value_owner == c) has_value = false; // a nested panel cannot consume its caller's metadata
        }
    }
}
void KILN_CALL text_mid(KilnRegisters* r, void*) { capture_line(reinterpret_cast<const text::GameText*>(r->rbx)); }

bool install() {
    std::lock_guard lk(install_mu);
    if (installed) return installed > 0;
    uintptr_t fn = 0, at = 0;
    const bool ready = env().layout_supported && env().layout_supported() && sig_symbol("ui/NativeTextLine", &fn) &&
        sig_symbol("ui/NativeTextLineBody", &at) && at > fn && at - fn < 0x40 && detail_hook_install() &&
        item_detail_stats_install();
    bool hooked = false;
    if (ready) {
        if (const KilnGateFunctionsApi* api = gf_api()) {
            auto sub = gf::ui::nativeTextLine::tap_body::observe(
                api, 0, [](const gf::ui::nativeTextLine::tap_body::Event& ev) {
                    capture_line(reinterpret_cast<const text::GameText*>(ev.textView));
                },
                0, 0, "ui.item_detail/NativeTextLine");
            if (sub) {
                item_detail_gf_subs().text_body = std::move(sub);
                hooked = true;
            }
        } else if (env().hook_mid && env().hook_mid(at, "ui.item_detail/NativeTextLine", &text_mid) == KILN_OK) {
            hooked = true;
        }
    }
    if (!hooked) {
        installed = -1;
        if (env().row_off) env().row_off(row, "item detail capture hooks could not be installed");
        return false;
    }
    installed = 1;
    on.store(true, std::memory_order_release);
    return true;
}
}

bool item_detail_on() { return itemdetail::on.load(std::memory_order_acquire); }

void item_detail_begin(DetailCopy& c) {
    c.capture.reset();
    if (!item_detail_on() || !c.ok || !env().row_available || !env().row_available(itemdetail::row)) return;
    ClientNow now{};
    if (!env().client || !env().client(&now) || !now.session || !now.local_player) {
        std::lock_guard lk(itemdetail::mu);
        itemdetail::cache.clear();
        return;
    }
    ViewLayout layout;
    if (!load_view_layout(&layout)) return;
    KilnUiItemView v{}; v.size = sizeof v;
    fill_view(c.raw, layout, KUI_DETAIL_COPY, &v);
    if (!v.item) return;
    c.capture = std::make_shared<ItemDetailCapture>();
    auto& m = c.capture->meta;
    m.size = sizeof m; m.item = v.item; m.entity = v.client_entity; m.level = v.level; m.rarity = v.rarity;
    m.session = now.session; m.capture_ms = env().tick_ms ? env().tick_ms() : 0;
    KilnUiScreen screen{};
    if (env().screen && env().screen(&screen)) m.frame = screen.frame + 1;
}

void item_detail_text(DetailCopy& c, const char* text, size_t bytes, bool value, float number) {
    if (!c.capture || c.suppress_capture || c.capture->rejected) return;
    auto& s = *c.capture;
    if (!text::valid_utf8(std::string_view(text, bytes)) || bytes > KILN_UI_ITEM_DETAIL_TEXT_BYTES || s.bytes + bytes > 32768 ||
        s.lines.size() >= KILN_UI_ITEM_DETAIL_MAX_LINES || (value && !std::isfinite(number))) {
        s.rejected = true; return;
    }
    KilnUiItemDetailLine l{}; l.size = sizeof l; l.text_bytes = static_cast<uint32_t>(bytes);
    if (bytes) std::memcpy(l.text, text, bytes);
    if (value) { l.flags = KILN_UI_ITEM_DETAIL_VALUE; l.value = number; }
    s.bytes += bytes; s.lines.push_back(l);
}

// The stat label is opaque. Capture its *constructed text*, never reinterpret it as a GameText.
void item_detail_stat_begin(DetailCopy& c, float value) {
    if (itemdetail::t_stat_depth >= itemdetail::kStatStackMax) {
        ++itemdetail::t_stat_overflow;
        return;
    }
    auto& sf = itemdetail::t_stat_stack[itemdetail::t_stat_depth++];
    sf.old_has = itemdetail::has_value;
    sf.old_owner = itemdetail::value_owner;
    sf.old_value = itemdetail::stat_value;
    sf.cur = &c;
    sf.value = value;
    sf.before_lines = c.capture ? c.capture->lines.size() : 0;
    itemdetail::has_value = true;
    itemdetail::value_owner = &c;
    itemdetail::stat_value = value;
}

void item_detail_stat_end(DetailCopy& c) {
    if (itemdetail::t_stat_overflow > 0) {
        --itemdetail::t_stat_overflow;
        return;
    }
    if (itemdetail::t_stat_depth == 0) return;
    const auto sf = itemdetail::t_stat_stack[--itemdetail::t_stat_depth];
    if (sf.cur == &c && c.capture && c.capture->lines.size() == sf.before_lines)
        item_detail_text(c, "", 0, true, sf.value);
    itemdetail::has_value = sf.old_has;
    itemdetail::value_owner = sf.old_owner;
    itemdetail::stat_value = sf.old_value;
}

void item_detail_stat(DetailCopy& c, float value, void (*draw)(const void*, float), const void* label) {
    item_detail_stat_begin(c, value);
    draw(label, value);
    item_detail_stat_end(c);
}

void item_detail_end(DetailCopy& c) {
    if (!c.capture) return;
    ClientNow now{};
    const bool active = env().client && env().client(&now) && now.session && now.local_player;
    std::lock_guard lk(itemdetail::mu);
    auto& cache = itemdetail::cache;
    if (!active) { cache.clear(); return; }
    if (now.session != c.capture->meta.session) {
        std::erase_if(cache, [&](const auto& s) { return s->meta.session != now.session; });
        return;
    }
    const auto& m = c.capture->meta;
    std::erase_if(cache, [&](const auto& s) {
        return s->meta.session != m.session || (m.entity ? s->meta.entity == m.entity :
            (!s->meta.entity && s->meta.item == m.item && s->meta.level == m.level && s->meta.rarity == m.rarity));
    });
    if (c.capture->rejected || c.capture->lines.empty()) {
        // Keep a bounded negative entry: a failed refresh must not expose an older panel of this variant.
        c.capture->meta.reserved = KILN_UI_ITEM_DETAIL_REJECTED;
        std::vector<KilnUiItemDetailLine>().swap(c.capture->lines);
    } else {
        c.capture->meta.ok = 1;
        c.capture->meta.count = static_cast<uint32_t>(c.capture->lines.size());
    }
    cache.push_front(std::move(c.capture));
    if (cache.size() > 64) cache.pop_back();
}

KilnResult KILN_CALL item_detail_copy(KilnOwner owner, const KilnUiItemDetailQuery* q,
    KilnUiItemDetailSnapshot* out, KilnUiItemDetailLine* lines, uint32_t capacity) {
    if (!owner || !q || q->size < sizeof *q || (!q->entity && !q->item) || !out || out->size < sizeof *out ||
        (capacity && !lines)) return KILN_ERR_INVALID_ARGUMENT;
    *out = {}; out->size = sizeof *out;
    if (!env().client_side || !env().client_side() || !env().row_available || !env().row_available(itemdetail::row))
        return KILN_ERR_UNAVAILABLE;
    if (!env().owner_alive(owner)) return KILN_ERR_REVOKED;
    try {
        if (!itemdetail::install()) return KILN_ERR_UNAVAILABLE;
        ClientNow now{};
        const bool active = env().client && env().client(&now) && now.session && now.local_player;
        std::lock_guard lk(itemdetail::mu);
        if (!active) {
            itemdetail::cache.clear();
            out->reserved = KILN_UI_ITEM_DETAIL_NO_SESSION;
            return KILN_OK;
        }
        std::erase_if(itemdetail::cache, [&](const auto& s) { return s->meta.session != now.session; });
        for (const auto& s : itemdetail::cache) {
            const auto& m = s->meta;
            if ((q->entity && q->entity != m.entity) || (q->item && q->item != m.item) ||
                (q->level != UINT32_MAX && q->level != m.level) || (q->rarity != UINT32_MAX && q->rarity != m.rarity)) continue;
            *out = m;
            if (!m.ok) return KILN_OK;
            if (capacity < m.count) { out->ok = 0; return KILN_ERR_BUFFER_TOO_SMALL; }
            std::copy(s->lines.begin(), s->lines.end(), lines);
            return KILN_OK;
        }
        return KILN_OK;
    } catch (...) { return KILN_ERR_INTERNAL; }
}

const KilnUiItemDetailApi* item_detail_table() {
    static const KilnUiItemDetailApi t{{sizeof(KilnUiItemDetailApi), KILN_UI_ITEM_DETAIL_VERSION}, &item_detail_copy};
    return &t;
}
void item_detail_reset_for_tests() {
    itemdetail::item_detail_gf_subs().text_body.reset();
    itemdetail::t_stat_depth = 0;
    itemdetail::t_stat_overflow = 0;
    itemdetail::has_value = false;
    itemdetail::value_owner = nullptr;
    itemdetail::stat_value = 0;
    std::lock_guard lk(itemdetail::mu);
    itemdetail::cache.clear(); itemdetail::installed = 0; itemdetail::on = false;
}
} // namespace kiln::uivalues
