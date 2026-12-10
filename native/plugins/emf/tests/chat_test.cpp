// SPDX-License-Identifier: MIT
// Production chat adapters, including their real post_tick queue, against fake kiln.chat.
// The other api_game.cpp families are discarded by the host link's section collection.
#include "../src/api_game.cpp"

#include <cstdio>
#include <cstring>

static int checks = 0, failures = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)

namespace kemf {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 7;
uint32_t g_side = KILN_SIDE_SERVER;
Services S;
thread_local Context t_ctx;
static Mod mod;
Mod* caller_mod(const void*) { return &mod; }
static std::string last_why;
void unsupported(const Mod*, const char*, const char* why) { last_why = why; }
static bool last_once = false;
void refuse(const Mod*, const char*, const char* why, bool once) { last_why = why; last_once = once; }
static std::function<void()> on_log;  // runs once, inside the next mod_logf (a gap between a caller's checks and its queue call)
void mod_logf(const Mod*, int, const char*, ...) {
    if (auto f = std::move(on_log)) { on_log = nullptr; f(); }
}
static uint64_t clock_ms = 1000;
uint64_t now_ms() { return clock_ms; }
static uint32_t session_id = 1;
static std::string reads;  // 'S' for each server_session() read, 'W' for each server world read: their order
uint32_t server_session() { reads += 'S'; return session_id; }
bool windows_want_frame() { return false; }
void copy_cstr(char* dst, size_t cap, std::string_view s) {  // util.cpp's (Win32 file), cut between UTF-8 characters
    if (!dst || cap == 0) return;
    size_t n = s.size() < cap - 1 ? s.size() : cap - 1;
    while (n > 0 && n < s.size() && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    std::memcpy(dst, s.data(), n);
    dst[n] = '\0';
}
}  // namespace kemf
using namespace kemf;

struct Line {
    KilnOwner owner;
    KilnEntity to, speaker;
    std::string text;
};
static std::vector<Line> sent;
static std::vector<KilnChatPlayer> roster;
static std::vector<std::function<void()>> posted;
static bool on_tick = true, post_ok = true;
static uintptr_t server = 0x1000;
static int world_reads = 0, swap_at = -1;  // from the swap_at'th server world read on, the world is 0x2000
static KilnResult send_rc = KILN_OK, players_rc = KILN_OK;
static unsigned enumerations = 0;
static std::map<uint32_t, std::string> platform_names;  // kiln.players' record names by entity

static std::function<void()> on_find;  // runs once, inside the next find_player (the same kind of gap)
static KilnResult KILN_CALL find_player(KilnEntity entity, KilnChatPlayer* out) {
    if (auto f = std::move(on_find)) { on_find = nullptr; f(); }
    for (const auto& p : roster) if (p.entity == entity && entity) { *out = p; return KILN_OK; }
    return KILN_ERR_NOT_FOUND;
}
static KilnResult KILN_CALL list_players(KilnChatPlayer* out, uint32_t cap, uint32_t* count) {
    ++enumerations;
    if (players_rc != KILN_OK) return players_rc;
    *count = static_cast<uint32_t>(roster.size());
    for (uint32_t i = 0; out && i < std::min(cap, *count); ++i) out[i] = roster[i];
    return KILN_OK;  // kiln.chat reports the total even with a short buffer
}
static KilnResult KILN_CALL send_by(KilnOwner owner, KilnEntity to, KilnStr text, uint32_t*) {
    if (!text.ptr || !text.len) return KILN_ERR_INVALID_ARGUMENT;  // the native service rejects empty lines
    if (send_rc == KILN_OK) sent.push_back({owner, to, 0, std::string(text.ptr, text.len)});
    return send_rc;
}
static KilnResult KILN_CALL say_by(KilnOwner owner, KilnEntity speaker, KilnStr text, KilnEntity to) {
    if (!text.ptr || !text.len) return KILN_ERR_INVALID_ARGUMENT;
    if (send_rc == KILN_OK) sent.push_back({owner, to, speaker, std::string(text.ptr, text.len)});
    return send_rc;
}
static KilnResult KILN_CALL send_old(KilnEntity to, KilnStr text, uint32_t* n) { return send_by(0, to, text, n); }
static KilnResult KILN_CALL say_old(KilnEntity speaker, KilnStr text, KilnEntity to) { return say_by(0, speaker, text, to); }
static void reset() {
    sent.clear(); posted.clear(); last_why.clear(); last_once = false; g_notes.clear();
    on_log = nullptr; on_find = nullptr; reads.clear(); world_reads = 0; swap_at = -1;
    on_tick = post_ok = true; send_rc = players_rc = KILN_OK;
}
static void drain() {
    auto tasks = std::move(posted);
    posted.clear();
    on_tick = true;
    for (auto& f : tasks) f();
}

int main() {
    KilnApi api{};
    api.world = [](uint32_t kind) {
        if (kind != KILN_WORLD_SERVER) return uintptr_t{0};
        reads += 'W';
        return swap_at >= 0 && world_reads++ >= swap_at ? uintptr_t{0x2000} : server;
    };
    api.on_tick_thread = [] { return on_tick; };
    api.post = [](KilnOwner, KilnTaskFn fn, void* user) -> KilnResult {
        if (!post_ok) return KILN_ERR_UNAVAILABLE;
        posted.push_back([fn, user] { fn(user); });
        return KILN_OK;
    };
    g_api = &api;
    mod.owner = 42;
    KilnChatApi chat{};
    chat.header = {sizeof chat, KILN_CHAT_VERSION};
    chat.find_player = &find_player;
    chat.players = &list_players;
    chat.send = &send_old;
    chat.say = &say_old;
    chat.send_by = &send_by;
    chat.say_by = &say_by;
    S.chat = &chat;
    for (uint32_t id : {1u, 2u, 3u}) {
        KilnChatPlayer p{};
        p.size = sizeof p; p.entity = id; p.connection = id + 100; p.account = id + 1000;
        roster.push_back(p);
    }
    auto* w = reinterpret_cast<EmfWorld*>(server);

    // Plain lines use the recipient's own speaker, never a notice or a broadcast under someone else's name.
    CHECK(api_chat_tell(w, 2, "hello\nnext"));
    CHECK(sent.size() == 2);
    for (const auto& l : sent) CHECK(l.owner == 42 && l.to == 2 && l.speaker == 2);
    CHECK(sent[0].text == "hello" && sent[1].text == "next");
    reset();
    CHECK(api_chat_tell_ex(w, 1, "plain", 0));
    CHECK(sent.size() == 1 && sent[0].to == 1 && sent[0].speaker == 1 && sent[0].owner == 42);
    reset();
    CHECK(api_chat_tell_ex(w, 3, "notice", EMF_CHAT_SYSTEM));
    CHECK(sent.size() == 1 && sent[0].to == 3 && sent[0].speaker == 0 && sent[0].owner == 42);
    for (bool ex : {false, true}) {
        reset();
        CHECK(ex ? api_chat_broadcast_ex("hello", 0) : api_chat_broadcast("hello"));
        CHECK(sent.size() == roster.size());
        for (size_t i = 0; i < sent.size(); ++i)
            CHECK(sent[i].owner == 42 && sent[i].to == roster[i].entity && sent[i].speaker == roster[i].entity);
    }
    reset();
    CHECK(api_chat_broadcast_ex("notice", EMF_CHAT_SYSTEM));
    CHECK(sent.size() == 1 && sent[0].speaker == 0 && sent[0].to == 0 && sent[0].owner == 42);

    // Unknown flags neither send nor queue; no downgrade to a supported line type.
    reset();
    CHECK(!api_chat_tell_ex(w, 1, "bad", 2));
    CHECK(!api_chat_broadcast_ex("bad", EMF_CHAT_SYSTEM | 2));
    CHECK(sent.empty() && posted.empty());

    // The mode, owner and world session are retained across the real post_tick path.
    for (uint32_t flags : {0u, EMF_CHAT_SYSTEM}) {
        reset(); on_tick = false;
        CHECK(api_chat_tell_ex(w, 1, "later", flags));
        CHECK(sent.empty() && posted.size() == 1);
        drain();
        CHECK(sent.size() == 1 && sent[0].owner == 42 && sent[0].to == 1 && sent[0].speaker == (flags ? 0u : 1u));
        reset(); on_tick = false;
        CHECK(api_chat_broadcast_ex("later", flags));
        CHECK(sent.empty() && posted.size() == 1);
        drain();
        CHECK(sent.size() == (flags ? 1u : roster.size()));
        for (const auto& l : sent) CHECK(l.owner == 42 && (flags ? l.speaker == 0 : l.speaker == l.to && l.to != 0));
    }
    reset(); on_tick = false;
    CHECK(api_chat_tell_ex(w, 1, "old session", 0));
    ++session_id;
    drain();
    CHECK(sent.empty() && last_why == "not sent: the world it was meant for is gone");
    reset(); on_tick = false;
    CHECK(api_chat_broadcast_ex("old world", EMF_CHAT_SYSTEM));
    server = 0x2000;
    drain();
    CHECK(sent.empty() && last_why == "not sent: the world it was meant for is gone");
    server = reinterpret_cast<uintptr_t>(w);

    // The world and session the caller checked are the ones the call is queued for: a world or session that changes
    // after the caller's checks (find_player, the log line) and before the queue call makes the line be dropped.
    const char* gone = "not sent: the world it was meant for is gone";
    reset(); on_tick = false;
    on_find = [] { ++session_id; };
    CHECK(api_chat_tell_ex(w, 1, "gap session", 0) && posted.size() == 1);
    drain();
    CHECK(sent.empty() && last_why == gone);
    reset(); on_tick = false;
    on_find = [] { server = 0x2000; };
    CHECK(api_chat_tell_ex(w, 1, "gap world", 0) && posted.size() == 1);
    drain();
    CHECK(sent.empty() && last_why == gone);
    server = reinterpret_cast<uintptr_t>(w);
    reset(); on_tick = false;
    on_log = [] { ++session_id; };
    CHECK(api_chat_broadcast_ex("gap session", 0) && posted.size() == 1);
    drain();
    CHECK(sent.empty() && last_why == gone);
    reset(); on_tick = false;
    on_log = [] { server = 0x2000; };
    CHECK(api_chat_broadcast_ex("gap world", 0) && posted.size() == 1);
    drain();
    CHECK(sent.empty() && last_why == gone);
    server = reinterpret_cast<uintptr_t>(w);
    // the session is read before the world, and once each
    reset(); on_tick = false;
    CHECK(api_chat_broadcast_ex("order", 0));
    CHECK(reads.substr(0, 2) == "SW" && reads.find('W', 2) == std::string::npos);
    drain();
    reset(); on_tick = false; post_ok = false;
    CHECK(!api_chat_tell(w, 1, "not queued") && posted.empty() && sent.empty());

    // post_tick drops what was queued for another world or session instead of running it in the new one
    // (damage here; attribute_add and the chat calls use the same queue).
    KilnCombatApi combat{};
    combat.header = {sizeof combat, KILN_COMBAT_VERSION};
    static std::vector<KilnDamageRequest> hits;
    combat.damage = [](KilnOwner, const KilnDamageRequest* r, uint64_t*) -> KilnResult { hits.push_back(*r); return KILN_OK; };
    S.combat = &combat;
    reset(); hits.clear(); on_tick = false;
    CHECK(api_damage(w, 0, 5, 10) && hits.empty() && posted.size() == 1);
    drain();
    CHECK(hits.size() == 1 && hits[0].target == 5 && hits[0].amount == 10);  // the normal path still runs
    reset(); hits.clear(); on_tick = false;
    CHECK(api_damage(w, 0, 5, 10) && posted.size() == 1);
    ++session_id;  // a new session in the same world
    drain();
    CHECK(hits.empty());
    reset(); hits.clear(); on_tick = false;
    CHECK(api_damage(w, 0, 5, 10) && posted.size() == 1);
    server = 0x2000;  // another world
    drain();
    CHECK(hits.empty());
    server = reinterpret_cast<uintptr_t>(w);
    // damage reads the session, then the world, once each, and queues for that world even if the world read again
    // (the same pointer reused, or another one) differs
    reset(); hits.clear(); on_tick = false;
    CHECK(api_damage(w, 0, 5, 10) && posted.size() == 1);
    CHECK(reads == "SW");
    drain();
    reset(); hits.clear(); on_tick = false; swap_at = 1;  // the second world read already sees another world
    CHECK(api_damage(w, 0, 5, 10) && posted.size() == 1);
    drain();
    CHECK(hits.empty());
    CHECK(last_why == "not applied: the world it was meant for is gone" && last_once);
    server = reinterpret_cast<uintptr_t>(w);
    S.combat = nullptr;

    // A service refusal is returned, not reported as a delivered line or retried as a notice.
    reset(); send_rc = KILN_ERR_UNAVAILABLE;
    CHECK(!api_chat_tell(w, 1, "no"));
    CHECK(!api_chat_tell_ex(w, 1, "no", EMF_CHAT_SYSTEM));
    CHECK(!api_chat_broadcast("no"));
    CHECK(!api_chat_broadcast_ex("no", EMF_CHAT_SYSTEM));
    CHECK(sent.empty());
    reset(); players_rc = KILN_ERR_UNAVAILABLE;
    CHECK(!api_chat_broadcast("no roster") && sent.empty());

    // Legacy kiln.chat still has say/send; appended owned members are used only when covered and present.
    reset(); chat.header.size = offsetof(KilnChatApi, send_by);
    CHECK(api_chat_tell(w, 1, "legacy"));
    CHECK(sent.size() == 1 && sent[0].speaker == 1 && sent[0].owner == 0);
    reset();
    CHECK(api_chat_tell_ex(w, 1, "legacy notice", EMF_CHAT_SYSTEM));
    CHECK(sent.size() == 1 && sent[0].speaker == 0 && sent[0].owner == 0);
    chat.header.size = sizeof chat;
    reset(); mod.owner = 0;
    CHECK(api_chat_tell(w, 1, "host owner"));
    CHECK(sent.size() == 1 && sent[0].owner == g_owner);
    mod.owner = 42;
    reset(); chat.say = nullptr; chat.say_by = nullptr;
    CHECK(!api_chat_tell(w, 1, "not a notice") && sent.empty());
    CHECK(api_chat_tell_ex(w, 1, "still a notice", EMF_CHAT_SYSTEM));
    chat.say = &say_old; chat.say_by = &say_by;
    reset(); chat.header.size = offsetof(KilnChatApi, say);
    CHECK(!api_chat_tell(w, 1, "short table") && sent.empty());
    chat.header.size = sizeof chat;
    reset();
    CHECK(!api_chat_tell(nullptr, 1, "no world") && !api_chat_tell(w, 0, "no player"));
    server = 0;
    CHECK(!api_chat_broadcast("joined-only client") && sent.empty());
    server = reinterpret_cast<uintptr_t>(w);
    S.chat = nullptr;
    CHECK(!api_chat_tell(w, 1, "no service") && !api_chat_broadcast("no service"));
    S.chat = &chat;

    // EMF gives the local host a notification: that game's server chat echo is not displayed.
    // Remote recipients still get their own speaker, and a host-only fallback needs no chat service.
    KilnClientApi client{};
    client.header = {sizeof client, KILN_CLIENT_VERSION};
    client.state = [](KilnClientState* out) -> KilnResult {
        out->session = KILN_SESSION_HOST; out->local_player = 1;
        return KILN_OK;
    };
    KilnUiApi ui{};
    ui.header = {sizeof ui, KILN_UI_VERSION};
    ui.set_demand = [](uint32_t) {};
    ui.subscribe_frame = [](KilnOwner, KilnUiFrameFn, void*, KilnHandle* out) -> KilnResult { *out = 1; return KILN_OK; };
    S.client = &client;
    S.ui = &ui;
    g_side = KILN_SIDE_CLIENT;
    for (uint32_t flags : {0u, EMF_CHAT_SYSTEM}) {
        reset();
        CHECK(api_chat_tell_ex(w, 1, "host", flags));
        CHECK(sent.empty() && g_notes.size() == 1 && g_notes[0].text == "host");
        reset();
        CHECK(api_chat_tell_ex(w, 2, "remote", flags));
        CHECK(g_notes.empty() && sent.size() == 1 && sent[0].to == 2 && sent[0].speaker == (flags ? 0u : 2u));
        reset();
        CHECK(api_chat_broadcast_ex("everyone", flags));
        CHECK(g_notes.size() == 1 && g_notes[0].text == "everyone");
        if (!flags) {
            CHECK(sent.size() == 2);
            for (const auto& l : sent) CHECK(l.speaker == l.to && l.to != 1);
        }
        reset(); on_tick = false;
        CHECK(api_chat_tell_ex(w, 1, "queued host", flags));
        CHECK(g_notes.empty() && posted.size() == 1);
        drain();
        CHECK(sent.empty() && g_notes.size() == 1 && g_notes[0].text == "queued host");
    }
    reset(); S.chat = nullptr;
    CHECK(api_chat_tell(w, 1, "host only") && g_notes.size() == 1);
    CHECK(!api_chat_tell(w, 2, "no remote service"));
    reset();
    CHECK(api_chat_broadcast("host only") && g_notes.size() == 1);
    S.chat = &chat;
    S.client = nullptr; S.ui = nullptr; g_side = KILN_SIDE_SERVER;

    // Empty broadcasts are successful no-ops. Unspawned connections cannot be used as native say() speakers.
    reset();
    const auto saved_roster = roster;
    roster.clear();
    CHECK(api_chat_broadcast("nobody") && sent.empty());
    KilnChatPlayer unspawned{};
    unspawned.size = sizeof unspawned;
    unspawned.connection = 99;
    unspawned.account = 999;
    roster.push_back(unspawned);
    CHECK(api_chat_broadcast("not ready") && sent.empty());
    roster = saved_roster;
    // No adapter limit on the roster. A fake service can expose more than the game's current player count.
    for (uint32_t id = 4; id < 100; ++id) {
        auto p = roster[0];
        p.entity = id; p.connection = id + 100; p.account = id + 1000;
        roster.push_back(p);
    }
    reset();
    CHECK(api_chat_broadcast("large roster") && sent.size() == roster.size());
    for (const auto& l : sent) CHECK(l.to && l.speaker == l.to);
    roster = saved_roster;

    // Existing splitting, UTF-8 boundary and cleaning are retained for both modes.
    reset();
    const std::string long_line = std::string(1023, 'a') + "\xc3\xa9";
    CHECK(api_chat_tell_ex(w, 1, long_line.c_str(), 0));
    CHECK(sent.size() == 1 && sent[0].text == std::string(1023, 'a'));
    CHECK(api_chat_tell_ex(w, 1, "a\t\r\nb", EMF_CHAT_SYSTEM));
    CHECK(sent.size() == 3 && sent[1].text == "a?" && sent[2].text == "b");
    // Empty lines must be filtered before native sends. A trailing newline must not turn a delivered message
    // into a failure, and empty separators do not use up the ten-line limit (upstream server_chat.cpp).
    for (uint32_t flags : {0u, EMF_CHAT_SYSTEM}) {
        reset();
        CHECK(api_chat_tell_ex(w, 1, "a\n\r\n\nb\n", flags));
        CHECK(sent.size() == 2 && sent[0].text == "a" && sent[1].text == "b");
        reset();
        std::string ten = "\n";
        for (unsigned i = 0; i < 10; ++i) ten += "x\n\n";
        CHECK(api_chat_tell_ex(w, 1, ten.c_str(), flags));
        CHECK(sent.size() == 10);
        for (const auto& l : sent) CHECK(l.text == "x");
        reset();
        CHECK(!api_chat_tell_ex(w, 1, "\n\r\n", flags));
        CHECK(!api_chat_broadcast_ex(nullptr, flags) && sent.empty() && posted.empty());
    }
    reset();
    // No line budget per mod (kiln#215): a burst is sent whole, with no window to wait out.
    for (unsigned i = 0; i < 200; ++i) CHECK(api_chat_tell_ex(w, 1, "burst", i % 2 ? EMF_CHAT_SYSTEM : 0));
    CHECK(sent.size() == 200);
    CHECK(api_chat_broadcast("more") && sent.size() > 200);

    // player_name: the platform name from kiln.chat's record, else kiln.players' (the header: false, buf = "", for a name
    // with control characters or bidi controls), cut to the buffer between characters
    KilnPlayersApi players{};
    players.header = {sizeof players, KILN_PLAYERS_VERSION};
    players.get = [](KilnEntity entity, KilnPlayer* out) -> KilnResult {
        auto it = platform_names.find(entity);
        if (it == platform_names.end()) return KILN_ERR_NOT_FOUND;
        out->name_len = static_cast<uint32_t>(it->second.size());
        std::memcpy(out->name, it->second.data(), it->second.size());
        out->name[it->second.size()] = '\0';
        return KILN_OK;
    };
    S.players = &players;
    auto chat_name = [&](uint32_t entity, const std::string& name) {
        KilnChatPlayer p{};
        p.size = sizeof p; p.entity = entity; p.connection = entity + 100; p.account = entity + 1000;
        std::memcpy(p.name, name.data(), name.size());
        roster.push_back(p);
    };
    char name[64];
    const std::string accent = "Zo\xc3\xab", rlo = "Ann\xe2\x80\xae" "lo", ctl = "A\x01" "B", lf = "A\nB";
    chat_name(11, accent), chat_name(12, rlo), chat_name(13, ctl), chat_name(14, lf), chat_name(15, "\xe2\x80\x8f" "x");
    CHECK(api_player_name(w, 11, name, sizeof name) && accent == name);
    CHECK(api_player_name(w, 11, name, 5) && std::string(name) == accent);  // fits: 4 bytes and the NUL
    CHECK(api_player_name(w, 11, name, 4) && std::string(name) == "Zo");     // cut between characters, not inside the e-umlaut
    for (uint32_t id : {12u, 13u, 14u, 15u}) {  // U+202E, a control character, a line feed, U+200F in the chat record
        std::strcpy(name, "stale");
        CHECK(!api_player_name(w, id, name, sizeof name) && name[0] == '\0');
    }
    platform_names[12] = "Fallback";  // the record's own name is bad: no other source's name takes its place
    CHECK(!api_player_name(w, 12, name, sizeof name) && name[0] == '\0');
    platform_names[21] = accent, platform_names[22] = rlo, platform_names[23] = ctl, platform_names[24] = "plain";
    CHECK(api_player_name(w, 21, name, sizeof name) && accent == name);  // kiln.players' fallback for a player kiln.chat lacks
    CHECK(api_player_name(w, 21, name, 4) && std::string(name) == "Zo");
    CHECK(api_player_name(w, 24, name, sizeof name) && std::string(name) == "plain");
    for (uint32_t id : {22u, 23u}) {
        std::strcpy(name, "stale");
        CHECK(!api_player_name(w, id, name, sizeof name) && name[0] == '\0');
    }
    CHECK(!api_player_name(w, 99, name, sizeof name) && name[0] == '\0');
    S.players = nullptr;

    std::printf("chat_test: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
