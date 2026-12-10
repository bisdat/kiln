// SPDX-License-Identifier: MIT
// kiln.items.client (native/core/abi/services/kiln_items_client.h, since 0.2.0-dev.32.13): the pure part of the moves,
// host-tested (tests/client_items_test.cpp, tests/client_items_logic_test.sh): the UI command's layout check, the command
// id looked up in UiDispatch's jump tables, the command a move becomes, the move's own rules, and the queue with its pacing.
// client_items.cpp reads the game's memory and calls the game; every game value here comes from it (sigdb captures and
// kiln.types by name), none is compiled in.
//
// Credit: the command, its fields and the pacing are GreeneyeDS's findings (MIT, enshrouded-quick-deposit src/client.cpp:
// kCmd*, Send, the deposit and split builders; config.h delayMs).
#pragma once
#include <cstdint>
#include <cstring>
#include <deque>

#include "../../core/abi/services/kiln_items_client.h"

namespace kitems::client_moves {

// The buffer Kiln builds a command in: zeroed, 16-aligned, larger than every captured field (layout_ok).
constexpr uint32_t kBuffer = 64;  // kiln-game-value: not a game value: Kiln's own command buffer

// Where the UI command's fields are (sigdb clientitems/cmd.*: UiDispatch's transfer case reads them). Byte 0 is the
// command id, which the dispatcher switches on.
struct CommandLayout {
    int64_t target = -1, target_slot = -1, source = -1, source_slot = -1, type = -1, amount = -1, flag_index = -1,
            flag_on = -1;
};

// Every field inside the buffer and past the id, none over another. The widths are the case's own loads (dword, qword,
// byte, word), which the sigdb pattern pins.
inline bool layout_ok(const CommandLayout& l) {
    struct F {
        int64_t at, width;
    };
    const F f[] = {{l.target, 4}, {l.target_slot, 8}, {l.source, 4}, {l.source_slot, 8},
                   {l.type, 1},   {l.amount, 2},      {l.flag_index, 1}, {l.flag_on, 1}};
    constexpr int n = sizeof f / sizeof f[0];
    for (int i = 0; i < n; ++i) {
        if (f[i].at < 1 || f[i].at + f[i].width > kBuffer) return false;
        for (int k = 0; k < i; ++k)
            if (f[i].at < f[k].at + f[k].width && f[k].at < f[i].at + f[i].width) return false;
    }
    return true;
}

// UiDispatch: `dec eax` on the command's first byte, then index[id - 1] picks a case, cases[that] is the case's
// image-relative address. The transfer case's command id is the lowest id (1..count) that reaches `case_rva`; 0 when
// none does (or a table index runs past `cases`).
inline uint32_t command_of(const uint8_t* index, uint32_t count, const uint32_t* cases, uint32_t case_count,
                           uint32_t case_rva) {
    for (uint32_t i = 0; i < count; ++i) {
        if (index[i] >= case_count) return 0;
        if (cases[index[i]] == case_rva) return i + 1;
    }
    return 0;
}

// The game's values a move needs, from kiln.types by name (client_items.cpp ensure_checked): the action type of each
// KILN_ITEMS_CLIENT_AMOUNT_*, and the flag's bit of each KILN_ITEMS_CLIENT_FLAG_* (-1: not on this build).
struct GameValues {
    int amount[5] = {-1, -1, -1, -1, -1};
    int flag[6] = {-1, -1, -1, -1, -1, -1};  // [0] (FLAG_NONE) stays -1
};

// Where the UI equip command's fields are (sigdb clientitems/equip_cmd.*: UiDispatch's equip case reads them). Byte 0
// is the command id, which the dispatcher switches on.
struct EquipCommandLayout {
    int64_t slot = -1, eq_slot = -1;
};

// Every equip field inside the buffer and past the id, none over another (qword slot, byte equipmentSlot).
inline bool equip_layout_ok(const EquipCommandLayout& l) {
    const int64_t at[2] = {l.slot, l.eq_slot};
    const int64_t w[2] = {8, 1};
    for (int i = 0; i < 2; ++i) {
        if (at[i] < 1 || at[i] + w[i] > kBuffer) return false;
        for (int k = 0; k < i; ++k)
            if (at[i] < at[k] + w[k] && at[k] < at[i] + w[i]) return false;
    }
    return true;
}

// The game's keen::EquipmentSlot byte values for KILN_ITEMS_CLIENT_EQUIP_* (0..19), from kiln.types by name.
struct EquipGameValues {
    int slots[KILN_ITEMS_CLIENT_EQUIP_COUNT] = {
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    };
};

constexpr uint64_t kSlotBits = 0xFFFFFFFFFFull;  // KILN_SLOT_ID: entity in bits 0-31, the index in 32-39

// A move's own rules (the header's "Refusals of submit": the record's size and the fields). KILN_OK or
// KILN_ERR_INVALID_ARGUMENT.
inline KilnResult check(const KilnItemsClientMove& m) {
    if (m.size != sizeof(KilnItemsClientMove)) return KILN_ERR_INVALID_ARGUMENT;
    if (m.amount > KILN_ITEMS_CLIENT_AMOUNT_DESTROY || m.flag > KILN_ITEMS_CLIENT_FLAG_GIFTING)
        return KILN_ERR_INVALID_ARGUMENT;
    if (m.amount == KILN_ITEMS_CLIENT_AMOUNT_COUNT ? (m.count == 0 || m.count > 0xFFFFu) : m.count != 0)
        return KILN_ERR_INVALID_ARGUMENT;
    if ((m.source == 0 && m.source_slot == 0) || (m.target == 0 && m.target_slot == 0)) return KILN_ERR_INVALID_ARGUMENT;
    for (const KilnSlotId s : {m.source_slot, m.target_slot})
        if (s != 0 && ((s & ~kSlotBits) != 0 || (s & 0xFFFFFFFFull) == 0)) return KILN_ERR_INVALID_ARGUMENT;
    return KILN_OK;
}

// An equip's own rules (the header's rules: size, zeroed reserved fields, valid EquipmentSlot, valid KilnSlotId).
inline KilnResult check(const KilnItemsClientEquip& e) {
    if (e.size != sizeof(KilnItemsClientEquip)) return KILN_ERR_INVALID_ARGUMENT;
    if (e.reserved != 0 || e.reserved2 != 0) return KILN_ERR_INVALID_ARGUMENT;
    if (e.slot >= KILN_ITEMS_CLIENT_EQUIP_COUNT) return KILN_ERR_INVALID_ARGUMENT;
    if (e.from == 0 || (e.from & ~kSlotBits) != 0 || (e.from & 0xFFFFFFFFull) == 0 ||
        ((e.from >> 32) & 0xFFu) > 7u)
        return KILN_ERR_INVALID_ARGUMENT;
    return KILN_OK;
}

// The command a checked move becomes, as Quick Deposit builds it: zeroed, the id at byte 0, the entities and slots, the
// action type and amount, and the flag (its bit index and "on") when it has one. False: a value this build does not name.
inline bool encode(const CommandLayout& l, uint8_t command, const GameValues& g, const KilnItemsClientMove& m,
                   uint8_t* buf) {
    std::memset(buf, 0, kBuffer);
    const int type = g.amount[m.amount];
    const int bit = m.flag ? g.flag[m.flag] : -1;
    if (!command || type < 0 || type > 0xFF || (m.flag && (bit < 0 || bit > 7))) return false;
    buf[0] = command;
    std::memcpy(buf + l.target, &m.target, 4);
    std::memcpy(buf + l.target_slot, &m.target_slot, 8);
    std::memcpy(buf + l.source, &m.source, 4);
    std::memcpy(buf + l.source_slot, &m.source_slot, 8);
    buf[l.type] = static_cast<uint8_t>(type);
    const uint16_t count = static_cast<uint16_t>(m.amount == KILN_ITEMS_CLIENT_AMOUNT_COUNT ? m.count : 0);
    std::memcpy(buf + l.amount, &count, 2);
    if (m.flag) {
        buf[l.flag_index] = static_cast<uint8_t>(bit);
        buf[l.flag_on] = 1;
    }
    return true;
}

// The command a checked equip becomes: zeroed, equip command id at byte 0, 8-byte KilnSlotId, 1-byte EquipmentSlot.
inline bool encode(const EquipCommandLayout& l, uint8_t command, const EquipGameValues& g,
                   const KilnItemsClientEquip& e, uint8_t* buf) {
    std::memset(buf, 0, kBuffer);
    if (!command || !equip_layout_ok(l) || e.slot >= KILN_ITEMS_CLIENT_EQUIP_COUNT) return false;
    const int eq = g.slots[e.slot];
    if (eq < 0 || eq > 0xFF) return false;
    buf[0] = command;
    std::memcpy(buf + l.slot, &e.from, 8);
    buf[l.eq_slot] = static_cast<uint8_t>(eq);
    return true;
}

enum class EntryKind : uint8_t { Move = 0, Equip = 1 };

// One move or equip in the queue or among the finished ones.
struct Entry {
    uint32_t id = 0;
    KilnOwner owner = 0;
    uint64_t session = 0;  // the client session it was queued for
    uint64_t at_ms = 0;    // submitted
    uint64_t step = 0;     // SENT: the client step
    uint32_t state = KILN_ITEMS_CLIENT_MOVE_QUEUED;
    EntryKind kind = EntryKind::Move;
    KilnItemsClientMove move{};
    KilnItemsClientEquip equip{};
};

// The queue: FIFO, all owners; at most one command in flight (taken, not yet finished); the finished ones kept for status.
// Not thread-safe: client_items.cpp holds its lock around every call.
class Queue {
public:
    // KILN_OK with *id, or KILN_ITEMS_CLIENT_ERR_BUSY.
    KilnResult add(KilnOwner owner, uint64_t session, const KilnItemsClientMove& m, uint64_t now, uint32_t* id) {
        Entry e;
        e.kind = EntryKind::Move;
        e.move = m;
        return add_entry(owner, session, e, now, id);
    }

    KilnResult add_equip(KilnOwner owner, uint64_t session, const KilnItemsClientEquip& eq, uint64_t now, uint32_t* id) {
        Entry e;
        e.kind = EntryKind::Equip;
        e.equip = eq;
        return add_entry(owner, session, e, now, id);
    }

    // Moves queued past KILN_ITEMS_CLIENT_QUEUE_MS end TIMEOUT.
    void expire(uint64_t now) {
        while (!queued_.empty() && now >= queued_.front().at_ms &&
               now - queued_.front().at_ms >= KILN_ITEMS_CLIENT_QUEUE_MS) {
            Entry e = queued_.front();
            queued_.pop_front();
            finish(e, KILN_ITEMS_CLIENT_MOVE_TIMEOUT, 0);
        }
    }

    // Whether the pacing lets a move go at `now` in client step `step`.
    bool paced(uint64_t now, uint64_t step) const {
        return !any_sent_ || (now >= last_ms_ && now - last_ms_ >= KILN_ITEMS_CLIENT_GAP_MS &&
                              step >= last_step_ + KILN_ITEMS_CLIENT_GAP_STEPS);
    }

    // Takes the next move when one is queued, none is in flight and the pacing allows; it is in flight until finish().
    bool take(uint64_t now, uint64_t step, Entry* out) {
        expire(now);
        if (in_flight_ || queued_.empty() || !paced(now, step)) return false;
        *out = queued_.front();
        queued_.pop_front();
        flight_ = *out;
        in_flight_ = true;
        return true;
    }

    // Ends a move (the one in flight, or one taken off the queue here). SENT also moves the pacing on.
    void finish(const Entry& taken, uint32_t state, uint64_t step, uint64_t now = 0) {
        Entry e = taken;
        e.state = state;
        e.step = state == KILN_ITEMS_CLIENT_MOVE_SENT ? step : 0;
        if (in_flight_ && flight_.id == e.id) in_flight_ = false;
        if (state == KILN_ITEMS_CLIENT_MOVE_SENT) {
            any_sent_ = true;
            last_ms_ = now;
            last_step_ = step;
        }
        done_.push_back(e);
        while (done_.size() > KILN_ITEMS_CLIENT_MAX_KEPT) done_.pop_front();
    }

    // Every queued move (of `owner`, or all with 0) ends `state`; the one in flight ends when its sender finishes it.
    uint32_t drop(uint32_t state, KilnOwner owner = 0) {
        uint32_t n = 0;
        for (auto it = queued_.begin(); it != queued_.end();) {
            if (owner && it->owner != owner) {
                ++it;
                continue;
            }
            Entry e = *it;
            it = queued_.erase(it);
            finish(e, state, 0);
            ++n;
        }
        return n;
    }

    uint32_t drop_kind(EntryKind kind, uint32_t state) {
        uint32_t n = 0;
        for (auto it = queued_.begin(); it != queued_.end();) {
            if (it->kind != kind) {
                ++it;
                continue;
            }
            Entry e = *it;
            it = queued_.erase(it);
            finish(e, state, 0);
            ++n;
        }
        return n;
    }

    // 1 when the caller's move or equip was queued (now CANCELLED).
    uint32_t cancel(KilnOwner owner, uint32_t id) {
        for (auto it = queued_.begin(); it != queued_.end(); ++it)
            if (it->id == id && it->owner == owner) {
                Entry e = *it;
                queued_.erase(it);
                finish(e, KILN_ITEMS_CLIENT_MOVE_CANCELLED, 0);
                return 1;
            }
        return 0;
    }

    // The caller's move: queued, in flight (still QUEUED) or finished; false when it is not kept (UNKNOWN).
    bool find(KilnOwner owner, uint32_t id, Entry* out) const {
        auto mine = [&](const Entry& e) { return e.id == id && e.owner == owner; };
        const Entry* hit = in_flight_ && mine(flight_) ? &flight_ : nullptr;
        for (auto it = queued_.begin(); !hit && it != queued_.end(); ++it)
            if (mine(*it)) hit = &*it;
        for (auto it = done_.rbegin(); !hit && it != done_.rend(); ++it)
            if (mine(*it)) hit = &*it;
        if (hit) *out = *hit;
        return hit != nullptr;
    }

    uint32_t queued() const { return static_cast<uint32_t>(queued_.size()) + (in_flight_ ? 1u : 0u); }
    uint32_t queued_moves() const { return queued_of(EntryKind::Move); }
    uint32_t queued_equips() const { return queued_of(EntryKind::Equip); }

private:
    KilnResult add_entry(KilnOwner owner, uint64_t session, Entry e, uint64_t now, uint32_t* id) {
        expire(now);
        if (queued() >= KILN_ITEMS_CLIENT_MAX_QUEUED) return KILN_ITEMS_CLIENT_ERR_BUSY;
        e.id = next_id_++;
        if (!next_id_) next_id_ = 1;  // ids never 0
        e.owner = owner;
        e.session = session;
        e.at_ms = now;
        queued_.push_back(e);
        *id = e.id;
        return KILN_OK;
    }

    uint32_t queued_of(EntryKind kind) const {
        uint32_t n = (in_flight_ && flight_.kind == kind) ? 1u : 0u;
        for (const Entry& e : queued_)
            if (e.kind == kind) ++n;
        return n;
    }

    std::deque<Entry> queued_, done_;
    Entry flight_{};
    bool in_flight_ = false, any_sent_ = false;
    uint32_t next_id_ = 1;
    uint64_t last_ms_ = 0, last_step_ = 0;
};

// Client pointers read by client_of(): host.client -> direct world, input object, input.world.
struct ClientWorldPtrs {
    uintptr_t client = 0;
    uintptr_t world = 0;
    uintptr_t input = 0;
    uintptr_t input_world = 0;
};

enum class WorldCheck : uint8_t {
    Ok = 0,
    NoClientWorld,  // client == 0 || world == 0: not ready / tearing down (drop without latching off)
    NoInputWorld,   // input == 0 || input_world == 0: input object detached / tearing down (drop without latching off)
    Mismatch,       // both worlds non-zero, but at least one differs from Kiln's client world
};

struct WorldValidation {
    WorldCheck result = WorldCheck::Ok;
    bool should_latch = false;
    const char* detail = "";
};

// Validates [client + client.world] and [[client + client.input] + input.world] against kiln_world before dispatching.
// A mismatch before any valid match latches moves/equips off (wrong sigdb offset); once verified on this process,
// a mismatch (such as a world transition race) drops only the affected entry without permanently latching off.
inline WorldValidation validate_client_world(const ClientWorldPtrs& p, uintptr_t kiln_world, bool world_verified,
                                             bool is_equip) {
    if (!p.client || !p.world) {
        return {WorldCheck::NoClientWorld, false,
                is_equip ? "an equip was dropped: the game client had no world when it was due"
                         : "a move was dropped: the game client had no world when it was due"};
    }
    if (!p.input || !p.input_world) {
        return {WorldCheck::NoInputWorld, false,
                is_equip ? "an equip was dropped: the game client had no input world when it was due"
                         : "a move was dropped: the game client had no input world when it was due"};
    }
    if (p.world != kiln_world && p.input_world != kiln_world) {
        return {WorldCheck::Mismatch, !world_verified,
                "the game client's world (clientitems/app.client_host, host.client, client.world, client.input, input.world) is not Kiln's client world"};
    }
    if (p.world != kiln_world) {
        return {WorldCheck::Mismatch, !world_verified,
                "the game client's direct world (clientitems/client.world) is not Kiln's client world"};
    }
    if (p.input_world != kiln_world) {
        return {WorldCheck::Mismatch, !world_verified,
                "the game client's input world (clientitems/client.input, input.world) is not Kiln's client world"};
    }
    return {WorldCheck::Ok, false, ""};
}

}  // namespace kitems::client_moves
