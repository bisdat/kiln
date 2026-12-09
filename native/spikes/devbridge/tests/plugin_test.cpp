// SPDX-License-Identifier: MIT
// gate: exempt process plumbing (a Windows test host: loads the plugin DLL and calls its entry points with a fake KilnApi; no game memory)
// kiln-devbridge.dll against a fake Kiln, Windows only (run it natively: devbridge-plugin-test.exe <folder of the DLL>):
// the DLL is copied and loaded the way Kiln loads a plugin (kiln_plugin_main, then on_ready, later on_unload) with a fake
// KilnApi whose folders are a scratch game folder. It checks that the plugin does nothing without both switches and says
// why, and that with both it serves a client through the pipe the info file names: hello, state, log (with a rotated
// kiln.log), mods, console (a thread in this test plays the console folder's reader), wait, quit, and that a clean unload
// takes the info file away. No game, no Kiln: only the plugin's own glue is under test.
#include <windows.h>

#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "json.h"
#include "kiln_api.h"
#include "services/kiln_caps.h"
#include "services/kiln_client.h"
#include "services/kiln_players.h"
#include "services/kiln_time.h"

namespace json = kiln::devbridge::json;

namespace {

std::wstring g_dll_dir;  // the folder that holds kiln-devbridge.dll

// ---- the fake Kiln ----

struct FakeKiln {
    std::wstring game;  // scratch game folder, with a trailing backslash
    std::atomic<uint32_t> session_state{KILN_SESSION_NONE};
    std::atomic<uint32_t> local_player{0};
    std::mutex m;
    std::vector<std::string> logs;
    struct Cap {
        uint32_t state, reason;
        std::string text;
    };
    std::vector<Cap> caps;
    std::atomic<bool> poll_console{true};  // the folder's reader (Kiln.Chat) runs only while a world steps
    std::atomic<bool> stop{false};
    std::thread reader;
    std::wstring late_target;
};
FakeKiln* g_k = nullptr;  // the fake Kiln the plugin under test talks to (the API has no user pointer)

std::string narrow(const std::wstring& w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}
std::wstring widen(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

void write_file(const std::wstring& path, const std::string& text, bool append = false) {
    HANDLE h = CreateFileW(path.c_str(), append ? FILE_APPEND_DATA : GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, append ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(h != INVALID_HANDLE_VALUE);
    DWORD n = 0;
    WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &n, nullptr);
    CloseHandle(h);
}
bool read_file(const std::wstring& path, std::string* out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    char buf[8192];
    DWORD n = 0;
    out->clear();
    while (ReadFile(h, buf, sizeof buf, &n, nullptr) && n) out->append(buf, n);
    CloseHandle(h);
    return true;
}
bool exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

KilnStr kstr(const char* s) { return KilnStr{s, std::strlen(s)}; }
std::string str(KilnStr s) { return std::string(s.ptr, s.len); }

KilnStr KILN_CALL f_version() { return kstr("0.2.0-dev.test"); }
void KILN_CALL f_log(KilnOwner, int32_t, KilnStr text) {
    const std::lock_guard<std::mutex> l(g_k->m);
    g_k->logs.push_back(str(text));
}
KilnResult KILN_CALL f_build_info(KilnBuildInfo* out) {
    std::memset(out->exe_sha256, 0, sizeof out->exe_sha256);
    std::memcpy(out->exe_sha256, "abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789", 64);
    out->side = KILN_SIDE_CLIENT;
    out->verified = 1;
    out->hooks_enabled = 1;
    out->kiln_version = kstr("0.2.0-dev.test");
    return KILN_OK;
}
bool KILN_CALL f_feature(KilnStr) { return true; }
KilnResult KILN_CALL f_path(int32_t kind, char* buf, size_t cap, size_t* out_len) {
    std::wstring p = g_k->game;
    switch (kind) {
        case KILN_PATH_GAME: break;
        case KILN_PATH_KILN: p += L"kiln"; break;
        case KILN_PATH_LOGS: p += L"kiln\\logs"; break;
        case KILN_PATH_CONTROL: p += L"kiln\\control"; break;
        case KILN_PATH_STATE: p += L"kiln\\state"; break;
        default: return KILN_ERR_INVALID_ARGUMENT;
    }
    const std::string s = narrow(p);
    *out_len = s.size();
    if (s.size() > cap) return KILN_ERR_BUFFER_TOO_SMALL;
    std::memcpy(buf, s.data(), s.size());
    return KILN_OK;
}
uint32_t KILN_CALL f_side() { return KILN_SIDE_CLIENT; }
KilnResult KILN_CALL f_session(KilnSessionInfo* out) {
    out->state = g_k->session_state;
    out->side = KILN_SIDE_CLIENT;
    out->generation = 3;
    std::memset(out->worlds, 0, sizeof out->worlds);
    std::memset(out->steps, 0, sizeof out->steps);
    if (out->state != KILN_SESSION_NONE) {
        out->worlds[KILN_WORLD_SERVER] = 1;
        out->worlds[KILN_WORLD_CLIENT] = 2;
        out->steps[KILN_WORLD_SERVER] = 777;
        out->steps[KILN_WORLD_CLIENT] = 770;
    }
    return KILN_OK;
}

// kiln.client, kiln.players, kiln.time: just the calls the plugin makes
KilnResult KILN_CALL c_state(KilnClientState* out) {
    out->side = KILN_SIDE_CLIENT;
    out->session = g_k->session_state;
    out->local_player = g_k->local_player;
    out->flags = g_k->local_player ? KILN_CLIENT_LOCAL_PLAYER : 0;
    return KILN_OK;
}
KilnClientApi g_client_api;
KilnResult KILN_CALL p_position(KilnEntity e, KilnVec3* out) {
    if (e != 5) return KILN_ERR_NOT_FOUND;
    *out = KilnVec3{10.5, 20.25, -3};
    return KILN_OK;
}
KilnPlayersApi g_players_api;
KilnResult KILN_CALL t_client_get(KilnTimeClientState* out) {
    out->hours = 7.5;
    return KILN_OK;
}
KilnTimeApi g_time_api;
KilnResult KILN_CALL caps_report(KilnOwner, KilnStr name, uint32_t state, uint32_t reason, KilnStr text) {
    if (str(name) != "devbridge.bridge") return KILN_ERR_INVALID_ARGUMENT;
    const std::lock_guard<std::mutex> l(g_k->m);
    g_k->caps.push_back({state, reason, str(text)});
    return KILN_OK;
}
KilnCapsApi g_caps_api;

const void* KILN_CALL f_service(KilnStr name, uint32_t) {
    const std::string n = str(name);
    if (n == KILN_CLIENT_SERVICE) return &g_client_api;
    if (n == KILN_PLAYERS_SERVICE) return &g_players_api;
    if (n == KILN_TIME_SERVICE) return &g_time_api;
    if (n == KILN_CAPS_SERVICE) return &g_caps_api;
    return nullptr;
}

KilnApi g_api;
void init_api() {
    std::memset(&g_api, 0, sizeof g_api);
    g_api.size = sizeof g_api;
    g_api.abi_version = KILN_ABI_VERSION;
    g_api.version = f_version;
    g_api.log = f_log;
    g_api.build_info = f_build_info;
    g_api.feature = f_feature;
    g_api.path = f_path;
    g_api.side = f_side;
    g_api.session = f_session;
    g_api.service = f_service;
    std::memset(&g_client_api, 0, sizeof g_client_api);
    g_client_api.header = {sizeof g_client_api, KILN_CLIENT_VERSION};
    g_client_api.state = c_state;
    std::memset(&g_players_api, 0, sizeof g_players_api);
    g_players_api.header = {sizeof g_players_api, KILN_PLAYERS_VERSION};
    g_players_api.position = p_position;
    std::memset(&g_time_api, 0, sizeof g_time_api);
    g_time_api.header = {sizeof g_time_api, KILN_TIME_VERSION};
    g_time_api.client_get = t_client_get;
    std::memset(&g_caps_api, 0, sizeof g_caps_api);
    g_caps_api.header = {sizeof g_caps_api, KILN_CAPS_VERSION};
    g_caps_api.report = caps_report;
}

// Plays Kiln.Chat's console folder: a .cmd is read and deleted, its result written atomically, in the folder's format.
void console_reader(FakeKiln* k) {
    const std::wstring dir = k->game + L"kiln\\control\\console\\";
    struct Late {
        ULONGLONG at;
        std::wstring target;
        std::string doc;
    };
    std::vector<Late> late;
    while (!k->stop) {
        Sleep(50);
        for (auto it = late.begin(); it != late.end();) {  // a slow command's result, long after the plugin gave up
            if (GetTickCount64() < it->at) {
                ++it;
                continue;
            }
            write_file(it->target + L".tmp", it->doc);
            MoveFileExW((it->target + L".tmp").c_str(), it->target.c_str(), MOVEFILE_REPLACE_EXISTING);
            it = late.erase(it);
        }
        if (!k->poll_console) continue;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((dir + L"*.cmd").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        std::vector<std::wstring> names;
        do names.push_back(fd.cFileName);
        while (FindNextFileW(h, &fd));
        FindClose(h);
        for (const auto& name : names) {
            std::string text;
            if (!read_file(dir + name, &text)) continue;
            DeleteFileW((dir + name).c_str());
            while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
            std::string entry;
            if (text == "nope")
                entry = R"({"line":"nope","source":"console","ok":false,"found":false,"denied":false,"canceled":false,"parseError":false,"error":"unknown command","output":[]})";
            else if (text == "boom")
                entry = R"({"line":"boom","source":"console","ok":false,"error":"Object reference not set"})";
            else
                entry = R"j({"line":")j" + text + R"j(","source":"console as Test (entity 5)","ok":true,"found":true,"denied":false,"canceled":false,"parseError":false,"error":null,"output":["ran )j" + text + R"j("]})j";
            const std::string doc = R"({"file":")" + narrow(name) + R"(","ok":true,"time":"2026-12-09T10:00:00.0000000Z","results":[)" + entry + "]}";
            const std::wstring target = dir + name.substr(0, name.size() - 4) + L".result.json";
            if (text == "late") {  // taken, but its result comes after the plugin gave up (the plugin must delete it then)
                late.push_back({GetTickCount64() + 1500, target, doc});
                k->late_target = target;
                continue;
            }
            write_file(target + L".tmp", doc);
            MoveFileExW((target + L".tmp").c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    }
}

// ---- a pipe client ----

struct Client {
    HANDLE h = INVALID_HANDLE_VALUE;
    std::string buf;
    explicit Client(const std::wstring& pipe) {
        for (int i = 0; i < 100 && h == INVALID_HANDLE_VALUE; ++i) {
            h = CreateFileW(pipe.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h == INVALID_HANDLE_VALUE) Sleep(20);
        }
    }
    ~Client() {
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
    bool ok() const { return h != INVALID_HANDLE_VALUE; }
    void send(const std::string& line) {
        const std::string l = line + "\n";
        DWORD n = 0;
        WriteFile(h, l.data(), static_cast<DWORD>(l.size()), &n, nullptr);
    }
    // The next line within `ms`, or "".
    std::string read_line(DWORD ms = 5000) {
        const ULONGLONG until = GetTickCount64() + ms;
        for (;;) {
            const size_t nl = buf.find('\n');
            if (nl != std::string::npos) {
                std::string line = buf.substr(0, nl);
                buf.erase(0, nl + 1);
                return line;
            }
            if (GetTickCount64() >= until) return "";
            DWORD avail = 0;
            if (!PeekNamedPipe(h, nullptr, 0, nullptr, &avail, nullptr)) return "";
            if (!avail) {
                Sleep(5);
                continue;
            }
            char chunk[8192];
            DWORD n = 0;
            if (!ReadFile(h, chunk, sizeof chunk, &n, nullptr)) return "";
            buf.append(chunk, n);
        }
    }
    json::Value ask(const std::string& line, DWORD ms = 5000) {
        send(line);
        const std::string r = read_line(ms);
        auto p = json::parse(r);
        REQUIRE_MESSAGE(p.value, "no reply to ", line);
        return *p.value;
    }
};

// ---- the plugin under test ----

struct Plugin {
    HMODULE mod = nullptr;
    KilnPluginInfo info{};
    KilnResult main_result = KILN_ERR_INTERNAL;
    std::string id, version;

    bool load(const wchar_t* copy_name) {
        const std::wstring copy = g_dll_dir + copy_name;
        if (!CopyFileW((g_dll_dir + L"kiln-devbridge.dll").c_str(), copy.c_str(), FALSE)) return false;
        mod = LoadLibraryW(copy.c_str());
        if (!mod) return false;
        auto main = reinterpret_cast<KilnPluginMainFn>(GetProcAddress(mod, KILN_PLUGIN_MAIN));
        if (!main) return false;
        info.size = sizeof info;
        main_result = main(&g_api, 1234, &info);
        id = str(info.id);
        version = str(info.version);
        return true;
    }
    void ready() {
        if (info.on_ready) info.on_ready(info.user);
    }
    void unload() {
        if (info.on_unload) info.on_unload(info.user);
    }
};

std::wstring make_game_dir(const wchar_t* tag) {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring dir = std::wstring(tmp) + L"devbridge-plugin-test-" + tag + L"-" + std::to_wstring(GetCurrentProcessId()) + L"\\";
    for (const wchar_t* sub : {L"", L"kiln", L"kiln\\control", L"kiln\\logs", L"kiln\\state"}) CreateDirectoryW((dir + sub).c_str(), nullptr);
    return dir;
}

bool log_has(const std::string& needle) {
    const std::lock_guard<std::mutex> l(g_k->m);
    for (const auto& s : g_k->logs)
        if (s.find(needle) != std::string::npos) return true;
    return false;
}

}  // namespace

TEST_CASE("devbridge plugin: with only one of the two switches nothing starts, nothing is written, and it says why") {
    init_api();
    FakeKiln k;
    k.game = make_game_dir(L"off");
    g_k = &k;
    write_file(k.game + L"kiln\\kiln.json", R"({"developer_debugging": true})");  // the marker is missing
    Plugin p;
    REQUIRE(p.load(L"kiln-devbridge-off.dll"));
    CHECK(p.main_result == KILN_OK);
    CHECK(p.id == "devbridge");
    p.ready();
    CHECK(log_has("devbridge.on does not exist"));
    CHECK_FALSE(log_has("developer_debugging"));  // that one is there
    REQUIRE(k.caps.size() == 1);
    CHECK(k.caps[0].state == KILN_CAP_UNAVAILABLE);
    CHECK(k.caps[0].reason == KILN_CAP_REASON_POLICY);
    CHECK(k.caps[0].text.find("devbridge.on") != std::string::npos);
    CHECK_FALSE(exists(k.game + L"kiln\\state\\devbridge.txt"));
    const std::wstring pipe = L"\\\\.\\pipe\\kiln-bridge-" + std::to_wstring(GetCurrentProcessId());
    CHECK_FALSE(exists(pipe));
    p.unload();  // harmless

    // the other way round: the marker, but kiln.json does not say true
    write_file(k.game + L"kiln\\kiln.json", R"({"developer_debugging": false})");
    write_file(k.game + L"kiln\\control\\devbridge.on", "");
    FakeKiln k2;
    k2.game = k.game;
    g_k = &k2;
    Plugin q;
    REQUIRE(q.load(L"kiln-devbridge-off2.dll"));
    q.ready();
    CHECK(log_has("does not have \"developer_debugging\": true"));
    CHECK_FALSE(exists(k.game + L"kiln\\state\\devbridge.txt"));
    CHECK_FALSE(exists(pipe));
    g_k = nullptr;
}

TEST_CASE("devbridge plugin: with both switches it serves a client through the pipe the info file names") {
    init_api();
    FakeKiln k;
    k.game = make_game_dir(L"on");
    g_k = &k;
    write_file(k.game + L"kiln\\kiln.json", "{ // comments are fine, as in the core\n \"developer_debugging\": true }");
    write_file(k.game + L"kiln\\control\\devbridge.on", "");
    write_file(k.game + L"kiln\\logs\\kiln.log", "[I 10:00:00.000] [kiln] boot line 1\n[I 10:00:00.001] [kiln] boot line 2\n");
    write_file(k.game + L"kiln\\state\\mods.json",
               R"({"format":1,"pid":1,"mods":[{"id":"hello.mod","name":"Hello","version":"1.0.0","state":"loaded","source":"dropin","side":"both"}]})");
    write_file(k.game + L"kiln\\state\\emf.json", R"({"mods":[{"id":"loot","name":"Loot","version":"2.2.3","status":"loaded","enabled":true}]})");
    // a stale console file from an earlier run must not run at the next world step
    CreateDirectoryW((k.game + L"kiln\\control\\console").c_str(), nullptr);
    write_file(k.game + L"kiln\\control\\console\\devbridge-99-1.cmd", "stale\n");
    k.reader = std::thread(console_reader, &k);

    Plugin p;
    REQUIRE(p.load(L"kiln-devbridge-on.dll"));
    CHECK(p.main_result == KILN_OK);
    p.ready();
    CHECK_FALSE(exists(k.game + L"kiln\\control\\console\\devbridge-99-1.cmd"));
    REQUIRE(k.caps.size() == 1);
    CHECK(k.caps[0].state == KILN_CAP_AVAILABLE);

    // the info file: pipe=, pid=, protocol=1, and the pipe is named after this process
    std::string info;
    REQUIRE(read_file(k.game + L"kiln\\state\\devbridge.txt", &info));
    const std::string pipe_name = "\\\\.\\pipe\\kiln-bridge-" + std::to_string(GetCurrentProcessId());
    CHECK(info == "pipe=" + pipe_name + "\r\npid=" + std::to_string(GetCurrentProcessId()) + "\r\nprotocol=1\r\n");
    CHECK(log_has("dev bridge: on, pipe " + pipe_name));

    Client c(widen(pipe_name));
    REQUIRE(c.ok());
    auto hello = c.ask(R"({"id":1,"cmd":"hello"})");
    CHECK(hello.get("ok")->b);
    CHECK(hello.get("emf")->s == "0.2.0-dev.test");
    CHECK(hello.get("kiln")->s == "0.2.0-dev.test");
    CHECK(hello.get("game_build")->s == "sha256:abcdef0123456789");
    CHECK(hello.get("process")->s == "client");
    CHECK(hello.get("pid")->n == GetCurrentProcessId());
    CHECK(hello.get("protocol")->n == 1);
    CHECK(hello.get("commands")->arr.size() == 7);

    // state: no world
    auto s = c.ask(R"({"id":2,"cmd":"state"})");
    CHECK(s.get("ok")->b);
    CHECK(s.get("world")->get("status")->s == "none");
    CHECK(s.get("character")->get("storage")->s == "unknown");
    CHECK(s.get("player")->is(json::Value::Type::Null));
    // console with no world: needs_world at once, and no file is left to run at the next world step
    auto cn = c.ask(R"({"id":3,"cmd":"console","text":"time","timeout_ms":3000})");
    CHECK(cn.get("ok")->b);
    CHECK(cn.get("status")->s == "needs_world");
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((k.game + L"kiln\\control\\console\\devbridge-*").c_str(), &fd);
    CHECK(f == INVALID_HANDLE_VALUE);
    if (f != INVALID_HANDLE_VALUE) FindClose(f);

    // a world starts: the host's character is entity 5
    k.session_state = KILN_SESSION_HOST;
    k.local_player = 5;
    s = c.ask(R"({"id":4,"cmd":"state"})");
    CHECK(s.get("world")->get("status")->s == "running");
    CHECK(s.get("world")->get("kind")->s == "server");
    CHECK(s.get("world")->get("tick")->n == 777);
    CHECK(s.get("world")->get("time_of_day_h")->n == 7.5);
    CHECK(s.get("player")->get("id")->n == 5);
    CHECK(s.get("player")->get("position")->get("y")->n == 20.25);
    CHECK(s.get("log_seq")->n >= 2);
    CHECK(c.ask(R"({"id":5,"cmd":"wait","for":"player","timeout_ms":2000})").get("ok")->b);

    // console: ran / unknown / crashed, and the files are cleaned up
    auto r = c.ask(R"({"id":6,"cmd":"console","text":"time set 7","timeout_ms":5000})");
    CHECK(r.get("ok")->b);
    CHECK(r.get("status")->s == "ran");
    CHECK(r.get("output")->arr[0].s == "ran time set 7");
    CHECK(c.ask(R"({"id":7,"cmd":"console","text":"nope","timeout_ms":5000})").get("status")->s == "unknown");
    CHECK(c.ask(R"({"id":8,"cmd":"console","text":"boom","timeout_ms":5000})").get("status")->s == "crashed");
    CHECK(c.ask(R"({"id":9,"cmd":"console","text":"// comment"})").get("code")->s == "bad_request");
    f = FindFirstFileW((k.game + L"kiln\\control\\console\\devbridge-*").c_str(), &fd);
    CHECK(f == INVALID_HANDLE_VALUE);
    if (f != INVALID_HANDLE_VALUE) FindClose(f);

    // the world stops stepping (a menu that pauses it): the folder is not read, the line is taken back
    k.poll_console = false;
    r = c.ask(R"({"id":10,"cmd":"console","text":"time","timeout_ms":500})");
    CHECK(r.get("status")->s == "needs_world");
    f = FindFirstFileW((k.game + L"kiln\\control\\console\\devbridge-*").c_str(), &fd);
    CHECK(f == INVALID_HANDLE_VALUE);  // the .cmd was deleted, so it will not run later
    if (f != INVALID_HANDLE_VALUE) FindClose(f);
    k.poll_console = true;

    // taken but never answered: a timeout, and a result that comes later is deleted
    r = c.ask(R"({"id":11,"cmd":"console","text":"late","timeout_ms":400})");
    CHECK_FALSE(r.get("ok")->b);
    CHECK(r.get("code")->s == "timeout");
    {
        REQUIRE_FALSE(k.late_target.empty());
        bool came = false, gone = false;
        for (int i = 0; i < 100 && !gone; ++i) {  // it appears after 1.5 s, and the plugin's worker takes it away
            Sleep(50);
            if (exists(k.late_target)) came = true;
            else gone = came;
        }
        CHECK(came);
        CHECK(gone);
    }

    // the log: the boot lines are in the ring, new lines follow, and a kiln.log started again goes on with the numbers
    auto lg = c.ask(R"({"id":12,"cmd":"log","since":0,"max":100})");
    CHECK(lg.get("ok")->b);
    REQUIRE(lg.get("lines")->arr.size() >= 2);
    CHECK(lg.get("lines")->arr[0].get("line")->s == "[I 10:00:00.000] [kiln] boot line 1");
    const double last = lg.get("last")->n;
    write_file(k.game + L"kiln\\logs\\kiln.log", "[W 10:00:05.000] [x] a new line\n[W 10:00:05.001] [x] half a li", true);
    CHECK(c.ask(R"({"id":13,"cmd":"wait","for":"log","match":"a new line","since":0,"timeout_ms":3000})").get("ok")->b);
    write_file(k.game + L"kiln\\logs\\kiln.log", "[W 10:00:05.001] [x] half a line, now whole\n", true);
    CHECK(c.ask(R"({"id":14,"cmd":"wait","for":"log","match":"half a line, now whole","since":0,"timeout_ms":3000})").get("ok")->b);
    // the core renames kiln.log to kiln.prev.log and starts a new kiln.log at every start
    MoveFileExW((k.game + L"kiln\\logs\\kiln.log").c_str(), (k.game + L"kiln\\logs\\kiln.prev.log").c_str(), MOVEFILE_REPLACE_EXISTING);
    write_file(k.game + L"kiln\\logs\\kiln.log", "[I 11:00:00.000] [kiln] second start\n");
    auto w = c.ask("{\"id\":15,\"cmd\":\"wait\",\"for\":\"log\",\"match\":\"second start\",\"since\":" + std::to_string(static_cast<uint64_t>(last)) + ",\"timeout_ms\":3000}");
    CHECK(w.get("ok")->b);
    CHECK(w.get("seq")->n > last);
    // follow pushes
    c.send(R"({"id":16,"cmd":"log","follow":true,"max":1})");
    auto fr = json::parse(c.read_line());
    REQUIRE(fr.value);
    CHECK(fr.value->get("following")->b);
    write_file(k.game + L"kiln\\logs\\kiln.log", "[I 11:00:01.000] [kiln] pushed line\n", true);
    bool pushed = false;
    for (int i = 0; i < 20 && !pushed; ++i) {
        auto ev = json::parse(c.read_line(500));
        pushed = ev.value && ev.value->get("event") && ev.value->get("line")->s == "[I 11:00:01.000] [kiln] pushed line";
    }
    CHECK(pushed);

    // mods
    auto mods = c.ask(R"({"id":17,"cmd":"mods"})");
    REQUIRE(mods.get("mods")->arr.size() == 2);
    CHECK(mods.get("mods")->arr[0].get("id")->s == "hello.mod");
    CHECK(mods.get("mods")->arr[0].get("engine")->s == "kiln");
    CHECK(mods.get("mods")->arr[1].get("engine")->s == "emf");
    CHECK(mods.get("sources")->get("emf.json")->s == "ok");
    write_file(k.game + L"kiln\\state\\mods.json", "{\"mods\":[{\"id\":");  // half written
    mods = c.ask(R"({"id":18,"cmd":"mods"})");
    CHECK(mods.get("ok")->b);
    CHECK(mods.get("mods")->arr.size() == 1);
    CHECK(mods.get("sources")->get("mods.json")->s == "not JSON");

    // quit: this host has no game window
    CHECK(c.ask(R"({"id":19,"cmd":"quit"})").get("code")->s == "unavailable");
    // not this bridge's
    CHECK(c.ask(R"({"id":20,"cmd":"screenshot"})").get("code")->s == "unknown_command");

    // DEVBRIDGE_HOLD_MS=<ms>: keep the bridge up so a real client (EMF's emf_bridge.py) can be pointed at it by hand
    if (const char* hold = std::getenv("DEVBRIDGE_HOLD_MS")) {
        std::printf("holding %s for %s ms: %s\n", narrow(k.game + L"kiln\\state\\devbridge.txt").c_str(), hold, pipe_name.c_str());
        std::fflush(stdout);
        Sleep(static_cast<DWORD>(std::atoi(hold)));
    }

    // a clean unload takes the info file away and ends the client's connection
    p.unload();
    CHECK_FALSE(exists(k.game + L"kiln\\state\\devbridge.txt"));
    CHECK(c.read_line(1500).empty());
    k.stop = true;
    k.reader.join();
    g_k = nullptr;
}

int main(int argc, char** argv) {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    g_dll_dir = self;
    g_dll_dir.resize(g_dll_dir.find_last_of(L'\\') + 1);
    if (argc > 1 && argv[1][0] != '-') g_dll_dir = widen(argv[1]) + L"\\";  // the DLL's folder, when not next to this exe
    doctest::Context ctx(argc, argv);
    return ctx.run();
}
