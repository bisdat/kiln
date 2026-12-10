// SPDX-License-Identifier: MIT
// gate: binder localUi (the game's own UI kiln.ui.confirm hooks and draws into on this client: a mod's question in the
// game's confirmation dialog, drawn inside the game's UI frame beside kiln.ui.values and its siblings: the client-owned
// kind localUi, schema/registry/localUi.json; a question is kept with its owner and nothing of it reaches another
// player; DESIGN 8.1 G15)
// kiln.ui.confirm v1 (abi/services/kiln_ui_confirm.h, since 0.2.0-dev.32.2; EMBER #14c step 2): a mod's yes/no question
// in the game's own two-button confirmation dialog. Evidence: sigdb/symbols/client.d/ui-confirm.json (clients 26430625 and
// 27054636, static analysis; native/services/ui/tests/ui_confirm_sigdb_test.py) and the research answer r14cd part c.
//
//   raw  ui/ConfirmRenderer     the renderer's entry (0xb8e960): bool(answer*, title, body, yes, no), four borrowed
//                               24-byte game texts; true = still open, false = finished with *answer (1: the first
//                               button, 0: the second, the game's back or close). Immediate mode: the caller draws it
//                               every UI frame until it answers. Kiln's detour only counts the game's own calls (Kiln's
//                               own call carries a thread flag) and calls on.
//   mid  ui/ConfirmFrameInsert  GameUiFrame+0x69b (0xbd162b): every UI piece of the frame is built, the outer layout
//                               scope still open and UiApp still holds the frame context. Kiln draws its one question
//                               here by calling the renderer's entry (other modules' hooks of it see the call). The
//                               hook reads no register and changes none.
//   tick kiln.ui's UI tick      after the game's UI frame returned: every end of a question is delivered here, once,
//                               never inside the game's drawing.
//
// One question at a time (the game's window "destructive" is one window), first come first drawn, at most 64 waiting
// process-wide. The game's own confirmation counts per frame (from one insertion point to the next): when it drew one
// in this frame or the one before, Kiln's question is not drawn that frame (it stays pending). The texts are kiln.ui.values'
// process-lifetime text store's (the game may keep their bytes): never a caller's buffer.
//
// Fail safe: a server, a client build without a verified build record (the record says its definitions were checked on
// that exe; its holds keep ui.confirm off where the dialog's contract is not; the sigdb qualification of ui.confirm lists
// the builds checked), a feature or symbol that did not resolve, or a refused hook leave the dialog off (status says why, the
// row ui.confirm is reported off, request answers UNAVAILABLE). A fault inside the game's renderer turns it off for the
// session: every question ends FAILED, the game's frame goes on, the renderer is never called by Kiln again.
#include <algorithm>
#include <atomic>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "game_functions/ui.g.h"
#include "ui_values_internal.h"

namespace kiln::uivalues {
namespace confirm {

constexpr const char* kRow = "ui.confirm";
// The dialog's contract (arguments, answers, the insertion point) is checked per client build (ui_confirm_sigdb_test.py:
// 26430625 and 27054636); a build qualifies by its verified build record (env().build_verified), whose holds keep
// ui.confirm off where the contract is not checked. Matching signatures alone (policy any on a build without one) never
// qualify a build. Until 0.2.0-dev.32.6 this was client 26430625's sha256 alone.
constexpr const char* kUnqualified =
    "the game's confirmation dialog is checked only on game builds with a verified build record; this game build has none";
constexpr const char* kRendererLabel = "ui.confirm/ConfirmRenderer";
constexpr const char* kInsertLabel = "ui.confirm/GameUiFrameInsert";

using RendererFn = bool (*)(uint8_t* answer, const text::GameText* title, const text::GameText* body,
                            const text::GameText* yes, const text::GameText* no);

struct Question {
    uint64_t id = 0;
    KilnOwner owner = 0;
    KilnUiConfirmDoneFn done = nullptr;
    void* user = nullptr;
    text::GameText texts[4]{};  // title, body, yes, no: the text store's permanent bytes
    bool shown = false;         // drawn at least once
};
struct Ended {
    KilnOwner owner = 0;
    KilnUiConfirmDoneFn done = nullptr;
    void* user = nullptr;
    KilnUiConfirmResult result{};
};
struct State {
    std::mutex mu;  // everything below; never held while the game's renderer or a done callback runs
    std::deque<Question> waiting;
    bool has_active = false;  // the question at the head: drawn each frame (unless deferred) until it ends
    Question active;
    std::vector<Ended> ended;  // delivered at the next UI tick
    uint64_t next_id = 0;
    int ready = 0;  // 0: not decided (or only "not yet"), 1: on, -1: off for the session (reason)
    std::string reason;
};
State* g = new State;  // never destroyed: the UI thread may draw while the process ends

std::mutex g_install_mu;  // the hooks go in once
bool g_tick = false;      // subscribed to kiln.ui's UI tick (g_install_mu)
bool g_install_requested = false;  // first use schedules installation on that post-frame UI tick (g_install_mu)
std::atomic<bool> g_on{false};
uintptr_t g_renderer = 0, g_insert = 0, g_ui_app = 0;  // written before g_on's release
RendererFn g_next = nullptr;             // the renderer after Kiln's entry detour (kiln.hooks' continuation)
// The game's own calls of the renderer since the last insertion point (UI thread; atomic for the hook's sake), and
// whether the frame before had one.
std::atomic<uint32_t> g_vanilla{0};
bool g_vanilla_before = false;
thread_local bool t_kiln_call = false;  // Kiln's own call of the renderer is running on this thread

struct ConfirmGfSubs {
    gf::Subscription renderer_before;
    gf::Subscription insert;
};
ConfirmGfSubs& confirm_gf_subs() {
    static auto* s = new ConfirmGfSubs;  // never destroyed: UI thread may draw at process exit
    return *s;
}

void copy_reason(char (&out)[KILN_UI_CONFIRM_REASON], std::string_view why) {
    size_t n = std::min(why.size(), sizeof out - 1);
    while (n > 0 && n < why.size() && (static_cast<unsigned char>(why[n]) & 0xC0) == 0x80) --n;  // a whole character
    if (n) std::memcpy(out, why.data(), n);
    out[n] = 0;
}

// The end of `q`, delivered at the next UI tick (lock held).
void end_locked(const Question& q, uint32_t status, std::string_view why) {
    Ended e;
    e.owner = q.owner;
    e.done = q.done;
    e.user = q.user;
    e.result.size = sizeof e.result;
    e.result.status = status;
    e.result.id = q.id;
    copy_reason(e.result.reason, why);
    g->ended.push_back(e);
}

// Off for the session (lock not held): every question ends with `status` and `why`; kiln.log and the row say so once.
void off(uint32_t status, const std::string& why) {
    bool first = false;
    {
        std::lock_guard lk(g->mu);
        // Publish drawing-off together with the permanent refusal. Otherwise ensure() can see ready == 1 with
        // g_on == false and start reinstalling while this fault is still waiting for the state lock.
        g_on.store(false, std::memory_order_release);
        first = g->ready >= 0;
        g->ready = -1;
        g->reason = why;
        if (g->has_active) end_locked(g->active, status, why);
        g->has_active = false;
        for (const Question& q : g->waiting) end_locked(q, status, why);
        g->waiting.clear();
    }
    if (!first) return;
    logf(KILN_LOG_ERROR, "ui.confirm: the game's confirmation dialog for mods is off for this session: %s", why.c_str());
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
    logf(KILN_LOG_WARN, "ui.confirm: the game's confirmation dialog is not available to mods: %s", why.c_str());
    if (row && env().row_off) env().row_off(kRow, why.c_str());
    return false;
}

// ---- the game's UI thread ----

bool hk_renderer(uint8_t* answer, const text::GameText* title, const text::GameText* body, const text::GameText* yes,
                 const text::GameText* no) {
    if (!t_kiln_call) g_vanilla.fetch_add(1, std::memory_order_relaxed);
    return g_next(answer, title, body, yes, no);
}

void on_insert_body() {
    if (t_kiln_call) return;  // a nested UI frame inside our renderer must not draw the fixed window twice
    const uint32_t vanilla = g_vanilla.exchange(0, std::memory_order_acq_rel);
    const bool defer = vanilla != 0 || g_vanilla_before;
    g_vanilla_before = vanilla != 0;
    if (!g_on.load(std::memory_order_acquire)) return;
    {
        std::lock_guard lk(g->mu);
        if (!g->has_active && g->waiting.empty()) return;
    }
    uintptr_t app = 0;
    if (!game_read(g_ui_app, &app) || !app) return;  // no UI frame context: nothing is drawn this frame
    Question q;
    {
        std::lock_guard lk(g->mu);
        if (!g->has_active) {
            if (g->waiting.empty()) return;
            g->active = g->waiting.front();
            g->waiting.pop_front();
            g->has_active = true;
        }
        if (defer) return;  // the game's own confirmation this frame or the last: Kiln's stays pending
        g->active.shown = true;
        q = g->active;
    }
    uint8_t answer = 0;
    bool keep = true;
    bool ok = false;
    try {
        struct OwnCall {
            bool before = t_kiln_call;
            OwnCall() { t_kiln_call = true; }
            ~OwnCall() { t_kiln_call = before; }
        } own_call;
        ok = env().call_confirm &&
             env().call_confirm(g_renderer, &answer, &q.texts[0], &q.texts[1], &q.texts[2], &q.texts[3], &keep);
    } catch (...) {
        // The production adapter catches SEH. Also contain C++ exceptions from a renderer wrapper, restoring the flag
        // before disabling the feature and returning to the game's frame.
    }
    if (!ok) {
        off(KILN_UI_CONFIRM_FAILED, "the game's confirmation dialog faulted inside Kiln's call");
        return;
    }
    if (keep) return;
    std::lock_guard lk(g->mu);
    if (!g->has_active || g->active.id != q.id) return;  // cancelled or its owner revoked while it was drawn
    end_locked(g->active, answer == 1 ? KILN_UI_CONFIRM_YES : KILN_UI_CONFIRM_NO, "");
    g->has_active = false;
}

void KILN_CALL on_insert(KilnRegisters*, void*) { on_insert_body(); }

void install_on_tick();

// kiln.ui's UI tick, after the game's UI frame: installation and the ends of questions, outside the game's drawing.
void on_tick(uint64_t, void*) {
    install_on_tick();
    std::vector<Ended> out;
    {
        std::lock_guard lk(g->mu);
        if (g->ended.empty()) return;
        out.swap(g->ended);
    }
    for (const Ended& e : out) {
        if (env().owner_alive && !env().owner_alive(e.owner)) continue;  // revoked since: no call
        if (env().call_confirm_done && env().call_confirm_done(e.done, &e.result, e.user)) continue;
        const std::string mod = env().owner_name ? env().owner_name(e.owner) : std::string("?");
        logf(KILN_LOG_WARN, "ui.confirm: the done callback of %s faulted (question %llu, status %u)", mod.c_str(),
             static_cast<unsigned long long>(e.result.id), e.result.status);
    }
}

// ---- the hooks, once, on a post-frame UI tick ----

// True when requests can queue (hooks installed or scheduled); else *why says why not. Any thread: no patching here.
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
    if (!env().build_verified || !env().build_verified()) return *why = kUnqualified, refuse(*why, true);
    // kiln.caps' row (the client gate may hold it): not a verdict for the session
    if (!env().row_available || !env().row_available(kRow))
        return *why = "kiln.caps shows ui.confirm unavailable (its sigdb feature, or the client gate holds it)", false;
    if (!env().feature_open || !env().feature_open(kRow))
        return *why = "the sigdb feature ui.confirm did not resolve on this game build", refuse(*why, true);
    uintptr_t renderer = 0, insert = 0, app = 0;
    for (const auto& [name, out] : {std::pair<const char*, uintptr_t*>{"ui/ConfirmRenderer", &renderer},
                                    {"ui/ConfirmFrameInsert", &insert}, {"ui/ConfirmUiApp", &app}})
        if (!sig_symbol(name, out)) return *why = std::string(name) + " did not resolve", refuse(*why, true);
    // kiln-ui.dll publishes kiln.ui after the core started: not there yet is no verdict
    if (!g_tick) {
        if (!env().subscribe_ui_tick || !env().subscribe_ui_tick(&on_tick, nullptr))
            return *why = "kiln.ui's UI tick is not there (yet): the game's UI integration is off or not started", false;
        g_tick = true;
    }
    g_renderer = renderer;
    g_insert = insert;
    g_ui_app = app;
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
    // First hooks must be installed on a tick/load thread (kiln_hooks.h). In particular, a 14-byte insertion jump
    // overwrites an EndScope call: the engine can relocate a RIP in the patch, not a callee's stacked return address.
    // Here GameUiFrame has returned, so no UI call can still return into those overwritten bytes.
    // The engine writes the continuation before publishing the detour; give it the handler's actual storage.
    try {
        const KilnGateFunctionsApi* api = gf_api();
        gf::Subscription r_sub;
        if (gf_use_or_prod(api, api && gf::ui::confirmRenderer::is_resolved(api))) {
            r_sub = gf::ui::confirmRenderer::before(
                api, 0,
                [](const gf::ui::confirmRenderer::BeforeEvent&) {
                    if (!t_kiln_call) g_vanilla.fetch_add(1, std::memory_order_relaxed);
                },
                0, 0, kRendererLabel);
            if (!r_sub) {
                off(KILN_UI_CONFIRM_UNAVAILABLE, "kiln.gate.functions refused the hook on the game's confirmation renderer (kiln.log says why)");
                return;
            }
        } else {
            if (!env().hook_raw ||
                env().hook_raw(g_renderer, kRendererLabel, 0, reinterpret_cast<void*>(&hk_renderer),
                               reinterpret_cast<void**>(&g_next)) != KILN_OK || !g_next) {
                off(KILN_UI_CONFIRM_UNAVAILABLE, "kiln.hooks refused the hook on the game's confirmation renderer (kiln.log says why)");
                return;
            }
        }
        // The counting hook is in (and harmless) before anything draws. Set g_vanilla_before before the insert hook
        // goes live so the just-ended frame's vanilla calls yield the first observed frame.
        g_vanilla_before = true;
        if (api) {
            auto i_sub = gf::ui::gameUiFrame::tap_confirmInsert::observe(
                api, 0, [](const gf::ui::gameUiFrame::tap_confirmInsert::Event&) { on_insert_body(); },
                0, 0, kInsertLabel);
            if (!i_sub) {
                r_sub.reset();
                off(KILN_UI_CONFIRM_UNAVAILABLE, "kiln.gate.functions refused the hook inside the game's UI frame (kiln.log says why)");
                return;
            }
            auto& subs = confirm_gf_subs();
            subs.renderer_before = std::move(r_sub);
            subs.insert = std::move(i_sub);
        } else {
            if (!env().hook_mid || env().hook_mid(g_insert, kInsertLabel, &on_insert) != KILN_OK) {
                off(KILN_UI_CONFIRM_UNAVAILABLE, "kiln.hooks refused the hook inside the game's UI frame (kiln.log says why)");
                return;
            }
        }
    } catch (...) {
        off(KILN_UI_CONFIRM_UNAVAILABLE, "installing the game's confirmation hooks threw an exception");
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
        auto& subs = confirm_gf_subs();
        subs.insert.reset();
        subs.renderer_before.reset();
        return;
    }
    logf(KILN_LOG_INFO, "ui.confirm: kiln-core hooks the game's confirmation renderer (its entry: counts the game's own "
                        "questions) and its UI frame (draws a mod's question, one at a time)");
}

// ---- the table ----

KilnResult KILN_CALL status(KilnUiConfirmStatus* out) {
    if (!out || out->size < sizeof(KilnUiConfirmStatus)) return KILN_ERR_INVALID_ARGUMENT;
    try {
        std::string why;
        const bool on = ensure(&why);
        std::lock_guard lk(g->mu);
        out->available = on && g->ready >= 0 ? 1 : 0;  // a queued installation accepts requests too
        out->waiting = static_cast<uint32_t>(g->waiting.size());
        out->showing = g->has_active && g->active.shown ? 1 : 0;
        copy_reason(out->reason, out->available ? std::string_view() : std::string_view(why.empty() ? g->reason : why));
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

bool text_ok(KilnStr t, bool may_be_empty) {
    if (t.len == 0) return may_be_empty;
    return t.ptr && t.len <= KILN_UI_CONFIRM_TEXT && text::valid_utf8(std::string_view(t.ptr, t.len));
}

KilnResult KILN_CALL request(KilnOwner owner, KilnStr title, KilnStr body, KilnStr yes, KilnStr no,
                             KilnUiConfirmDoneFn done, void* user, uint64_t* id) {
    if (!id) return KILN_ERR_INVALID_ARGUMENT;
    *id = 0;
    if (!owner || !done || !text_ok(title, true) || !text_ok(body, true) || !text_ok(yes, false) || !text_ok(no, false))
        return KILN_ERR_INVALID_ARGUMENT;
    try {
        if (!env().client_side || !env().client_side()) return KILN_ERR_UNAVAILABLE;
        if (!env().owner_alive || !env().owner_alive(owner)) return KILN_ERR_REVOKED;
        std::string why;
        if (!ensure(&why)) return KILN_ERR_UNAVAILABLE;
        {
            std::lock_guard lk(g->mu);  // a full queue refuses before any text is charged
            if (g->waiting.size() >= KILN_UI_CONFIRM_WAITING) return KILN_ERR_BUFFER_TOO_SMALL;
        }
        const std::string mod = env().owner_name ? env().owner_name(owner) : std::string();
        Question q;
        const KilnStr in[4] = {title, body, yes, no};
        for (int i = 0; i < 4; ++i) {
            KilnUiTextId text_id = 0;
            const KilnResult rc = text::intern(mod, std::string_view(in[i].len ? in[i].ptr : "", in[i].len), &text_id);
            if (rc != KILN_OK) return rc;  // BUFFER_TOO_SMALL: the mod's text budget or rate
            if (!text::game_text(text_id, &q.texts[i])) return KILN_ERR_INTERNAL;
        }
        q.owner = owner;
        q.done = done;
        q.user = user;
        std::lock_guard lk(g->mu);
        if (g->ready < 0) return KILN_ERR_UNAVAILABLE;  // off meanwhile; a queued installation still accepts requests
        if (g->waiting.size() >= KILN_UI_CONFIRM_WAITING) return KILN_ERR_BUFFER_TOO_SMALL;
        // under the lock: an owner retired after this check has its question removed by confirm_owner_retired
        if (!env().owner_alive(owner)) return KILN_ERR_REVOKED;
        q.id = ++g->next_id;
        g->waiting.push_back(q);
        *id = q.id;
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

KilnResult KILN_CALL cancel(KilnOwner owner, uint64_t id) {
    if (!owner || !id) return KILN_ERR_INVALID_ARGUMENT;
    constexpr std::string_view kWhy = "the mod cancelled the question";
    try {
        std::lock_guard lk(g->mu);
        if (g->has_active && g->active.id == id) {
            if (g->active.owner != owner) return KILN_ERR_NOT_FOUND;
            end_locked(g->active, KILN_UI_CONFIRM_CANCELLED, kWhy);
            g->has_active = false;  // not drawn again: the game's immediate-mode window goes with the next frame
            return KILN_OK;
        }
        for (auto it = g->waiting.begin(); it != g->waiting.end(); ++it) {
            if (it->id != id) continue;
            if (it->owner != owner) return KILN_ERR_NOT_FOUND;
            end_locked(*it, KILN_UI_CONFIRM_CANCELLED, kWhy);
            g->waiting.erase(it);
            return KILN_OK;
        }
        return KILN_ERR_NOT_FOUND;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

const KilnUiConfirmApi g_api = {{sizeof(KilnUiConfirmApi), KILN_UI_CONFIRM_VERSION}, &status, &request, &cancel};

}  // namespace confirm

const KilnUiConfirmApi* confirm_table() { return &confirm::g_api; }

void confirm_boot() {
    if (!env().client_side || !env().client_side()) return;
    if (env().build_verified && env().build_verified()) return;
    confirm::refuse(confirm::kUnqualified, true);
}

void confirm_owner_retired(KilnOwner owner) {
    std::lock_guard lk(confirm::g->mu);
    auto& s = *confirm::g;
    if (s.has_active && s.active.owner == owner) s.has_active = false;
    std::erase_if(s.waiting, [owner](const confirm::Question& q) { return q.owner == owner; });
    std::erase_if(s.ended, [owner](const confirm::Ended& e) { return e.owner == owner; });
}

void confirm_reset_for_tests() {
    std::lock_guard ik(confirm::g_install_mu);
    auto& subs = confirm::confirm_gf_subs();
    subs.insert.reset();
    subs.renderer_before.reset();
    delete confirm::g;
    confirm::g = new confirm::State;
    confirm::g_tick = false;
    confirm::g_install_requested = false;
    confirm::g_on.store(false);
    confirm::g_renderer = confirm::g_insert = confirm::g_ui_app = 0;
    confirm::g_next = nullptr;
    confirm::g_vanilla.store(0);
    confirm::g_vanilla_before = false;
    confirm::t_kiln_call = false;
}

}  // namespace kiln::uivalues
