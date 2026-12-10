// SPDX-License-Identifier: MIT
// gate: binder localRender (kiln.ui's own reading of the game client's HUD and input code it hooks: three mid hooks that
// only change where the game's code continues, and a read of the line the HUD chat sends; nothing of it reaches another
// player; DESIGN 8.1 G15)
// gate: raw-function resolves non-function jump-target code anchors chatui/HudChatGateOpen, chatui/ChatOpenGateOpen, chatui/HudSendReturn via api->symbol; all 3 mid-hooks use kiln::gate::functions
// The game's own chat in an offline world (lane chat-offline, 0.2.0-dev.32.11). The decisions and the line queue are
// chat_offline.h (host test tests/chat_offline_test.cpp); this file resolves the sigdb names of feature chat.ui.offline
// (sigdb/symbols/client.d/chatui.json, qualified per measured build), installs the mid hooks and reads game memory under
// SEH. Game side: docs/re/chat-input.md "Offline worlds"; player side: docs/kiln/chat-history.md "Offline worlds".
// Kiln.Ui (UiNative.ChatOffline*) tells it when Kiln.Chat can take lines and takes them on the world's tick.
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>

#include "chat_offline.h"
#include "game_functions/chat.g.h"
#include "ui.h"

namespace kui {
namespace {

chat_offline::Offline g_offline;
chat_offline::Sites g_sites;
struct ChatOfflineSubs {
    kiln::gate::functions::Subscription gate;
    kiln::gate::functions::Subscription open;
    kiln::gate::functions::Subscription send;
};
ChatOfflineSubs& offline_subs() {
    static auto* s = new ChatOfflineSubs;  // never destroyed: static dtors must not call into kiln-core at process exit
    return *s;
}
const KilnGateFunctionsApi* offline_gf_api() noexcept {
    if (const auto* t = kiln::gate::functions::bound()) return t;
    if (g_api && g_api->size >= offsetof(KilnApi, service) + sizeof(g_api->service) && g_api->service) {
        return kiln::gate::functions::bind_from(g_api);
    }
    return nullptr;
}
std::atomic<bool> g_installed{false};
std::atomic<uint32_t> g_taken{0};

int64_t tick_ms() { return static_cast<int64_t>(now_ms()); }  // kiln.ui's clock (ui.h)

bool seh_read_byte(uintptr_t at, uint8_t* out) {
    __try {
        *out = *reinterpret_cast<const volatile uint8_t*>(at);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

struct Slice { const char* data; uint64_t length; };  // the HUD's {char* data, u64 length} of the line it sends
__declspec(noinline) bool seh_read_slice(uintptr_t at, Slice* out) {
    if (at < 0x10000) return false;  // kiln-game-value: not a game value: the lowest valid user address
    __try {
        std::memcpy(out, reinterpret_cast<const void*>(at), sizeof *out);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
__declspec(noinline) bool seh_copy_text(const char* from, char* to, size_t length) {
    if (reinterpret_cast<uintptr_t>(from) < 0x10000) return false;  // kiln-game-value: not a game value: the lowest valid user address
    __try {
        std::memcpy(to, from, length);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// SEH and C++ objects stay in separate functions (ClangCL; chat_input_probe.cpp's note on game_node_rect).
bool read_line(uintptr_t at, std::string* out) {
    Slice s{};
    if (!seh_read_slice(at, &s) || s.length > chat_offline::kMaxLineBytes) return false;
    char bytes[chat_offline::kMaxLineBytes];
    if (s.length && !seh_copy_text(s.data, bytes, static_cast<size_t>(s.length))) return false;
    out->assign(bytes, static_cast<size_t>(s.length));
    return true;
}
const chat_offline::Hooks kHooks{&seh_read_byte, &read_line};

// The handlers run inside the game's frames (UI thread; the client input program on the main thread): no logging with
// text, no allocation beyond the line, no lock but the queue's.
void on_gate(kiln::gate::functions::chat::hudChatGate::tap_gate::ModifyEvent& ev) {
    KilnRegisters r{};
    r.rax = static_cast<uintptr_t>(ev.sessionState);
    r.rip = static_cast<uintptr_t>(ev.nextIp);
    chat_offline::on_gate(g_offline, g_sites, kHooks, r, tick_ms());
    ev.nextIp = static_cast<uint64_t>(r.rip);
}
void on_open(kiln::gate::functions::chat::openGate::tap_gate::ModifyEvent& ev) {
    KilnRegisters r{};
    r.r15 = reinterpret_cast<uintptr_t>(ev.inputCtx);
    r.rip = static_cast<uintptr_t>(ev.nextIp);
    chat_offline::on_open(g_offline, g_sites, kHooks, r, tick_ms());
    ev.nextIp = static_cast<uint64_t>(r.rip);
}
void on_send(KilnRegisters& r);
void on_send_tap(kiln::gate::functions::chat::hudChatWindow::tap_hudSendCall::ModifyEvent& ev) {
    KilnRegisters r{};
    r.rdx = reinterpret_cast<uintptr_t>(ev.messageView);
    r.rax = static_cast<uintptr_t>(ev.sendResult);
    r.rip = static_cast<uintptr_t>(ev.nextIp);
    on_send(r);
    ev.sendResult = static_cast<uint64_t>(r.rax);
    ev.nextIp = static_cast<uint64_t>(r.rip);
}
void on_send(KilnRegisters& r) {
    const auto pushed = chat_offline::on_send(g_offline, g_sites, kHooks, r);
    if (!pushed) return;
    if (*pushed == chat_offline::Push::Queued) {
        if (g_taken.fetch_add(1, std::memory_order_relaxed) == 0)
            logf(KILN_LOG_INFO, "ui: offline chat: first line taken for Kiln.Chat (no text logged)");
    } else {
        const char* why = *pushed == chat_offline::Push::Full       ? "too many lines waiting for the world's tick"
                          : *pushed == chat_offline::Push::NotReady ? "Kiln.Chat cannot take lines now"
                                                                    : "not a chat line (empty, too long or control characters)";
        logf(KILN_LOG_WARN, "ui: offline chat: a line was not taken: %s; it is not sent either (no text logged)", why);
    }
}

bool symbol(const char* name, uintptr_t* out) {
    *out = 0;
    return g_api->symbol(KilnStr{name, std::strlen(name)}, out) == KILN_OK && *out;
}
bool feature(const char* name) { return g_api->feature && g_api->feature(KilnStr{name, std::strlen(name)}); }
}  // namespace

// game_install: on unless the player switched it off; only on a game build the feature was measured on.
bool chat_offline_install() {
    const int forced = chat_env_switch("KILN_CHAT_OFFLINE");
    const bool on = forced == 1 || (forced < 0 && chat_kiln_json_option("offlineChat", true));
    if (!on) {
        logf(KILN_LOG_INFO, "ui: offline chat off (%s): an offline world keeps the game's own (no chat)",
             forced == 0 ? "KILN_CHAT_OFFLINE=0" : "kiln.json ui.offlineChat false");
        return false;
    }
    // Kiln moves the game's code past two of its tests, so a build is on only where it was measured
    // (sigdb qualification of chat.ui.offline): a signature match alone never qualifies it.
    if (!feature("qualified/chat.ui.offline")) {
        logf(KILN_LOG_WARN, "ui: offline chat unavailable: %s; an offline world keeps the game's own (no chat)",
             feature("chat.ui.offline") ? "this game build is not one chat.ui.offline was measured on"
                                        : "feature chat.ui.offline did not resolve on this game build");
        return false;
    }
    namespace gf = kiln::gate::functions;
    const KilnGateFunctionsApi* gf_api = offline_gf_api();
    int64_t online = 0, hud_screen = 0;
    const uintptr_t gate = gf::chat::hudChatGate::tap_gate::address(gf_api);
    const uintptr_t open = gf::chat::openGate::tap_gate::address(gf_api);
    const uintptr_t send = gf::chat::hudChatWindow::tap_hudSendCall::address(gf_api);
    if (!gate || !symbol("chatui/HudChatGateOpen", &g_sites.gate_resume) ||
        !open || !symbol("chatui/ChatOpenGateOpen", &g_sites.open_resume) ||
        !send || !symbol("chatui/HudSendReturn", &g_sites.send_return) ||
        g_api->constant(KilnStr{"chatui/play.online", sizeof("chatui/play.online") - 1}, &online) != KILN_OK ||
        g_api->constant(KilnStr{"chatui/play.hud_screen", sizeof("chatui/play.hud_screen") - 1}, &hud_screen) != KILN_OK ||
        online <= 0 || hud_screen <= 0 || g_sites.gate_resume <= gate || g_sites.open_resume <= open || g_sites.send_return <= send) {
        logf(KILN_LOG_WARN, "ui: offline chat unavailable: chat.ui.offline's sites did not resolve; the game's own stays");
        return false;
    }
    g_sites.online = static_cast<uintptr_t>(online);
    g_sites.hud_screen = static_cast<uintptr_t>(hud_screen);
    const char* screen_names[] = {"chatui/hud.first", "chatui/hud.step1", "chatui/hud.step2", "chatui/hud.step3"};
    int64_t screen = 0;
    for (size_t i = 0; i < g_sites.screen_steps.size(); ++i) {
        int64_t step = 0;
        const char* name = screen_names[i];
        if (g_api->constant(KilnStr{name, std::strlen(name)}, &step) != KILN_OK || step <= 0 || step > 255 ||
            (screen += step) > 255) {
            logf(KILN_LOG_WARN, "ui: offline chat unavailable: the HUD chat's screen test did not resolve; the game's own stays");
            return false;
        }
        g_sites.screen_steps[i] = static_cast<uint8_t>(step);
    }
    auto gate_sub = gf::chat::hudChatGate::tap_gate::modify(gf_api, g_owner, &on_gate, 0, 0, "chatui/HudChatGate");
    gf::Subscription open_sub, send_sub;
    if (gate_sub) open_sub = gf::chat::openGate::tap_gate::modify(gf_api, g_owner, &on_open, 0, 0, "chatui/ChatOpenGate");
    if (open_sub) send_sub = gf::chat::hudChatWindow::tap_hudSendCall::modify(gf_api, g_owner, &on_send_tap, 0, 0, "chatui/HudSendCall");
    if (!gate_sub || !open_sub || !send_sub) {
        const KilnResult err = !gate_sub ? gate_sub.status() : !open_sub ? open_sub.status() : send_sub.status();
        send_sub.reset();
        open_sub.reset();
        gate_sub.reset();
        logf(KILN_LOG_WARN, "ui: offline chat unavailable: a mid hook was refused (%d); the game's own stays",
             static_cast<int>(err));
        return false;
    }
    auto& subs = offline_subs();
    subs.gate = std::move(gate_sub);
    subs.open = std::move(open_sub);
    subs.send = std::move(send_sub);
    g_offline.enable(true);
    g_installed.store(true, std::memory_order_release);
    logf(KILN_LOG_INFO, "ui: offline chat on: in an offline world the HUD chat opens on its key once Kiln.Chat is ready "
                        "(commands run here, other text shows to you only)");
    return true;
}

// Kiln.Ui's ops 4 and 5 on the chat_search slot (chat_input_probe.cpp hands them here; chat_offline.h chat_io).
KilnResult chat_offline_io(KilnUiChatSearch* io) {
    return chat_offline::chat_io(g_offline, io, g_installed.load(std::memory_order_acquire), tick_ms());
}
bool chat_offline_op(uint32_t operation) { return chat_offline::is_offline_op(operation); }

}  // namespace kui
