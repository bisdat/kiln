// SPDX-License-Identifier: MIT
#include "tracker.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <sstream>
#include <thread>

#include "nlohmann/json.hpp"

namespace kspawn::tracker {
namespace {

using json = nlohmann::ordered_json;

std::mutex g_mu;
std::vector<Record> g_records;
std::filesystem::path g_file;
std::string g_key, g_save;
uint64_t g_next = 1;
bool g_open = false;

// ---- the sidecar's own thread (0.2.0-dev.29.17) ----
// The tracker changes on the server world's tick (a spawn, a destroy, a refresh, the world's first save), and each
// change used to write the sidecar there: create a .tmp, write, MoveFileEx with write-through. On a busy hard disk
// that took 2.3 s once (a player's world, the first save's rekey: the whole world stood still). The tick now only
// renders the JSON; this thread puts it on disk. A file's newer text replaces one still waiting (the last one wins);
// a removal (rekey: the old sidecar) runs after the writes queued before it.
struct DiskJob {
    std::filesystem::path file;
    std::string text;
    bool remove = false;
    bool now = false;  // not paced: a world's close, the world's first save (rekey), an explicit save
};
// Never destroyed: the thread may still wait on them when the process ends (destroying a condition variable a thread
// waits on blocks, or worse).
// Paced (0.2.0-dev.32.37, the owner's hosted world under Wine): a creature spawned every 125 ms by the console rewrote the
// sidecar back to back, each write a create and a rename over the old file that took 1.7 s on a busy disk. Under Wine
// both are done by wineserver, one request at a time, and the world's tick waited for it at its next request of its own
// (a GC's thread suspension): "kiln console took 1685 ms in Pre" while this thread wrote. A write now comes no sooner
// than gap after the last one ended (at least min_gap, four times the last write's time on a slow disk, at most 30 s);
// newer texts replace the waiting one meanwhile. A removal is never held, nor a write marked now (a world's close, the
// world's first save, save_now); flush (a world's open, the process exit) ends the wait at once.
// What a crash (or a kill, which runs no on_unload) can lose: the records of the last gap, at most max(2 s, 4 x the last
// write's time) capped at 30 s, plus the write in flight (before the pace: the write in flight and the one queued
// behind it). A clean exit and a world's close always write the newest text.
struct DiskState {
    std::mutex mu;
    std::condition_variable cv, idle;
    std::deque<DiskJob> q;
    bool busy = false, thread = false;
    int hurry = 0;                                 // flush waits: the paced write goes now
    std::chrono::steady_clock::time_point next{};  // no write before this (the pace)
    std::chrono::milliseconds min_gap{2000};
};
DiskState& disk() {
    static DiskState* d = new DiskState;
    return *d;
}
std::atomic<SlowDiskFn> g_slow_disk{nullptr};

bool write_atomic(const std::filesystem::path& file, const std::string& text) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::filesystem::path tmp = file;
    tmp += L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f << text;
        if (!f) return false;
    }
    return MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

double run_disk_job(const DiskJob& j) {
    const auto t0 = std::chrono::steady_clock::now();
    if (j.remove) {
        std::error_code ec;
        std::filesystem::remove(j.file, ec);
    } else {
        write_atomic(j.file, j.text);
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (SlowDiskFn fn = g_slow_disk.load(); ms > 1000.0 && fn) fn(j.remove ? "removing the old sidecar" : "writing the sidecar", ms);
    return ms;
}

// Under disk().mu, after a write that took ms: when the next one may start.
void pace_after(double ms) {
    using namespace std::chrono;
    auto gap = std::max<milliseconds>(disk().min_gap, milliseconds(static_cast<int64_t>(ms * 4)));
    disk().next = steady_clock::now() + std::min<milliseconds>(gap, milliseconds(30000));
}

void disk_loop() {
    for (;;) {
        DiskJob j;
        {
            std::unique_lock lock(disk().mu);
            for (;;) {
                disk().cv.wait(lock, [] { return !disk().q.empty(); });
                // a removal or an unpaced write anywhere in the queue takes what is before it along (the order stays)
                const bool urgent = std::any_of(disk().q.begin(), disk().q.end(), [](const DiskJob& k) { return k.remove || k.now; });
                if (urgent || disk().hurry > 0 || std::chrono::steady_clock::now() >= disk().next) break;
                disk().cv.wait_until(lock, disk().next);  // newer texts replace the waiting one (queue_disk)
            }
            j = std::move(disk().q.front());
            disk().q.pop_front();
            disk().busy = true;
        }
        double ms = 0;
        try {
            ms = run_disk_job(j);
        } catch (...) {
        }
        std::lock_guard lock(disk().mu);
        if (!j.remove) pace_after(ms);
        disk().busy = false;
        if (disk().q.empty()) disk().idle.notify_all();
    }
}

void queue_disk(DiskJob j) {
    {
        std::lock_guard lock(disk().mu);
        if (!j.remove)  // the newest waiting write of this file, unless its removal waits behind it
            for (auto it = disk().q.rbegin(); it != disk().q.rend(); ++it) {
                if (it->file != j.file) continue;
                if (it->remove) break;
                it->text = std::move(j.text);
                it->now = it->now || j.now;
                if (it->now) disk().cv.notify_one();  // a paced wait ends for it
                return;
            }
        disk().q.push_back(std::move(j));
        if (!disk().thread) {
            try {
                std::thread(disk_loop).detach();  // lives as long as the process (never joined)
                disk().thread = true;
            } catch (...) {
            }
        }
    }
    if (disk().thread) {
        disk().cv.notify_one();
        return;
    }
    // no thread (it could not start): as before 0.2.0-dev.29.17, on the caller
    for (;;) {
        DiskJob k;
        {
            std::lock_guard lock(disk().mu);
            if (disk().q.empty()) return;
            k = std::move(disk().q.front());
            disk().q.pop_front();
        }
        run_disk_job(k);
    }
}

json to_json(const Record& r) {
    json j;
    j["serial"] = r.serial;
    j["template"] = r.tmpl.text();
    j["name"] = r.name;
    j["spawn_time"] = r.spawn_time;
    j["pos"] = {r.pos[0], r.pos[1], r.pos[2]};
    j["spawn_pos"] = {r.spawn_pos[0], r.spawn_pos[1], r.spawn_pos[2]};
    j["spawned"] = r.spawned_unix;
    j["flags"] = r.flags;
    j["tag"] = r.tag;
    j["origin"] = r.origin;
    j["missed_sessions"] = r.missed_sessions;
    j["last_entity"] = r.entity;  // informational: ids change after a restart
    return j;
}

bool from_json(const json& j, Record* r) {
    try {
        r->serial = j.at("serial").get<uint64_t>();
        if (!Guid::parse(j.at("template").get<std::string>(), &r->tmpl)) return false;
        r->name = j.value("name", "");
        r->spawn_time = j.value("spawn_time", int64_t{0});
        const auto& p = j.at("pos");
        const auto& sp = j.contains("spawn_pos") ? j["spawn_pos"] : p;
        for (int i = 0; i < 3; ++i) {
            r->pos[i] = p.at(i).get<double>();
            r->spawn_pos[i] = sp.at(i).get<double>();
        }
        r->spawned_unix = j.value("spawned", int64_t{0});
        r->flags = j.value("flags", 0u);
        r->tag = j.value("tag", "");
        r->origin = j.value("origin", "");
        r->missed_sessions = j.value("missed_sessions", 0u);
        r->entity = 0;
        r->live = false;
        return true;
    } catch (...) {
        return false;
    }
}

void write_locked(bool now = false) {
    if (!g_open || g_file.empty()) return;
    json doc;
    doc["format"] = 1;
    doc["comment"] = "Entities Kiln spawned in this world (kiln.spawn). Remove them with Spawn.CleanupTracked / the "
                     "admin cleanup; do not edit while the server runs.";
    doc["world"] = g_key;
    doc["save"] = g_save;
    doc["next_serial"] = g_next;
    json list = json::array();
    for (const Record& r : g_records) list.push_back(to_json(r));
    doc["entities"] = std::move(list);
    queue_disk({g_file, doc.dump(1, '\t', false, json::error_handler_t::replace) + "\n", false, now});
}

}  // namespace

void open(const std::filesystem::path& file, const std::string& world_key, const std::string& save_file) {
    flush(5000);  // the last world's sidecar first (a world opened again reads what was written)
    std::lock_guard lock(g_mu);
    g_file = file;
    g_key = world_key;
    g_save = save_file;
    g_records.clear();
    g_next = 1;
    std::ifstream f(file, std::ios::binary);
    if (f) {
        try {
            std::stringstream ss;
            ss << f.rdbuf();
            const json doc = json::parse(ss.str());
            g_next = doc.value("next_serial", uint64_t{1});
            for (const auto& j : doc.value("entities", json::array())) {
                Record r;
                if (from_json(j, &r)) {
                    g_records.push_back(std::move(r));
                    if (g_records.back().serial >= g_next) g_next = g_records.back().serial + 1;
                }
            }
        } catch (...) {
            // A broken sidecar is kept aside, never overwritten silently.
            std::filesystem::path bad = file;
            bad += L".broken";
            std::error_code ec;
            std::filesystem::copy_file(file, bad, std::filesystem::copy_options::overwrite_existing, ec);
        }
    }
    g_open = true;
}

void rekey(const std::filesystem::path& file, const std::string& world_key, const std::string& save_file) {
    std::lock_guard lock(g_mu);
    const std::filesystem::path old = g_file;
    g_file = file;
    g_key = world_key;
    g_save = save_file;
    write_locked(true);  // not paced: the old sidecar's removal waits behind it
    if (!old.empty() && old != file) queue_disk({old, {}, true});  // after the new sidecar is written
}

bool opened() {
    std::lock_guard lock(g_mu);
    return g_open;
}

std::string world_key() {
    std::lock_guard lock(g_mu);
    return g_key;
}

std::filesystem::path file() {
    std::lock_guard lock(g_mu);
    return g_file;
}

uint64_t next_serial() {
    std::lock_guard lock(g_mu);
    return g_next++;
}

void add(Record r) {
    std::lock_guard lock(g_mu);  // (all writers run on the tick thread; the lock is for readers elsewhere)
    g_records.push_back(std::move(r));
    write_locked();
}

bool remove_entity(uint32_t id) {
    std::lock_guard lock(g_mu);
    for (auto it = g_records.begin(); it != g_records.end(); ++it) {
        if (it->live && it->entity == id) {
            g_records.erase(it);
            write_locked();
            return true;
        }
    }
    return false;
}

void remove_serial(uint64_t serial) {
    std::lock_guard lock(g_mu);
    std::erase_if(g_records, [&](const Record& r) { return r.serial == serial; });
    write_locked();
}

std::vector<Record> snapshot() {
    std::lock_guard lock(g_mu);
    return g_records;
}

bool find_live(uint32_t id, Record* out) {
    std::lock_guard lock(g_mu);
    for (const Record& r : g_records)
        if (r.live && r.entity == id) return *out = r, true;
    return false;
}

size_t count() {
    std::lock_guard lock(g_mu);
    return g_records.size();
}

bool at(size_t i, Record* out) {
    std::lock_guard lock(g_mu);
    if (i >= g_records.size()) return false;
    *out = g_records[i];
    return true;
}

void replace(std::vector<Record>&& list, bool dirty) {
    std::lock_guard lock(g_mu);
    g_records = std::move(list);
    if (dirty) write_locked();
}

void save_now() {
    std::lock_guard lock(g_mu);
    write_locked(true);
}

bool flush(uint64_t timeout_ms) {
    std::unique_lock lock(disk().mu);
    ++disk().hurry;  // a paced write goes now
    disk().cv.notify_all();
    const bool done =
        disk().idle.wait_for(lock, std::chrono::milliseconds(timeout_ms), [] { return disk().q.empty() && !disk().busy; });
    --disk().hurry;
    return done;
}

void set_write_gap_ms(uint64_t ms) {
    std::lock_guard lock(disk().mu);
    disk().min_gap = std::chrono::milliseconds(ms);
    disk().next = {};
    disk().cv.notify_all();
}

uint64_t write_gap_ms() {
    std::lock_guard lock(disk().mu);
    return static_cast<uint64_t>(disk().min_gap.count());
}

void on_slow_disk(SlowDiskFn fn) { g_slow_disk = fn; }

}  // namespace kspawn::tracker
