// SPDX-License-Identifier: MIT
// gate: exempt process plumbing (a Windows test host: loads the plugin DLL and calls its entry points with a fake KilnApi; no game memory)
// kiln-devbridge.dll against a fake Kiln, Windows only (run it natively: devbridge-plugin-test.exe <folder of the DLL>):
// the DLL is copied and loaded the way Kiln loads a plugin (kiln_plugin_main, then on_ready, later on_unload) with a fake
// KilnApi whose folders are a scratch game folder. It checks that the plugin does nothing without both switches and says
// why, and that with both it serves a client through the pipe the info file names: hello, state, log (with a rotated
// kiln.log), mods, console (a thread in this test plays the console folder's reader), wait, screenshot (against a fake
// kiln.render and kiln.ui: pictures, failures, limits, the screens folder), quit, and that a clean unload takes the info file
// away. No game, no Kiln: only the plugin's own glue is under test.
#include <windows.h>
#include <winioctl.h>

#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <algorithm>
#include <vector>

#include "json.h"
#include "kiln_api.h"
#include "png_decode.h"
#include "services/kiln_caps.h"
#include "services/kiln_client.h"
#include "services/kiln_players.h"
#include "services/kiln_render.h"
#include "services/kiln_time.h"
#include "services/kiln_ui.h"

namespace json = kiln::devbridge::json;

namespace {

std::wstring g_dll_dir;  // the folder that holds kiln-devbridge.dll

// ---- the fake Kiln ----

// kiln.render's render textures and kiln.ui's status: just what the screenshot command calls, scripted by the test
struct FakeRender {
    bool render_present = true;
    bool ui_present = true;
    size_t table_size = sizeof(KilnRenderApi);  // the table's header.size (a shorter one is an older kiln.render)
    // the game's picture (kiln.ui status)
    bool swapchain = true;
    uint32_t pic_w = 64, pic_h = 36, color_space = 0;
    // how the texture behaves
    enum Mode { Good, CaptureRefused, CreateFailed, ZeroSize, OverLimit, WrongSize, ShortRead, EndedWorld, WorldChangeOnRead, NoPixels, ReadNoPixels, ReadFails, DroppedLater };
    std::atomic<int> mode{Good};
    std::atomic<bool> available{true};
    std::atomic<uint32_t> delay_ms{60};  // the capture "completes" this long after it was asked for
    // what the plugin did
    std::atomic<int> created{0}, released{0}, captured{0}, cleared{0}, statuses{0}, reads{0};
    std::atomic<uint32_t> asked_w{0}, asked_h{0}, capture_flags{0};
    std::atomic<bool> bad_request{false};  // a capture that was not "the whole picture, read-back, size and reserved right"
    std::atomic<uint64_t> captured_at{0};
};

struct FakeKiln {
    FakeRender r;
    std::atomic<uint32_t> side{KILN_SIDE_CLIENT};
    std::atomic<uint32_t> generation{3};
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
    std::atomic<int> path_fail{-1};  // a KILN_PATH_* kind whose path() call misbehaves (-1: none)
    std::atomic<int> path_mode{0};   // 0: an error, 1: a relative path, 2: OK with an empty path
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
    out->side = g_k->side;
    out->verified = 1;
    out->hooks_enabled = 1;
    out->kiln_version = kstr("0.2.0-dev.test");
    return KILN_OK;
}
bool KILN_CALL f_feature(KilnStr) { return true; }
KilnResult KILN_CALL f_path(int32_t kind, char* buf, size_t cap, size_t* out_len) {
    if (kind == g_k->path_fail.load()) {
        if (g_k->path_mode == 0) return KILN_ERR_UNAVAILABLE;
        if (g_k->path_mode == 2) {
            *out_len = 0;
            return KILN_OK;
        }
        const char* rel = kind == KILN_PATH_KILN ? "kiln" : kind == KILN_PATH_CONTROL ? "kiln\\control" : kind == KILN_PATH_LOGS ? "kiln\\logs" : "kiln\\state";
        *out_len = std::strlen(rel);
        std::memcpy(buf, rel, *out_len);
        return KILN_OK;
    }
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
uint32_t KILN_CALL f_side() { return g_k->side; }
KilnResult KILN_CALL f_session(KilnSessionInfo* out) {
    out->state = g_k->session_state;
    out->side = g_k->side;
    out->generation = g_k->generation;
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

KilnResult KILN_CALL u_status(KilnUiStatus* out) {
    if (out->size < sizeof(KilnUiStatus)) return KILN_ERR_INVALID_ARGUMENT;
    std::memset(reinterpret_cast<char*>(out) + sizeof out->size, 0, sizeof *out - sizeof out->size);
    out->swapchain = g_k->r.swapchain;
    out->width = g_k->r.swapchain ? g_k->r.pic_w : 0;
    out->height = g_k->r.swapchain ? g_k->r.pic_h : 0;
    out->color_space = g_k->r.color_space;
    if (!g_k->r.swapchain) std::strcpy(out->error, "no swapchain test");
    return KILN_OK;
}
KilnUiApi g_ui_api;

KilnResult KILN_CALL r_status(KilnRenderTextureStatus* out) {
    ++g_k->r.statuses;
    out->available = g_k->r.available;
    if (!out->available) std::strcpy(out->detail, "the overlay has not drawn yet");
    return KILN_OK;
}
KilnResult KILN_CALL r_create(KilnOwner owner, uint32_t w, uint32_t h, KilnHandle* out) {
    if (!out || w == 0 || h == 0 || w > 4096 || h > 4096 || owner != 1234) return KILN_ERR_INVALID_ARGUMENT;
    g_k->r.asked_w = w;
    g_k->r.asked_h = h;
    g_k->r.captured_at = 0;
    *out = 100 + ++g_k->r.created;
    return KILN_OK;
}
KilnResult KILN_CALL r_capture(KilnHandle, const KilnRenderCapture* req) {
    const FakeRender& r = g_k->r;
    if (req->size != sizeof *req || req->reserved != 0 || req->x0 != 0 || req->y0 != 0 || req->x1 != 0 || req->y1 != 0 ||
        req->flags != KILN_RENDER_CAPTURE_READBACK)
        g_k->r.bad_request = true;
    g_k->r.capture_flags = req->flags;
    if (r.mode == FakeRender::CaptureRefused) return KILN_ERR_UNAVAILABLE;
    ++g_k->r.captured;
    g_k->r.captured_at = GetTickCount64();
    return KILN_OK;
}
KilnResult KILN_CALL r_info(KilnHandle, KilnRenderTextureInfo* out) {
    FakeRender& r = g_k->r;
    if (out->size < sizeof *out) return KILN_ERR_INVALID_ARGUMENT;
    std::memset(reinterpret_cast<char*>(out) + sizeof out->size, 0, sizeof *out - sizeof out->size);
    out->width = r.asked_w;
    out->height = r.asked_h;
    const int mode = r.mode;
    if (mode == FakeRender::CreateFailed) {
        out->state = KILN_RENDER_TEXTURE_FAILED;
        out->reason = KILN_RENDER_TEXTURE_MEMORY_LIMIT;
        std::strcpy(out->detail, "128 MiB test");
        return KILN_OK;
    }
    if (mode == FakeRender::CaptureRefused) {
        out->refusal = KILN_RENDER_TEXTURE_UNREADABLE;
        std::strcpy(out->detail, "no TRANSFER_SRC test");
    }
    if (!r.captured_at) {
        out->state = KILN_RENDER_TEXTURE_WAITING;
        return KILN_OK;
    }
    if (mode == FakeRender::DroppedLater) {  // queued, then the overlay frame could not record it: no PENDING, a refusal
        out->state = KILN_RENDER_TEXTURE_WAITING;
        out->refusal = KILN_RENDER_TEXTURE_FORMAT;
        std::strcpy(out->detail, "no blit test");
        return KILN_OK;
    }
    if (mode == FakeRender::EndedWorld) {
        out->state = KILN_RENDER_TEXTURE_ENDED;
        out->reason = KILN_RENDER_TEXTURE_WORLD;
        return KILN_OK;
    }
    if (GetTickCount64() - r.captured_at < r.delay_ms) {
        out->state = KILN_RENDER_TEXTURE_WAITING;
        out->flags = KILN_RENDER_TEXTURE_PENDING;
        return KILN_OK;
    }
    out->state = KILN_RENDER_TEXTURE_READY;
    out->captures = 1;
    if (mode != FakeRender::NoPixels) out->flags = KILN_RENDER_TEXTURE_PIXELS;
    if (mode == FakeRender::ZeroSize) out->width = out->height = 0;
    if (mode == FakeRender::OverLimit) out->width = 5000;
    if (mode == FakeRender::WrongSize) out->width = r.asked_w + 1;
    return KILN_OK;
}
KilnResult KILN_CALL r_read(KilnHandle, uint8_t* rgba, size_t cap, size_t* bytes) {
    FakeRender& r = g_k->r;
    ++r.reads;
    const size_t need = size_t{r.asked_w} * r.asked_h * 4;
    if (r.mode == FakeRender::ReadNoPixels) return KILN_ERR_UNAVAILABLE;
    if (r.mode == FakeRender::ReadFails) return KILN_ERR_INTERNAL;
    if (cap < need) {
        if (bytes) *bytes = need;
        return KILN_ERR_BUFFER_TOO_SMALL;
    }
    const auto px = pngtest::pattern(r.asked_w, r.asked_h);
    if (r.mode == FakeRender::ShortRead) {
        std::memcpy(rgba, px.data(), need / 2);
        if (bytes) *bytes = need / 2;
        return KILN_OK;
    }
    std::memcpy(rgba, px.data(), need);
    if (bytes) *bytes = need;
    if (r.mode == FakeRender::WorldChangeOnRead) ++g_k->generation;
    return KILN_OK;
}
KilnResult KILN_CALL r_release(KilnHandle) {
    ++g_k->r.released;
    return KILN_OK;
}
KilnResult KILN_CALL r_clear(KilnOwner) {
    ++g_k->r.cleared;
    return KILN_OK;
}
KilnRenderApi g_render_api;


const void* KILN_CALL f_service(KilnStr name, uint32_t) {
    const std::string n = str(name);
    if (n == KILN_CLIENT_SERVICE) return &g_client_api;
    if (n == KILN_PLAYERS_SERVICE) return &g_players_api;
    if (n == KILN_TIME_SERVICE) return &g_time_api;
    if (n == KILN_CAPS_SERVICE) return &g_caps_api;
    if (n == KILN_RENDER_SERVICE && g_k->r.render_present) {
        g_render_api.header.size = static_cast<uint32_t>(g_k->r.table_size);
        return &g_render_api;
    }
    if (n == KILN_UI_SERVICE && g_k->r.ui_present) return &g_ui_api;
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
    std::memset(&g_ui_api, 0, sizeof g_ui_api);
    g_ui_api.header = {sizeof g_ui_api, KILN_UI_VERSION};
    g_ui_api.status = u_status;
    std::memset(&g_render_api, 0, sizeof g_render_api);
    g_render_api.header = {sizeof g_render_api, KILN_RENDER_VERSION};
    g_render_api.texture_status = r_status;
    g_render_api.texture_create = r_create;
    g_render_api.texture_capture = r_capture;
    g_render_api.texture_info = r_info;
    g_render_api.texture_read = r_read;
    g_render_api.texture_release = r_release;
    g_render_api.texture_clear = r_clear;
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
    static int n = 0;  // every call has a folder of its own
    const std::wstring dir = std::wstring(tmp) + L"devbridge-plugin-test-" + tag + L"-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++n) + L"\\";
    for (const wchar_t* sub : {L"", L"kiln", L"kiln\\control", L"kiln\\logs", L"kiln\\state"}) CreateDirectoryW((dir + sub).c_str(), nullptr);
    return dir;
}

bool log_has(const std::string& needle) {
    const std::lock_guard<std::mutex> l(g_k->m);
    for (const auto& s : g_k->logs)
        if (s.find(needle) != std::string::npos) return true;
    return false;
}


// ---- links and other things that are not plain files ----

bool run_cmd(const std::wstring& line) {
    std::wstring cmd = L"cmd.exe /c " + line;
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return false;
    WaitForSingleObject(pi.hProcess, 20000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return code == 0;
}

// A junction `link` to the folder `target` (cmd /c mklink /J: no privilege needed).
bool make_junction(const std::wstring& link, const std::wstring& target) {
    return run_cmd(L"mklink /J \"" + link + L"\" \"" + target + L"\" >nul 2>nul");
}

// A symbolic link to a file; needs a privilege or Developer Mode, so it can fail on this account.
bool make_file_symlink(const std::wstring& link, const std::wstring& target) {
    return CreateSymbolicLinkW(link.c_str(), target.c_str(), 0x2 /* SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE */) != 0;
}

// A real FILE with the reparse attribute, made the way an AF_UNIX socket file is (tag IO_REPARSE_TAG_AF_UNIX, no data; no
// privilege needed): the file system keeps it and nothing follows it. Opened without FILE_FLAG_OPEN_REPARSE_POINT it fails;
// GetFileAttributes says reparse point. It stands in for the file symlinks this account cannot create.
bool make_reparse_file(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    struct {
        DWORD tag;
        WORD length;
        WORD reserved;
    } buf{};
    buf.tag = 0x80000023;
    DWORD n = 0;
    const bool ok = DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, &buf, sizeof buf, nullptr, 0, &n, nullptr) != 0;
    if (!ok) std::fprintf(stderr, "make_reparse_file: error %lu\n", GetLastError());
    CloseHandle(h);
    if (!ok) DeleteFileW(path.c_str());
    return ok;
}

bool is_reparse(const std::wstring& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT);
}

// Every entry under `dir` (a link is not entered), with its size: what must stay the same when the plugin stays off.
void snapshot_into(const std::wstring& dir, const std::wstring& rel, std::vector<std::wstring>* out) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + rel + L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        out->push_back(rel + name + L"|" + std::to_wstring(fd.nFileSizeLow) + L"|" + std::to_wstring(fd.dwFileAttributes));
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            snapshot_into(dir, rel + name + L"\\", out);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}
std::vector<std::wstring> snapshot(const std::wstring& dir) {
    std::vector<std::wstring> out;
    snapshot_into(dir, L"", &out);
    std::sort(out.begin(), out.end());
    return out;
}

struct Cwd {  // the process's current directory, for the plugin's would-be relative paths
    std::wstring old;
    explicit Cwd(const std::wstring& dir) {
        wchar_t b[MAX_PATH];
        GetCurrentDirectoryW(MAX_PATH, b);
        old = b;
        SetCurrentDirectoryW(dir.c_str());
    }
    ~Cwd() { SetCurrentDirectoryW(old.c_str()); }
};

bool bridge_pipe_exists() { return exists(L"\\\\.\\pipe\\kiln-bridge-" + std::to_wstring(GetCurrentProcessId())); }

// A game folder where both switches are on and a client could be served.
std::wstring game_with_switches(const wchar_t* tag) {
    const std::wstring game = make_game_dir(tag);
    write_file(game + L"kiln\\kiln.json", R"({"developer_debugging": true})");
    write_file(game + L"kiln\\control\\devbridge.on", "");
    return game;
}

// Loads and starts the plugin on `k`; the caller unloads it.
struct Started {
    Plugin p;
    Started(const wchar_t* copy, bool* ok) {
        *ok = p.load(copy);
        if (*ok) p.ready();
    }
};

bool caps_say(const FakeKiln& k, uint32_t state, uint32_t reason) {
    return k.caps.size() == 1 && k.caps[0].state == state && k.caps[0].reason == reason;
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
    CHECK(hello.get("commands")->arr.size() == 8);  // with screenshot: kiln.render and kiln.ui are here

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
    CHECK(c.ask(R"({"id":20,"cmd":"mod_key"})").get("code")->s == "unknown_command");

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


TEST_CASE("devbridge plugin: a Kiln folder it cannot name keeps it off and touches nothing in the current directory") {
    init_api();
    // the current directory holds lookalikes of every file the plugin would use if a folder came back empty or relative
    const std::wstring cwd = make_game_dir(L"cwd");
    write_file(cwd + L"kiln.json", R"({"developer_debugging": true})");
    write_file(cwd + L"devbridge.on", "");
    write_file(cwd + L"kiln.log", "[I 10:00:00.000] [x] decoy from the current directory\n");
    write_file(cwd + L"kiln\\kiln.json", R"({"developer_debugging": true})");
    write_file(cwd + L"kiln\\control\\devbridge.on", "");
    write_file(cwd + L"kiln\\logs\\kiln.log", "[I 10:00:00.000] [x] decoy\n");
    for (const wchar_t* dir : {L"console", L"kiln\\control\\console"}) {
        CreateDirectoryW((cwd + dir).c_str(), nullptr);
        write_file(cwd + dir + std::wstring(L"\\devbridge-1-1.cmd"), "stale\n");
    }
    const auto before = snapshot(cwd);
    Cwd in(cwd);
    int n = 0;
    for (const int kind : {KILN_PATH_KILN, KILN_PATH_CONTROL, KILN_PATH_LOGS}) {
        for (int mode = 0; mode < 3; ++mode) {  // an error, a relative path, an empty path
            const std::wstring game = game_with_switches(L"pf");
            FakeKiln k;
            k.game = game;
            k.path_fail = kind;
            k.path_mode = mode;
            g_k = &k;
            bool loaded = false;
            Started st((L"kiln-devbridge-pf" + std::to_wstring(n++) + L".dll").c_str(), &loaded);
            INFO("kind ", kind, " mode ", mode);
            REQUIRE(loaded);
            CHECK(st.p.main_result == KILN_OK);
            CHECK(caps_say(k, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED));
            CHECK(log_has("did not name its"));
            CHECK_FALSE(bridge_pipe_exists());
            CHECK_FALSE(exists(game + L"kiln\\state\\devbridge.txt"));
            CHECK(snapshot(cwd) == before);
            st.p.unload();
        }
    }
    // no state folder: the bridge still runs, writes no info file anywhere, and says so
    for (int mode = 0; mode < 3; ++mode) {
        const std::wstring game = game_with_switches(L"pfs");
        FakeKiln k;
        k.game = game;
        k.path_fail = KILN_PATH_STATE;
        k.path_mode = mode;
        g_k = &k;
        bool loaded = false;
        Started st((L"kiln-devbridge-pfs" + std::to_wstring(mode) + L".dll").c_str(), &loaded);
        REQUIRE(loaded);
        CHECK(caps_say(k, KILN_CAP_AVAILABLE, KILN_CAP_REASON_NONE));
        CHECK(log_has("could not be written"));
        CHECK_FALSE(exists(game + L"kiln\\state\\devbridge.txt"));
        CHECK(snapshot(cwd) == before);
        Client c(L"\\\\.\\pipe\\kiln-bridge-" + std::to_wstring(GetCurrentProcessId()));
        REQUIRE(c.ok());
        auto mods = c.ask(R"({"id":1,"cmd":"mods"})");
        CHECK(mods.get("sources")->get("mods.json")->s == "missing");
        st.p.unload();
    }
    g_k = nullptr;
}

TEST_CASE("devbridge plugin: devbridge.on must be a plain file: a folder, a junction, a dangling junction or another link switches nothing on") {
    init_api();
    int n = 0;
    auto off_with = [&](const char* what, const std::function<bool(const std::wstring& marker, const std::wstring& game)>& make) {
        const std::wstring game = make_game_dir(L"mk");
        write_file(game + L"kiln\\kiln.json", R"({"developer_debugging": true})");
        const std::wstring marker = game + L"kiln\\control\\devbridge.on";
        const bool made = make(marker, game);
        FakeKiln k;
        k.game = game;
        g_k = &k;
        INFO(what);
        if (!made) {
            MESSAGE("SKIPPED ", std::string(what), ": this account cannot create it");
            return;
        }
        bool loaded = false;
        Started st((L"kiln-devbridge-mk" + std::to_wstring(n++) + L".dll").c_str(), &loaded);
        REQUIRE(loaded);
        CHECK(caps_say(k, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_POLICY));
        CHECK(log_has("devbridge.on is a folder or a link"));
        CHECK_FALSE(bridge_pipe_exists());
        CHECK_FALSE(exists(game + L"kiln\\state\\devbridge.txt"));
        st.p.unload();
    };
    off_with("a folder named devbridge.on", [](const std::wstring& m, const std::wstring&) { return CreateDirectoryW(m.c_str(), nullptr) != 0; });
    off_with("a junction named devbridge.on", [](const std::wstring& m, const std::wstring& g) {
        CreateDirectoryW((g + L"target").c_str(), nullptr);
        return make_junction(m, g + L"target");
    });
    off_with("a dangling junction named devbridge.on", [](const std::wstring& m, const std::wstring& g) {
        CreateDirectoryW((g + L"gone").c_str(), nullptr);
        const bool ok = make_junction(m, g + L"gone");
        RemoveDirectoryW((g + L"gone").c_str());
        return ok;
    });
    off_with("a file with a reparse point named devbridge.on", [](const std::wstring& m, const std::wstring&) { return make_reparse_file(m); });
    off_with("a symbolic link to a file named devbridge.on", [](const std::wstring& m, const std::wstring& g) {
        write_file(g + L"real.on", "");
        return make_file_symlink(m, g + L"real.on");
    });
    off_with("a dangling symbolic link named devbridge.on", [](const std::wstring& m, const std::wstring& g) {
        return make_file_symlink(m, g + L"nothing-here.on");
    });
    g_k = nullptr;
}

TEST_CASE("devbridge plugin: a kiln.json that is a link is not read, so the bridge stays off") {
    init_api();
    int n = 0;
    auto off_with = [&](const char* what, const std::function<bool(const std::wstring& json, const std::wstring& game)>& make) {
        const std::wstring game = make_game_dir(L"js");
        write_file(game + L"kiln\\control\\devbridge.on", "");
        const bool made = make(game + L"kiln\\kiln.json", game);
        FakeKiln k;
        k.game = game;
        g_k = &k;
        INFO(what);
        if (!made) {
            MESSAGE("SKIPPED ", std::string(what), ": this account cannot create it");
            return;
        }
        bool loaded = false;
        Started st((L"kiln-devbridge-js" + std::to_wstring(n++) + L".dll").c_str(), &loaded);
        REQUIRE(loaded);
        CHECK(caps_say(k, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_POLICY));
        CHECK(log_has("kiln/kiln.json is not read"));
        CHECK_FALSE(bridge_pipe_exists());
        st.p.unload();
    };
    off_with("a file with a reparse point named kiln.json", [](const std::wstring& j, const std::wstring&) { return make_reparse_file(j); });
    off_with("a folder named kiln.json", [](const std::wstring& j, const std::wstring&) { return CreateDirectoryW(j.c_str(), nullptr) != 0; });
    off_with("a symbolic link to a kiln.json that says true", [](const std::wstring& j, const std::wstring& g) {
        write_file(g + L"elsewhere.json", R"({"developer_debugging": true})");
        return make_file_symlink(j, g + L"elsewhere.json");
    });
    g_k = nullptr;
}

TEST_CASE("devbridge plugin: kiln.log that is a link is not read; the info file and its .tmp are not written through a link") {
    init_api();
    int n = 0;
    {  // kiln.log: the bridge runs, the log stays empty, and says why
        auto run = [&](const char* what, const std::function<bool(const std::wstring& log, const std::wstring& game)>& make) {
            const std::wstring game = game_with_switches(L"lg");
            const bool made = make(game + L"kiln\\logs\\kiln.log", game);
            FakeKiln k;
            k.game = game;
            g_k = &k;
            INFO(what);
            if (!made) {
                MESSAGE("SKIPPED ", std::string(what), ": this account cannot create it");
                return;
            }
            bool loaded = false;
            Started st((L"kiln-devbridge-lg" + std::to_wstring(n++) + L".dll").c_str(), &loaded);
            REQUIRE(loaded);
            CHECK(caps_say(k, KILN_CAP_AVAILABLE, KILN_CAP_REASON_NONE));
            Client c(L"\\\\.\\pipe\\kiln-bridge-" + std::to_wstring(GetCurrentProcessId()));
            REQUIRE(c.ok());
            Sleep(400);  // the worker has looked at it several times
            auto lg = c.ask(R"({"id":1,"cmd":"log","since":0,"max":100})");
            CHECK(lg.get("ok")->b);
            CHECK(lg.get("lines")->arr.empty());
            CHECK(log_has("kiln.log is a link or a folder"));
            st.p.unload();
        };
        run("a file with a reparse point named kiln.log", [](const std::wstring& l, const std::wstring&) { return make_reparse_file(l); });
        run("a folder named kiln.log", [](const std::wstring& l, const std::wstring&) { return CreateDirectoryW(l.c_str(), nullptr) != 0; });
        run("a symbolic link named kiln.log", [](const std::wstring& l, const std::wstring& g) {
            write_file(g + L"secret.log", "[I 10:00:00.000] [x] read through a link\n");
            return make_file_symlink(l, g + L"secret.log");
        });
    }
    {  // the info file: a link or a folder is not replaced, and nothing is written through it
        auto run = [&](const char* what, const wchar_t* suffix, const std::function<bool(const std::wstring& path, const std::wstring& game)>& make) {
            const std::wstring game = game_with_switches(L"if");
            const std::wstring info = game + L"kiln\\state\\devbridge.txt";
            const bool made = make(info + suffix, game);
            FakeKiln k;
            k.game = game;
            g_k = &k;
            INFO(what);
            if (!made) {
                MESSAGE("SKIPPED ", std::string(what), ": this account cannot create it");
                return;
            }
            const auto before = snapshot(game + L"kiln\\state");
            bool loaded = false;
            Started st((L"kiln-devbridge-if" + std::to_wstring(n++) + L".dll").c_str(), &loaded);
            REQUIRE(loaded);
            CHECK(caps_say(k, KILN_CAP_AVAILABLE, KILN_CAP_REASON_NONE));  // the bridge runs; the file is the only thing refused
            CHECK(log_has("could not be written"));
            CHECK(snapshot(game + L"kiln\\state") == before);
            st.p.unload();
            CHECK(snapshot(game + L"kiln\\state") == before);  // and what is not ours is not removed at unload
        };
        run("a file with a reparse point named devbridge.txt", L"", [](const std::wstring& p, const std::wstring&) { return make_reparse_file(p); });
        run("a folder named devbridge.txt", L"", [](const std::wstring& p, const std::wstring&) { return CreateDirectoryW(p.c_str(), nullptr) != 0; });
        run("a junction named devbridge.txt", L"", [](const std::wstring& p, const std::wstring& g) {
            CreateDirectoryW((g + L"jt").c_str(), nullptr);
            return make_junction(p, g + L"jt");
        });
        run("a file with a reparse point named devbridge.txt.tmp", L".tmp", [](const std::wstring& p, const std::wstring&) { return make_reparse_file(p); });
        run("a folder named devbridge.txt.tmp", L".tmp", [](const std::wstring& p, const std::wstring&) { return CreateDirectoryW(p.c_str(), nullptr) != 0; });
        run("a symbolic link named devbridge.txt", L"", [](const std::wstring& p, const std::wstring& g) {
            write_file(g + L"victim.txt", "keep");
            return make_file_symlink(p, g + L"victim.txt");
        });
    }
    {  // a plain leftover .tmp of a crash is replaced, and the info file is written
        const std::wstring game = game_with_switches(L"tmp");
        write_file(game + L"kiln\\state\\devbridge.txt.tmp", "left behind");
        FakeKiln k;
        k.game = game;
        g_k = &k;
        bool loaded = false;
        Started st(L"kiln-devbridge-tmp.dll", &loaded);
        REQUIRE(loaded);
        std::string info;
        CHECK(read_file(game + L"kiln\\state\\devbridge.txt", &info));
        CHECK(info.find("protocol=1") != std::string::npos);
        CHECK_FALSE(exists(game + L"kiln\\state\\devbridge.txt.tmp"));
        st.p.unload();
        CHECK_FALSE(exists(game + L"kiln\\state\\devbridge.txt"));
    }
    g_k = nullptr;
}

TEST_CASE("devbridge plugin: the start-up sweep leaves folders and links named like stale files alone") {
    init_api();
    const std::wstring game = game_with_switches(L"sw");
    const std::wstring console = game + L"kiln\\control\\console\\";
    CreateDirectoryW(console.c_str(), nullptr);
    write_file(console + L"devbridge-1-1.cmd", "stale\n");             // a plain stale file: removed
    write_file(console + L"devbridge-1-2.result.json", "{}");          // likewise
    write_file(console + L"devbridge-1-3.tmp", "x");                    // likewise
    write_file(console + L"other.cmd", "not ours\n");                  // not named devbridge-*: kept
    CreateDirectoryW((console + L"devbridge-2-1.cmd").c_str(), nullptr);  // a folder named like a stale command
    write_file(console + L"devbridge-2-1.cmd\\inside.txt", "keep");
    CreateDirectoryW((console + L"elsewhere").c_str(), nullptr);
    write_file(console + L"elsewhere\\devbridge-9-9.cmd", "outside the console folder");
    const bool junction = make_junction(console + L"devbridge-2-2.result.json", console + L"elsewhere");  // a link named like a stale result
    const bool reparse = make_reparse_file(console + L"devbridge-2-3.cmd");
    FakeKiln k;
    k.game = game;
    g_k = &k;
    bool loaded = false;
    Started st(L"kiln-devbridge-sw.dll", &loaded);
    REQUIRE(loaded);
    CHECK(caps_say(k, KILN_CAP_AVAILABLE, KILN_CAP_REASON_NONE));
    CHECK_FALSE(exists(console + L"devbridge-1-1.cmd"));
    CHECK_FALSE(exists(console + L"devbridge-1-2.result.json"));
    CHECK_FALSE(exists(console + L"devbridge-1-3.tmp"));
    CHECK(exists(console + L"other.cmd"));
    CHECK(exists(console + L"devbridge-2-1.cmd\\inside.txt"));
    CHECK(exists(console + L"elsewhere\\devbridge-9-9.cmd"));
    if (junction) CHECK(is_reparse(console + L"devbridge-2-2.result.json"));
    else MESSAGE("SKIPPED the junction named like a stale result: it could not be created");
    if (reparse) CHECK(is_reparse(console + L"devbridge-2-3.cmd"));
    else MESSAGE("SKIPPED the reparse file named like a stale command: it could not be created");
    st.p.unload();
    g_k = nullptr;
}

TEST_CASE("devbridge plugin: a console folder that is a link keeps the bridge off and nothing in it is deleted") {
    init_api();
    const std::wstring game = game_with_switches(L"cl");
    const std::wstring target = game + L"somewhere\\";
    CreateDirectoryW(target.c_str(), nullptr);
    write_file(target + L"devbridge-1-1.cmd", "stale\n");
    if (!make_junction(game + L"kiln\\control\\console", target)) {
        MESSAGE("SKIPPED: the junction could not be created");
        return;
    }
    FakeKiln k;
    k.game = game;
    g_k = &k;
    bool loaded = false;
    Started st(L"kiln-devbridge-cl.dll", &loaded);
    REQUIRE(loaded);
    CHECK(caps_say(k, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED));
    CHECK(log_has("kiln/control/console is a link"));
    CHECK_FALSE(bridge_pipe_exists());
    CHECK(exists(target + L"devbridge-1-1.cmd"));
    st.p.unload();
    g_k = nullptr;
}

// ---- screenshot ----

namespace {

// A started plugin on a scratch game folder with both switches, a fake kiln.render and kiln.ui, and a client on its pipe.
struct ShotRig {
    FakeKiln k;
    Plugin p;
    std::unique_ptr<Client> c;
    std::wstring screens;  // kiln/state/devbridge-screens\ (not made yet)
    bool loaded = false;

    explicit ShotRig(const wchar_t* tag, const std::function<void(FakeKiln&)>& setup = {}) {
        init_api();
        static int n = 0;
        k.game = game_with_switches(tag);
        screens = k.game + L"kiln\\state\\devbridge-screens\\";
        g_k = &k;
        if (setup) setup(k);
        loaded = p.load((L"kiln-devbridge-shot" + std::to_wstring(++n) + L".dll").c_str());
        REQUIRE(loaded);
        p.ready();
        c = std::make_unique<Client>(L"\\\\.\\pipe\\kiln-bridge-" + std::to_wstring(GetCurrentProcessId()));
        REQUIRE(c->ok());
    }
    bool unloaded = false;
    void unload_now() {
        c.reset();
        p.unload();
        unloaded = true;
    }
    ~ShotRig() {
        c.reset();
        if (!unloaded) p.unload();
        g_k = nullptr;
    }
    json::Value shot(const std::string& extra = "", DWORD ms = 8000) {
        return c->ask(R"({"id":"s","cmd":"screenshot")" + (extra.empty() ? std::string() : "," + extra) + "}", ms);
    }
    // the names of the plain files in the screens folder
    std::vector<std::wstring> files(const wchar_t* pattern = L"*") const {
        std::vector<std::wstring> out;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((screens + pattern).c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return out;
        do {
            if (!(fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) out.push_back(fd.cFileName);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        std::sort(out.begin(), out.end());
        return out;
    }
};

pngtest::Decoded decode_file(const std::wstring& path) {
    std::string bytes;
    REQUIRE_MESSAGE(read_file(path, &bytes), narrow(path));
    return pngtest::decode(bytes);
}

bool lists(const json::Value& hello, const char* cmd) {
    for (const auto& c : hello.get("commands")->arr)
        if (c.s == cmd) return true;
    return false;
}

}  // namespace

TEST_CASE("devbridge plugin screenshot: a good capture is a PNG of the fake's pixels, under kiln/state/devbridge-screens") {
    ShotRig r(L"shot");
    CHECK(lists(r.c->ask(R"({"id":1,"cmd":"hello"})"), "screenshot"));
    const auto a = r.shot();
    REQUIRE(a.get("ok")->b);
    CHECK(a.get("width")->n == 64);
    CHECK(a.get("height")->n == 36);
    CHECK_FALSE(a.get("hdr")->b);
    CHECK_FALSE(a.get("overlay")->b);  // EMF's default is overlay true: the answer says what Kiln did
    REQUIRE(a.get("note"));
    CHECK(a.get("note")->s.find("never has Kiln's overlay") != std::string::npos);
    const std::wstring path = widen(a.get("path")->s);
    CHECK(path.compare(0, r.screens.size(), r.screens) == 0);  // absolute, under the state folder
    CHECK(path.find(L"\\shot-") == r.screens.size() - 1);
    CHECK(path.size() > 4);
    CHECK(path.substr(path.size() - 4) == L".png");
    const auto d = decode_file(path);
    REQUIRE_MESSAGE(d.ok, d.why);
    CHECK(d.w == 64);
    CHECK(d.h == 36);
    CHECK(d.rgba == pngtest::pattern(64, 36));
    // what was asked of kiln.render: a texture of the picture's size, read-back, the whole picture, released again
    CHECK(r.k.r.created == 1);
    CHECK(r.k.r.asked_w == 64);
    CHECK(r.k.r.asked_h == 36);
    CHECK(r.k.r.captured == 1);
    CHECK(r.k.r.capture_flags == KILN_RENDER_CAPTURE_READBACK);
    CHECK_FALSE(r.k.r.bad_request);
    CHECK(r.k.r.reads == 1);
    CHECK(r.k.r.released == 1);
    CHECK(r.k.r.statuses >= 1);
    CHECK(r.files(L"*.tmp").empty());
    CHECK(r.files().size() == 1);
    CHECK(log_has("dev bridge: screenshot "));

    // overlay false: no note; the same field says what the picture is
    const auto b = r.shot(R"("overlay":false)");
    REQUIRE(b.get("ok")->b);
    CHECK_FALSE(b.get("overlay")->b);
    CHECK(b.get("note") == nullptr);
    CHECK(b.get("path")->s != a.get("path")->s);  // the next number
    CHECK(r.files().size() == 2);
    CHECK(r.k.r.released == 2);
}

TEST_CASE("devbridge plugin screenshot: max_width scales down with a box filter, keeps the aspect and never scales up") {
    ShotRig r(L"shotw");
    auto a = r.shot(R"("max_width":32)");
    REQUIRE(a.get("ok")->b);
    CHECK(a.get("width")->n == 32);
    CHECK(a.get("height")->n == 18);
    auto d = decode_file(widen(a.get("path")->s));
    REQUIRE_MESSAGE(d.ok, d.why);
    REQUIRE(d.w == 32);
    REQUIRE(d.h == 18);
    const auto src = pngtest::pattern(64, 36);
    for (uint32_t y = 0; y < 18; ++y)  // 64x36 -> 32x18: every pixel is the rounded mean of a 2x2 block
        for (uint32_t x = 0; x < 32; ++x)
            for (int ch = 0; ch < 4; ++ch) {
                unsigned sum = 0;
                for (uint32_t dy = 0; dy < 2; ++dy)
                    for (uint32_t dx = 0; dx < 2; ++dx) sum += src[((2 * y + dy) * 64 + 2 * x + dx) * 4 + static_cast<size_t>(ch)];
                REQUIRE(d.rgba[(y * 32 + x) * 4 + static_cast<size_t>(ch)] == (sum + 2) / 4);
            }
    // a width that does not divide: the aspect holds to the nearest pixel
    a = r.shot(R"("max_width":50)");
    CHECK(a.get("width")->n == 50);
    CHECK(a.get("height")->n == 28);  // 36 * 50 / 64 = 28.1
    d = decode_file(widen(a.get("path")->s));
    CHECK(d.ok);
    CHECK(d.w == 50);
    CHECK(d.h == 28);
    // wider than the picture: the picture, not larger
    a = r.shot(R"("max_width":1000)");
    CHECK(a.get("width")->n == 64);
    CHECK(a.get("height")->n == 36);
    // a request kiln.render's limit and ours do not allow is refused as EMF refuses it
    a = r.shot(R"("max_width":15)");
    CHECK_FALSE(a.get("ok")->b);
    CHECK(a.get("code")->s == "bad_request");
    a = r.shot(R"("overlay":"no")");
    CHECK(a.get("code")->s == "bad_request");
    a = r.shot(R"("path":"C:\\x.png")");
    CHECK(a.get("code")->s == "bad_request");
    CHECK(r.k.r.created == 3);  // the three good ones only
}

TEST_CASE("devbridge plugin screenshot: a picture over kiln.render's 4096 limit is asked for at 4096 and keeps its aspect; HDR is reported") {
    ShotRig r(L"shotbig", [](FakeKiln& k) {
        k.r.pic_w = 4200;
        k.r.pic_h = 30;
        k.r.color_space = 1000104008;  // HDR10 (PQ)
    });
    const auto a = r.shot();
    REQUIRE(a.get("ok")->b);
    CHECK(r.k.r.asked_w == 4096);
    CHECK(r.k.r.asked_h == 29);  // 30 * 4096 / 4200 = 29.3
    CHECK(a.get("width")->n == 4096);
    CHECK(a.get("height")->n == 29);
    CHECK(a.get("hdr")->b);
    const auto d = decode_file(widen(a.get("path")->s));
    REQUIRE_MESSAGE(d.ok, d.why);
    CHECK(d.rgba == pngtest::pattern(4096, 29));
}

TEST_CASE("devbridge plugin screenshot: one at a time; a second request while one runs is busy, and the next one works") {
    ShotRig r(L"shotbusy", [](FakeKiln& k) { k.r.delay_ms = 700; });
    Client c2(L"\\\\.\\pipe\\kiln-bridge-" + std::to_wstring(GetCurrentProcessId()));
    REQUIRE(c2.ok());
    r.c->send(R"({"id":1,"cmd":"screenshot"})");
    Sleep(150);  // the first is waiting for its picture
    auto b = r.c->ask(R"({"id":2,"cmd":"screenshot"})", 3000);  // same client
    CHECK(b.get("id")->n == 2);
    CHECK_FALSE(b.get("ok")->b);
    CHECK(b.get("code")->s == "busy");
    b = c2.ask(R"({"id":3,"cmd":"screenshot"})", 3000);  // another client
    CHECK(b.get("code")->s == "busy");
    auto a = json::parse(r.c->read_line(8000));
    REQUIRE(a.value);
    CHECK(a.value->get("id")->n == 1);
    CHECK(a.value->get("ok")->b);
    CHECK(r.k.r.created == 1);  // the refused ones took nothing
    r.k.r.delay_ms = 20;
    CHECK(c2.ask(R"({"id":4,"cmd":"screenshot"})", 8000).get("ok")->b);
    CHECK(r.files().size() == 2);
}

TEST_CASE("devbridge plugin screenshot: whatever kiln.render's read-back does wrong is an error with its words, and no file") {
    struct Case {
        FakeRender::Mode mode;
        const char* contains;
        const char* code;
    };
    const Case cases[] = {
        {FakeRender::CaptureRefused, "refused the capture", "unavailable"},
        {FakeRender::CreateFailed, "memory budget", "unavailable"},
        {FakeRender::ZeroSize, "size 0", "unavailable"},
        {FakeRender::OverLimit, "over its own limit of 4096", "unavailable"},
        {FakeRender::WrongSize, "not the 64x36 asked for", "unavailable"},
        {FakeRender::ShortRead, "short read: kiln.render gave 4608 of 9216 bytes", "unavailable"},
        {FakeRender::EndedWorld, "world stopped or another started", "unavailable"},
        {FakeRender::WorldChangeOnRead, "world changed during the capture", "unavailable"},
        {FakeRender::ReadNoPixels, "texture_read has none", "unavailable"},
        {FakeRender::ReadFails, "texture_read failed", "unavailable"},
        {FakeRender::DroppedLater, "dropped the capture", "unavailable"},
    };
    for (const Case& cs : cases) {
        INFO("mode ", static_cast<int>(cs.mode));
        ShotRig r(L"shotbad", [&](FakeKiln& k) { k.r.mode = cs.mode; });
        const auto a = r.shot();
        CHECK_FALSE(a.get("ok")->b);
        CHECK(a.get("code")->s == cs.code);
        CHECK(a.get("error")->s.find(cs.contains) != std::string::npos);
        CHECK(a.get("path") == nullptr);
        CHECK(r.files().empty());  // no picture, no half of one
        CHECK(r.k.r.released == r.k.r.created);  // the texture always goes back
        CHECK(log_has("dev bridge: screenshot failed"));
        if (cs.mode == FakeRender::CaptureRefused) CHECK(a.get("error")->s.find("TRANSFER_SRC") != std::string::npos);  // the words of kiln.render
        if (cs.mode == FakeRender::DroppedLater) {  // at once, not after the 5 s wait
            CHECK(a.get("error")->s.find("cannot be blitted") != std::string::npos);
            CHECK(a.get("error")->s.find("no blit test") != std::string::npos);
            CHECK(a.get("error")->s.find("did not arrive") == std::string::npos);
        }
        // and the bridge is not stuck: the next one is not busy
        r.k.r.mode = FakeRender::Good;
        const auto b = r.shot();
        CHECK(b.get("ok")->b);
        CHECK(r.files().size() == 1);
    }
}

TEST_CASE("devbridge plugin screenshot: no picture to take, textures off, and a capture that never completes (timeout after 5 s)") {
    {
        ShotRig r(L"shotns", [](FakeKiln& k) { k.r.swapchain = false; });
        const auto a = r.shot();
        CHECK_FALSE(a.get("ok")->b);
        CHECK(a.get("error")->s.find("no picture to take yet") != std::string::npos);
        CHECK(a.get("error")->s.find("no swapchain test") != std::string::npos);  // kiln.ui's own words
        CHECK(r.k.r.created == 0);
    }
    {
        ShotRig r(L"shotzero", [](FakeKiln& k) { k.r.pic_h = 0; });
        const auto a = r.shot();
        CHECK_FALSE(a.get("ok")->b);
        CHECK(r.k.r.created == 0);
        CHECK(r.files().empty());
    }
    {
        ShotRig r(L"shotoff", [](FakeKiln& k) { k.r.available = false; });
        const auto a = r.shot();
        CHECK_FALSE(a.get("ok")->b);
        CHECK(a.get("error")->s.find("render textures do not work now: the overlay has not drawn yet") != std::string::npos);
        CHECK(r.k.r.created == 0);
    }
    {
        ShotRig r(L"shottmo", [](FakeKiln& k) { k.r.mode = FakeRender::NoPixels; });
        const ULONGLONG t0 = GetTickCount64();
        const auto a = r.shot("", 12000);
        const ULONGLONG took = GetTickCount64() - t0;
        CHECK_FALSE(a.get("ok")->b);
        CHECK(a.get("code")->s == "timeout");
        CHECK(a.get("error")->s.find("did not arrive within 5 s") != std::string::npos);
        CHECK(a.get("error")->s.find("made no read-back pixels") != std::string::npos);
        CHECK(took >= 4900);
        CHECK(took < 9000);
        CHECK(r.k.r.released == 1);
        CHECK(r.files().empty());
        r.k.r.mode = FakeRender::Good;  // the gate is free again
        CHECK(r.shot().get("ok")->b);
    }
}

TEST_CASE("devbridge plugin screenshot: where there is no kiln.render, kiln.ui, a v6 table or a client, it is not in hello and says why") {
    struct Case {
        const char* what;
        std::function<void(FakeKiln&)> setup;
        const char* why;
    };
    const Case cases[] = {
        {"no kiln.render", [](FakeKiln& k) { k.r.render_present = false; }, "kiln.render is not here"},
        {"an older kiln.render", [](FakeKiln& k) { k.r.table_size = offsetof(KilnRenderApi, texture_status); }, "older than v6"},
        {"no kiln.ui", [](FakeKiln& k) { k.r.ui_present = false; }, "kiln.ui is not here"},
        {"the server side", [](FakeKiln& k) { k.side = KILN_SIDE_SERVER; }, "dedicated server has no screen"},
    };
    for (const Case& cs : cases) {
        INFO(cs.what);
        ShotRig r(L"shotun", cs.setup);
        CHECK_FALSE(lists(r.c->ask(R"({"id":1,"cmd":"hello"})"), "screenshot"));
        const auto a = r.shot();
        CHECK_FALSE(a.get("ok")->b);
        CHECK(a.get("code")->s == "unavailable");
        CHECK(a.get("error")->s.find(cs.why) != std::string::npos);
        CHECK(r.k.r.created == 0);
        CHECK(r.k.r.captured == 0);
        CHECK_FALSE(exists(r.screens));  // nothing was made
        // a bad request is still a bad request first, as in EMF
        CHECK(r.shot(R"("max_width":1)").get("code")->s == "bad_request");
    }
}

TEST_CASE("devbridge plugin screenshot: a link, a dangling link or a file in place of the screens folder refuses; nothing goes through it") {
    {  // a junction to a folder with something in it
        ShotRig r(L"shotj");
        const std::wstring target = r.k.game + L"elsewhere\\";
        CreateDirectoryW(target.c_str(), nullptr);
        write_file(target + L"keep.txt", "keep");
        if (make_junction(r.k.game + L"kiln\\state\\devbridge-screens", target)) {
            const auto a = r.shot();
            CHECK_FALSE(a.get("ok")->b);
            CHECK(a.get("code")->s == "refused");
            CHECK(a.get("error")->s.find("link or not a folder") != std::string::npos);
            std::string text;
            CHECK(read_file(target + L"keep.txt", &text));
            CHECK(text == "keep");
            WIN32_FIND_DATAW fd;
            HANDLE h = FindFirstFileW((target + L"*").c_str(), &fd);
            int entries = 0;
            do {
                const std::wstring name = fd.cFileName;
                if (name != L"." && name != L"..") ++entries;
            } while (FindNextFileW(h, &fd));
            FindClose(h);
            CHECK(entries == 1);  // only keep.txt
            CHECK(is_reparse(r.k.game + L"kiln\\state\\devbridge-screens"));
            CHECK(r.k.r.released == r.k.r.created);
        } else {
            MESSAGE("SKIPPED the junction: it could not be created");
        }
    }
    {  // a dangling junction
        ShotRig r(L"shotd");
        const std::wstring target = r.k.game + L"gone\\";
        CreateDirectoryW(target.c_str(), nullptr);
        if (make_junction(r.k.game + L"kiln\\state\\devbridge-screens", target)) {
            RemoveDirectoryW(target.c_str());
            const auto a = r.shot();
            CHECK_FALSE(a.get("ok")->b);
            CHECK(a.get("code")->s == "refused");
            CHECK_FALSE(exists(target));  // nothing made it again
        } else {
            MESSAGE("SKIPPED the dangling junction: it could not be created");
        }
    }
    {  // a plain file with that name
        ShotRig r(L"shotf");
        write_file(r.k.game + L"kiln\\state\\devbridge-screens", "i am a file");
        const auto a = r.shot();
        CHECK_FALSE(a.get("ok")->b);
        CHECK(a.get("code")->s == "refused");
        std::string text;
        CHECK(read_file(r.k.game + L"kiln\\state\\devbridge-screens", &text));
        CHECK(text == "i am a file");
    }
    {  // kiln/state itself is a link
        bool made = false;
        ShotRig r(L"shots", [&](FakeKiln& k) {
            const std::wstring target = k.game + L"elsewhere\\";
            CreateDirectoryW(target.c_str(), nullptr);
            RemoveDirectoryW((k.game + L"kiln\\state").c_str());
            made = make_junction(k.game + L"kiln\\state", target);
            if (!made) CreateDirectoryW((k.game + L"kiln\\state").c_str(), nullptr);
        });
        if (made) {
            const auto a = r.shot();
            CHECK_FALSE(a.get("ok")->b);
            CHECK(a.get("code")->s == "refused");
            CHECK(a.get("error")->s.find("kiln/state is a link") != std::string::npos);
            CHECK_FALSE(exists(r.k.game + L"elsewhere\\devbridge-screens"));
        } else {
            MESSAGE("SKIPPED the junction for kiln/state: it could not be created");
        }
    }
}

TEST_CASE("devbridge plugin screenshot: only the newest 50 of its own pictures are kept; folders, links and other names are left alone") {
    ShotRig r(L"shotkeep");
    CreateDirectoryW((r.k.game + L"kiln\\state\\devbridge-screens").c_str(), nullptr);
    auto old_name = [](int n) { return L"shot-20200101-000000-" + std::to_wstring(n) + L".png"; };
    for (int n = 1; n <= 55; ++n) write_file(r.screens + old_name(n), "old picture");
    write_file(r.screens + L"notes.txt", "not a picture");
    write_file(r.screens + L"shot-x.png", "not ours either");
    write_file(r.screens + L"shot-20200101-000000-3.png.tmp", "a crash's leftover");
    write_file(r.screens + L"other.png.tmp", "not ours");
    CreateDirectoryW((r.screens + old_name(98)).c_str(), nullptr);  // a folder named like a picture
    write_file(r.screens + old_name(98) + L"\\inside.txt", "keep");
    const std::wstring target = r.k.game + L"elsewhere\\";
    CreateDirectoryW(target.c_str(), nullptr);
    write_file(target + L"keep.txt", "keep");
    const bool junction = make_junction(r.screens + old_name(99), target);  // a link named like a picture

    const auto a = r.shot();
    REQUIRE(a.get("ok")->b);
    const std::wstring fresh = widen(a.get("path")->s);
    CHECK(exists(fresh));
    for (int n = 1; n <= 6; ++n) CHECK_FALSE(exists(r.screens + old_name(n)));  // 55 + 1 = 56: the six oldest
    for (int n = 7; n <= 55; ++n) CHECK(exists(r.screens + old_name(n)));
    CHECK(exists(r.screens + L"notes.txt"));
    CHECK(exists(r.screens + L"shot-x.png"));
    CHECK(exists(r.screens + L"other.png.tmp"));
    CHECK_FALSE(exists(r.screens + L"shot-20200101-000000-3.png.tmp"));  // our own leftover goes
    CHECK(exists(r.screens + old_name(98) + L"\\inside.txt"));
    if (junction) {
        CHECK(is_reparse(r.screens + old_name(99)));
        CHECK(exists(target + L"keep.txt"));
    } else {
        MESSAGE("SKIPPED the junction named like a picture: it could not be created");
    }
    CHECK(r.files(L"shot-*.png").size() == 50 + 1);  // 49 old + the new one + "shot-x.png" (not ours, not counted)
    // a second picture: the oldest of the 50 goes
    const auto b = r.shot();
    REQUIRE(b.get("ok")->b);
    CHECK_FALSE(exists(r.screens + old_name(7)));
    CHECK(exists(r.screens + old_name(8)));
    CHECK(exists(fresh));
    CHECK(exists(widen(b.get("path")->s)));
}

TEST_CASE("devbridge plugin screenshot: an unload while a picture is waiting ends it, releases the texture and leaves no file") {
    ShotRig r(L"shotul", [](FakeKiln& k) { k.r.delay_ms = 3000; });
    r.c->send(R"({"id":1,"cmd":"screenshot"})");
    Sleep(200);
    REQUIRE(r.k.r.captured == 1);
    const ULONGLONG t0 = GetTickCount64();
    r.unload_now();
    CHECK(GetTickCount64() - t0 < 2500);  // it did not wait for the picture
    CHECK(r.k.r.released == r.k.r.created);
    CHECK(r.k.r.cleared == 1);
    CHECK(r.files().empty());
}

// A child of this test program: loads the plugin, starts it, and exits normally WITHOUT unloading it (a clean exit of the game).
int atexit_child(const std::wstring& game) {
    init_api();
    auto* k = new FakeKiln();  // never freed: the plugin's threads may still log while the process ends
    k->game = game;
    g_k = k;
    Plugin p;
    if (!p.load(L"kiln-devbridge-exit.dll")) return 2;
    p.ready();
    return exists(game + L"kiln\\state\\devbridge.txt") ? 0 : 3;
}

TEST_CASE("devbridge plugin: a normal exit of the process takes the info file away") {
    init_api();
    const std::wstring game = game_with_switches(L"exit");
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring dir = game;
    dir.pop_back();  // no trailing backslash before the closing quote
    std::wstring line = L"\"" + std::wstring(self) + L"\" --atexit-child \"" + dir + L"\" \"" + g_dll_dir.substr(0, g_dll_dir.size() - 1) + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    REQUIRE(CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi));
    REQUIRE(WaitForSingleObject(pi.hProcess, 30000) == WAIT_OBJECT_0);
    DWORD code = 99;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CHECK(code == 0);  // the child saw the file while it ran
    CHECK_FALSE(exists(game + L"kiln\\state\\devbridge.txt"));  // and the exit took it away
}

int main(int argc, char** argv) {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    g_dll_dir = self;
    g_dll_dir.resize(g_dll_dir.find_last_of(L'\\') + 1);
    if (argc > 2 && std::strcmp(argv[1], "--atexit-child") == 0) {  // see the last test case
        if (argc > 3) g_dll_dir = widen(argv[3]) + L"\\";
        return atexit_child(widen(argv[2]) + L"\\");
    }
    if (argc > 1 && argv[1][0] != '-') g_dll_dir = widen(argv[1]) + L"\\";  // the DLL's folder, when not next to this exe
    doctest::Context ctx(argc, argv);
    return ctx.run();
}
