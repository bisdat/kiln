// SPDX-License-Identifier: MIT
// kiln-devbridge: a developer tool that lets a script talk to a running game over a named pipe (docs/kiln/devbridge.md).
// EMF's debug bridge protocol 1 (one JSON object per line), served from a plugin that uses only what Kiln already offers:
//   hello, state, wait, log, mods, console, quit.
// It never reads or writes game memory. State comes from the any-thread calls of KilnApi (session) and of kiln.client,
// kiln.players and kiln.time; the log is kiln/logs/kiln.log followed by this plugin's worker; mods are Kiln's own state
// files; console lines go through the console drop folder (kiln/control/console/<name>.cmd -> <name>.result.json).
// Never shipped: built only on request into bin/tests/devbridge/ (native/spikes/devbridge/CMakeLists.txt). Off unless
// kiln.json has "developer_debugging": true AND kiln/control/devbridge.on exists; off, it starts nothing and writes nothing.
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <array>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "console_file.h"
#include "json_out.h"
#include "kiln_api.h"
#include "log_ring.h"
#include "log_tail.h"
#include "pipe_server.h"
#include "protocol.h"
#include "service.h"
#include "services/kiln_caps.h"
#include "services/kiln_client.h"
#include "services/kiln_players.h"
#include "services/kiln_time.h"
#include "state.h"
#include "switch.h"

using namespace kiln::devbridge;

namespace {

constexpr char kId[] = "devbridge";
constexpr char kVersion[] = "0.1.0";
constexpr char kBridgeVersion[] = "kiln-devbridge 0.1.0";
constexpr const char* kCapName = "devbridge.bridge";
constexpr uint32_t kWorkerMs = 100;           // the worker's pace: log reads and console results
constexpr size_t kResultFileMax = 1u << 20;   // a console result file bigger than this is not read
constexpr uint64_t kOrphanMs = 10 * 60 * 1000;  // a result file of a command that timed out is looked for this long

const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;
uint32_t g_side = KILN_SIDE_CLIENT;
SwitchState g_switch;
const KilnCapsApi* g_caps = nullptr;
const KilnClientApi* g_client = nullptr;
const KilnPlayersApi* g_players = nullptr;
const KilnTimeApi* g_time = nullptr;

void say(int level, const std::string& text) {
    if (g_api) g_api->log(g_owner, level, KilnStr{text.data(), text.size()});
}

void report(uint32_t state, uint32_t reason, const std::string& text) {
    if (g_caps) g_caps->report(g_owner, KilnStr{kCapName, std::strlen(kCapName)}, state, reason, KilnStr{text.data(), text.size()});
}

std::wstring to_wide(const std::string& s) {
    if (s.empty()) return L"";
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string to_utf8(const std::wstring& w) {
    if (w.empty()) return "";
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n > 0 ? n : 0), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

// A Kiln folder (KILN_PATH_*) as a wide path with a trailing backslash; "" when Kiln has none.
std::wstring folder(int32_t kind) {
    size_t need = 0;
    char buf[1024];
    KilnResult r = g_api->path(kind, buf, sizeof buf, &need);
    if (r == KILN_OK) {
        std::wstring w = to_wide(std::string(buf, need));
        if (!w.empty() && w.back() != L'\\') w += L'\\';
        return w;
    }
    if (r != KILN_ERR_BUFFER_TOO_SMALL || need == 0 || need > 32768) return L"";
    std::string big(need, '\0');
    if (g_api->path(kind, big.data(), big.size(), &need) != KILN_OK) return L"";
    std::wstring w = to_wide(big.substr(0, need));
    if (!w.empty() && w.back() != L'\\') w += L'\\';
    return w;
}

bool exists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

// The file's text, at most `cap` bytes. 1: read, 0: no such file, -1: unreadable or too big.
int read_text_file(const std::wstring& path, size_t cap, std::string* out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? 0 : -1;
    }
    LARGE_INTEGER size{};
    int result = -1;
    if (GetFileSizeEx(h, &size) && size.QuadPart >= 0 && static_cast<uint64_t>(size.QuadPart) <= cap) {
        out->assign(static_cast<size_t>(size.QuadPart), '\0');
        DWORD n = 0;
        if (out->empty() || (ReadFile(h, out->data(), static_cast<DWORD>(out->size()), &n, nullptr) && n == out->size()))
            result = 1;
    }
    CloseHandle(h);
    return result;
}

// Writes `bytes` to `path` through a temporary file and a rename, so a reader never sees half of it.
bool write_file_atomic(const std::wstring& path, const std::string& bytes, bool replace) {
    const std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    const bool wrote = WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &n, nullptr) && n == bytes.size();
    CloseHandle(h);
    if (wrote && MoveFileExW(tmp.c_str(), path.c_str(), replace ? MOVEFILE_REPLACE_EXISTING : 0)) return true;
    DeleteFileW(tmp.c_str());
    return false;
}

// ---- what the game says (Kiln's any-thread calls only) ----

bool world_running() {
    KilnSessionInfo si{};
    si.size = sizeof si;
    return g_api->session(&si) == KILN_OK && si.state != KILN_SESSION_NONE;
}

uint32_t local_player() {
    KilnClientState cs{};
    cs.size = sizeof cs;
    if (!g_client || g_client->state(&cs) != KILN_OK || !(cs.flags & KILN_CLIENT_LOCAL_PLAYER)) return 0;
    return cs.local_player;
}

bool player_exists() {
    if (!world_running()) return false;
    if (g_side == KILN_SIDE_CLIENT) return local_player() != 0;
    KilnPlayersStatus st{};
    st.size = sizeof st;
    return g_players && g_players->status(&st) == KILN_OK && st.in_game > 0;
}

StateSnapshot read_state() {
    StateSnapshot s;
    s.side = g_side == KILN_SIDE_CLIENT ? "client" : "server";
    KilnSessionInfo si{};
    si.size = sizeof si;
    if (g_api->session(&si) != KILN_OK) {
        s.world_status = "unknown";  // a world tick faulted: Kiln cannot tell any more
        return s;
    }
    s.generation = si.generation;
    if (si.state == KILN_SESSION_DEDICATED) s.world_kind = "dedicated";
    if (si.state == KILN_SESSION_HOST) s.world_kind = "server";
    if (si.state == KILN_SESSION_REMOTE) s.world_kind = "client";
    if (si.state == KILN_SESSION_NONE) return s;
    s.world_status = "running";
    if (si.worlds[KILN_WORLD_SERVER]) s.server_steps = si.steps[KILN_WORLD_SERVER];
    if (si.worlds[KILN_WORLD_CLIENT]) s.client_steps = si.steps[KILN_WORLD_CLIENT];
    if (g_side == KILN_SIDE_CLIENT) {
        if (const uint32_t id = local_player()) {
            s.player_id = id;
            KilnVec3 v{};
            if (g_players && g_players->position(id, &v) == KILN_OK) s.position = std::array<double, 3>{v.x, v.y, v.z};
        }
    }
    if (g_side == KILN_SIDE_CLIENT && g_time && g_time->header.size >= offsetof(KilnTimeApi, client_get) + sizeof(void*)) {
        KilnTimeClientState ts{};
        ts.size = sizeof ts;
        if (g_time->client_get(&ts) == KILN_OK) s.time_of_day_h = ts.hours;
    } else if (g_time) {
        KilnTimeState ts{};
        ts.size = sizeof ts;
        if (g_time->get(&ts) == KILN_OK) s.time_of_day_h = ts.hours;
    }
    return s;
}

// mods.json and emf.json under the state folder, as one list; a missing, half-written or oversized file adds nothing and
// is named in "sources".
std::string read_mods_members() {
    const std::wstring dir = folder(KILN_PATH_STATE);
    std::vector<ModRecord> mods;
    JsonObj sources;
    const struct {
        const wchar_t* file;
        const char* name;
        const char* engine;
    } files[] = {{L"mods.json", "mods.json", "kiln"}, {L"emf.json", "emf.json", "emf"}};
    for (const auto& f : files) {
        std::string text;
        const int got = dir.empty() ? 0 : read_text_file(dir + f.file, kModsFileMax, &text);
        if (got == 0) {
            sources.str(f.name, "missing");
        } else if (got < 0) {
            sources.str(f.name, "unreadable or over 4 MiB");
        } else {
            std::string why = parse_mods(text, f.engine, &mods);
            sources.str(f.name, why);
        }
    }
    return "\"mods\":" + mods_json(mods) + ",\"sources\":" + sources.text();
}

// ---- the log: kiln/logs/kiln.log into the ring ----

LogRing g_ring(5000);
LogTail g_tail(g_ring);

// One look at the file: true when it read a full chunk (there may be more to read at once).
bool tail_log_once(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        g_tail.plan(false, 0, 0);
        return false;
    }
    BY_HANDLE_FILE_INFORMATION info{};
    LARGE_INTEGER size{};
    bool more = false;
    if (GetFileInformationByHandle(h, &info) && GetFileSizeEx(h, &size)) {
        const uint64_t created = (static_cast<uint64_t>(info.ftCreationTime.dwHighDateTime) << 32) | info.ftCreationTime.dwLowDateTime;
        const uint64_t index = (static_cast<uint64_t>(info.nFileIndexHigh) << 32) | info.nFileIndexLow;
        const LogTail::Plan p = g_tail.plan(true, created ^ (index * 0x9E3779B97F4A7C15ull), static_cast<uint64_t>(size.QuadPart));
        std::string buf(static_cast<size_t>(p.bytes), '\0');
        LARGE_INTEGER at{};
        at.QuadPart = static_cast<LONGLONG>(p.offset);
        DWORD n = 0;
        if (p.bytes && SetFilePointerEx(h, at, nullptr, FILE_BEGIN) &&
            ReadFile(h, buf.data(), static_cast<DWORD>(buf.size()), &n, nullptr) && n) {
            g_tail.feed(buf.data(), n);
            more = p.bytes == LogTail::kChunk;
        }
    }
    CloseHandle(h);
    return more;
}

// ---- console: the drop folder ----

class ConsoleRunner {
public:
    void set_dir(std::wstring dir) { dir_ = std::move(dir); }
    const std::wstring& dir() const { return dir_; }

    // Removes what an earlier run left: a .cmd would run at the next world step, a result nobody asked for is clutter.
    void sweep_stale() const {
        for (const wchar_t* pattern : {L"devbridge-*.cmd", L"devbridge-*.result.json", L"devbridge-*.tmp"}) {
            WIN32_FIND_DATAW fd;
            HANDLE h = FindFirstFileW((dir_ + pattern).c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE) continue;
            do {
                DeleteFileW((dir_ + fd.cFileName).c_str());
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }

    // Pipe thread: writes the line's file, or answers at once. `done` runs once, on this thread or the worker's.
    void submit(const std::string& text, uint32_t timeout_ms, std::function<void(ConsoleResult)> done) {
        if (!world_running()) {  // the folder is read only while a world steps: a file written now would run at the next one
            ConsoleResult r;
            r.status = "needs_world";
            r.error = "no world is running: the console folder is read only while a world steps";
            return done(std::move(r));
        }
        Job j;
        j.number = ++counter_;
        j.stem = console_file::stem(GetCurrentProcessId(), j.number);
        j.cmd = dir_ + to_wide(j.stem) + L".cmd";
        j.result = dir_ + to_wide(j.stem) + L".result.json";
        j.deadline = GetTickCount64() + timeout_ms;
        j.done = std::move(done);
        CreateDirectoryW(dir_.c_str(), nullptr);  // Kiln makes it when it first polls; before that there is nothing to read
        if (!write_file_atomic(j.cmd, console_file::cmd_bytes(text), false)) {
            ConsoleResult r;
            r.status = "timeout";
            r.error = "the command file could not be written to " + to_utf8(dir_);
            return j.done(std::move(r));
        }
        const std::lock_guard<std::mutex> l(m_);
        jobs_.push_back(std::move(j));
    }

    // Worker: looks for results, ends jobs that ran out of time, tidies results nobody waits for any more.
    void poll() {
        std::vector<std::pair<Job, ConsoleResult>> answers;
        const uint64_t now = GetTickCount64();
        {
            const std::lock_guard<std::mutex> l(m_);
            for (auto it = jobs_.begin(); it != jobs_.end();) {
                ConsoleResult r;
                bool done = false;
                std::string text;
                if (read_text_file(it->result, kResultFileMax, &text) == 1) {
                    console_file::Outcome o;
                    std::string why;
                    if (console_file::parse_result(text, to_utf8(it->stem_file()), &o, &why)) {
                        r.status = o.status;
                        r.ok = o.ok;
                        r.running = o.running;
                        r.error = o.error;
                        r.lines = std::move(o.output);
                        r.truncated = o.truncated;
                        DeleteFileW(it->result.c_str());
                        done = true;
                    } else {
                        it->last_why = why;
                    }
                }
                if (!done && now >= it->deadline) {
                    if (DeleteFileW(it->cmd.c_str())) {  // never taken: no world step read the folder
                        r.status = "needs_world";
                        r.error = "the console folder was not read in time: no world is stepping (a menu that pauses the game stops it)";
                    } else {  // taken, but no answer yet: it may still come, and is deleted when it does
                        r.status = "timeout";
                        r.error = "the world took the line but did not answer in time" +
                                  (it->last_why.empty() ? std::string() : " (" + it->last_why + ")");
                        orphans_.push_back({it->result, now + kOrphanMs});
                    }
                    done = true;
                }
                if (done) {
                    answers.emplace_back(std::move(*it), std::move(r));
                    it = jobs_.erase(it);
                } else {
                    ++it;
                }
            }
            for (auto it = orphans_.begin(); it != orphans_.end();) {  // a late result of a line that timed out
                const bool came = exists(it->path);
                if (came) DeleteFileW(it->path.c_str());
                it = (came && !exists(it->path)) || now >= it->until ? orphans_.erase(it) : std::next(it);
            }
        }
        for (auto& [job, r] : answers) job.done(std::move(r));
    }

    // Unload: lines still waiting are taken back.
    void cancel_all() {
        std::vector<Job> jobs;
        {
            const std::lock_guard<std::mutex> l(m_);
            jobs.swap(jobs_);
        }
        for (auto& j : jobs) {
            DeleteFileW(j.cmd.c_str());
            ConsoleResult r;
            r.status = "timeout";
            r.error = "the bridge is stopping";
            j.done(std::move(r));
        }
    }

private:
    struct Job {
        uint64_t number = 0;
        std::string stem;
        std::wstring cmd, result;
        uint64_t deadline = 0;
        std::string last_why;
        std::function<void(ConsoleResult)> done;
        std::wstring stem_file() const { return to_wide(stem) + L".cmd"; }
    };
    struct Orphan {
        std::wstring path;
        uint64_t until;
    };
    std::wstring dir_;
    std::atomic<uint64_t> counter_{0};
    std::mutex m_;
    std::vector<Job> jobs_;
    std::vector<Orphan> orphans_;
};

// ---- the plugin ----

struct Bridge {
    PipeServer pipe;
    std::unique_ptr<Service> service;
    ConsoleRunner console;
    HANDLE stop_ev = nullptr;
    HANDLE worker = nullptr;
    std::atomic<uint64_t> quit_at{0};
    std::wstring log_path, info_path;
    std::wstring pipe_name;
};
Bridge* g_bridge = nullptr;  // lives for the process once started

// The game's main window, to ask it to close: visible, top level, ours; the game's own class first (as EMF finds it).
struct WindowSearch {
    HWND best = nullptr;
    bool best_is_game = false;
};
BOOL CALLBACK window_of_ours(HWND w, LPARAM p) {
    auto* s = reinterpret_cast<WindowSearch*>(p);
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(w) || GetWindow(w, GW_OWNER)) return TRUE;
    wchar_t cls[64] = {};
    GetClassNameW(w, cls, 64);
    const bool game = wcscmp(cls, L"localWindowClass") == 0;
    if (!s->best || (game && !s->best_is_game)) {
        s->best = w;
        s->best_is_game = game;
    }
    return TRUE;
}
HWND game_main_window() {
    WindowSearch s;
    EnumWindows(window_of_ours, reinterpret_cast<LPARAM>(&s));
    return s.best;
}

Refusal quit_source() {
    if (g_side == KILN_SIDE_SERVER)
        return Refusal{code::kUnavailable, "the dedicated server is stopped in its own window, not through the bridge"};
    if (!game_main_window()) return Refusal{code::kUnavailable, "the game's window was not found"};
    g_bridge->quit_at = GetTickCount64() + 300;  // the reply goes out first
    return {};
}

void bridge_poll() {
    Bridge& b = *g_bridge;
    if (const uint64_t at = b.quit_at.load(); at && GetTickCount64() >= at) {
        b.quit_at = 0;
        if (HWND w = game_main_window()) {
            say(KILN_LOG_INFO, "dev bridge: quit: asking the game to close");
            PostMessageW(w, WM_CLOSE, 0, 0);
        }
    }
    b.service->poll();
}

DWORD WINAPI worker_main(void*) {
    Bridge& b = *g_bridge;
    while (WaitForSingleObject(b.stop_ev, kWorkerMs) == WAIT_TIMEOUT) {
        for (int i = 0; i < 16 && tail_log_once(b.log_path); ++i) {  // a big backlog goes at once, not 256 KiB per 100 ms
        }
        b.console.poll();
    }
    return 0;
}

HelloInfo hello_info() {
    HelloInfo h;
    const KilnStr v = g_api->version();
    h.kiln_version.assign(v.ptr ? v.ptr : "", v.ptr ? v.len : 0);
    h.bridge_version = kBridgeVersion;
    h.api_version = KILN_ABI_VERSION;
    h.dedicated = g_side == KILN_SIDE_SERVER;
    h.pid = GetCurrentProcessId();
    KilnBuildInfo bi{};
    bi.size = sizeof bi;
    if (g_api->build_info(&bi) == KILN_OK) {
        h.exe_sha256 = bi.exe_sha256;
        h.verified = bi.verified != 0;
        h.hooks_enabled = bi.hooks_enabled != 0;
    }
    return h;
}

void start_bridge() {
    const std::wstring user = current_user_sid();
    if (user.empty()) {
        say(KILN_LOG_WARN, "dev bridge: off (this user's SID could not be read)");
        report(KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, "this user's SID could not be read");
        return;
    }
    auto* b = new Bridge();  // lives for the process
    g_bridge = b;
    b->pipe_name = bridge_pipe_name(GetCurrentProcessId());
    b->log_path = folder(KILN_PATH_LOGS) + L"kiln.log";
    const std::wstring state_dir = folder(KILN_PATH_STATE);
    if (!state_dir.empty()) b->info_path = state_dir + L"devbridge.txt";
    b->console.set_dir(folder(KILN_PATH_CONTROL) + L"console\\");
    b->console.sweep_stale();

    Sources src;
    src.hello = hello_info();
    src.now_ms = [] { return static_cast<uint64_t>(GetTickCount64()); };
    src.console = [b](const std::string& text, uint32_t timeout_ms, std::function<void(ConsoleResult)> done) {
        b->console.submit(text, timeout_ms, std::move(done));
    };
    src.state = [](std::function<void(std::string)> done) { done(state_json(read_state())); };
    src.mods = [] { return read_mods_members(); };
    src.log = &g_ring;
    src.world_running = world_running;
    src.player_exists = player_exists;
    src.quit = quit_source;
    Output out;
    out.send = [b](ClientId c, std::string line, bool droppable) { b->pipe.send(c, std::move(line), droppable); };
    out.disconnect = [b](ClientId c) { b->pipe.disconnect(c); };
    b->service = std::make_unique<Service>(std::move(src), std::move(out));

    PipeHandler h;
    h.connected = [b](ClientId c) {
        b->service->on_connect(c);
        say(KILN_LOG_INFO, "dev bridge: client " + std::to_string(c) + " connected");
    };
    h.refused = [](const std::string& why) { say(KILN_LOG_WARN, "dev bridge: refused a client: " + why); };
    h.stopped = [b](const std::string& why) {
        say(KILN_LOG_WARN, "dev bridge: stopped (" + why + ")");
        report(KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, "stopped: " + why);
        if (!b->info_path.empty()) DeleteFileW(b->info_path.c_str());
    };
    h.line = [b](ClientId c, std::string_view line) { b->service->on_line(c, line); };
    h.too_long = [b](ClientId c) { b->service->on_too_long(c); };
    h.disconnected = [b](ClientId c) {
        b->service->on_disconnect(c);
        say(KILN_LOG_INFO, "dev bridge: client " + std::to_string(c) + " left");
    };
    h.poll = bridge_poll;
    std::string why;
    if (!b->pipe.start(b->pipe_name, pipe_sddl(user, current_integrity_sid()), h, kMaxLineIn, kMaxClients, &why)) {
        say(KILN_LOG_WARN, "dev bridge: off (" + why + ")");
        report(KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, why);
        return;
    }
    g_ring.set_notify([b] { b->pipe.wake(); });  // followers get new lines soon
    for (int i = 0; i < 32 && tail_log_once(b->log_path); ++i) {  // the lines so far are in the ring before the first client
    }
    b->stop_ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    b->worker = b->stop_ev ? CreateThread(nullptr, 0, worker_main, nullptr, 0, nullptr) : nullptr;
    if (!b->worker) say(KILN_LOG_WARN, "dev bridge: the worker thread could not start: log and console are off");
    bool info_ok = false;
    if (!b->info_path.empty()) info_ok = write_file_atomic(b->info_path, bridge_info_text(b->pipe_name, GetCurrentProcessId()), true);
    say(KILN_LOG_WARN, "dev bridge: on, pipe " + to_utf8(b->pipe_name) +
                           (info_ok ? " (kiln/state/devbridge.txt)" : " (kiln/state/devbridge.txt could not be written)") +
                           "; this Windows user only, up to " + std::to_string(kMaxClients) + " clients; a developer tool, never leave it on");
    report(KILN_CAP_AVAILABLE, KILN_CAP_REASON_NONE, "on: " + to_utf8(b->pipe_name));
}

void KILN_CALL on_ready(void*) {
    if (const void* t = g_api->service(KilnStr{KILN_CAPS_SERVICE, std::strlen(KILN_CAPS_SERVICE)}, KILN_CAPS_VERSION)) g_caps = static_cast<const KilnCapsApi*>(t);
    if (const void* t = g_api->service(KilnStr{KILN_CLIENT_SERVICE, std::strlen(KILN_CLIENT_SERVICE)}, KILN_CLIENT_VERSION)) g_client = static_cast<const KilnClientApi*>(t);
    if (const void* t = g_api->service(KilnStr{KILN_PLAYERS_SERVICE, std::strlen(KILN_PLAYERS_SERVICE)}, KILN_PLAYERS_VERSION)) g_players = static_cast<const KilnPlayersApi*>(t);
    if (const void* t = g_api->service(KilnStr{KILN_TIME_SERVICE, std::strlen(KILN_TIME_SERVICE)}, 1)) g_time = static_cast<const KilnTimeApi*>(t);
    if (!g_switch.on()) {
        report(KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_POLICY, why_off(g_switch));
        return;
    }
    start_bridge();
}

void KILN_CALL on_unload(void*) {
    Bridge* b = g_bridge;
    if (!b) return;
    if (b->stop_ev) SetEvent(b->stop_ev);
    if (b->worker) WaitForSingleObject(b->worker, 1000);
    b->console.cancel_all();
    b->pipe.stop(1000);
    if (!b->info_path.empty()) DeleteFileW(b->info_path.c_str());
}

}  // namespace

extern "C" KILN_EXPORT KilnResult KILN_CALL kiln_plugin_main(const KilnApi* api, KilnOwner owner, KilnPluginInfo* info) {
    if (!api || api->abi_version != KILN_ABI_VERSION || api->size < offsetof(KilnApi, session) + sizeof(void*))
        return KILN_ERR_UNAVAILABLE;
    g_api = api;
    g_owner = owner;
    g_side = api->side();
    info->id = KilnStr{kId, std::strlen(kId)};
    info->version = KilnStr{kVersion, std::strlen(kVersion)};

    // The switch: kiln.json's "developer_debugging" and the marker file. Both, or nothing at all happens.
    std::string text;
    const std::wstring kiln_json = folder(KILN_PATH_KILN) + L"kiln.json";
    const bool have_json = !kiln_json.empty() && read_text_file(kiln_json, 4u << 20, &text) == 1;
    g_switch.developer_debugging = developer_debugging_from(have_json ? &text : nullptr, g_side == KILN_SIDE_CLIENT);
    const std::wstring control = folder(KILN_PATH_CONTROL);
    g_switch.marker = !control.empty() && exists(control + L"devbridge.on");
    if (!g_switch.on()) say(KILN_LOG_INFO, why_off(g_switch));
    // on_ready is asked for in both cases: off, it only says why through kiln.caps and starts nothing
    if (info->size >= offsetof(KilnPluginInfo, on_ready) + sizeof(void*)) info->on_ready = &on_ready;
    if (info->size >= offsetof(KilnPluginInfo, on_unload) + sizeof(void*)) info->on_unload = &on_unload;
    return KILN_OK;
}
