// SPDX-License-Identifier: MIT
#pragma once
// The dev bridge's commands (docs/kiln/devbridge.md), apart from any transport; the shape of EMF's core/bridge/service.h
// (MIT, EMF contributors) with the commands this plugin has: hello, state, wait, log, mods, console, quit. The pipe server
// hands it each client's lines and sends what it answers. Everything it reads comes through Sources, so tests run it
// against fakes. Lines may arrive on one thread while answers come back on others (the console runner's worker); it is
// thread-safe, and it never calls a source while holding its own lock.
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "log_ring.h"

namespace kiln::devbridge {

using ClientId = uint64_t;

// The machine-readable "code" of an error reply.
namespace code {
constexpr const char* kTimeout = "timeout";
constexpr const char* kBusy = "busy";
constexpr const char* kUnavailable = "unavailable";
constexpr const char* kBadRequest = "bad_request";
constexpr const char* kUnknownCommand = "unknown_command";
constexpr const char* kRefused = "refused";
}  // namespace code

// A source's "no": an error code and plain words. Empty error = accepted.
struct Refusal {
    std::string code;
    std::string error;
    bool refused() const { return !error.empty(); }
};

// hello's values. EMF's field names are kept where a counterpart exists: "emf" carries Kiln's version, "api" the ABI
// version, "game_build" the exe's identity ("sha256:<16 hex>", "unknown" when Kiln gave none).
struct HelloInfo {
    std::string kiln_version;
    std::string bridge_version;
    uint32_t api_version = 0;
    std::string exe_sha256;  // full hex, "" = unknown
    bool verified = false;
    bool hooks_enabled = false;
    bool dedicated = false;  // enshrouded_server.exe
    uint32_t pid = 0;
};

// What the console runner reports for one command. status: ran | unknown | refused | needs_world | crashed, or "timeout"
// (the world did not answer in time: an error reply with what there is).
struct ConsoleResult {
    std::string status;
    bool ok = false;           // the command ran to its end without an error (status "ran")
    bool running = false;      // its handler had not finished when the result was written
    std::string error;         // the command's own words, or why it did not run
    std::vector<std::string> lines;
    bool truncated = false;
};

struct Sources {
    HelloInfo hello;
    std::function<uint64_t()> now_ms;
    // Runs `text` as a console line: done(result) once, from any thread, now or later; the runner keeps its own deadline
    // (timeout_ms) and answers "timeout" at it.
    std::function<void(const std::string& text, uint32_t timeout_ms, std::function<void(ConsoleResult)> done)> console;
    // One state snapshot: done(<JSON object>) once, now or later; never called back means "timed out".
    std::function<void(std::function<void(std::string)> done)> state;
    std::function<std::string()> mods;  // the answer's members: "mods":[...] and more, without braces
    LogRing* log = nullptr;             // the log ring (null: log and wait for log are refused)
    std::function<bool()> world_running;
    std::function<bool()> player_exists;
    // Asks the game to close (after this request's reply went out), or why not.
    std::function<Refusal()> quit;
};

struct Output {
    // A finished JSON line for one client (no newline). Droppable lines (pushed events) may be dropped when the client
    // reads too slowly; replies are not.
    std::function<void(ClientId, std::string line, bool droppable)> send;
    std::function<void(ClientId)> disconnect;
};

constexpr size_t kMaxPendingPerClient = 8;  // requests waiting for an answer; console lines the world has not run
constexpr uint32_t kConsoleBackstopMs = 5000;  // the runner answers at its own deadline; the service waits this much longer

class Service {
public:
    Service(Sources sources, Output output);
    ~Service();
    Service(const Service&) = delete;
    Service& operator=(const Service&) = delete;

    void on_connect(ClientId c);
    void on_line(ClientId c, std::string_view line);  // one line from the client, without its newline
    void on_too_long(ClientId c);                     // the client sent a line over kMaxLineIn (dropped)
    void on_disconnect(ClientId c);
    // Timeouts, waits and log following. Call often (the pipe thread: every 50 ms and on wake-ups).
    void poll();
    size_t clients() const;

    struct Impl;

private:
    std::shared_ptr<Impl> impl_;  // answers that come back late hold it weakly
};

// The commands, for hello and the error for an unknown one.
const std::vector<std::string>& command_names();

}  // namespace kiln::devbridge
