// SPDX-License-Identifier: MIT
// kiln.combat.modattr: mods' own attributes, the portable core (no Windows headers; tests/modattr_test.cpp runs it on
// the host, with sanitizers and TSan). The service glue is modattr.cpp; the ABI is kiln_combat_modattr.h.
//
// Why a Kiln store (SPIKE.md, route H): the game's six attribute natives hash the AttributeReference GUID when they run
// (server 0x41550) and answer "Ok, nothing applied" for an id their registry lacks. A Before attachment on each answers
// for mod ids only, with the game's own semantics, here:
//  - ApplyChange (0x17f790): a nonzero valueStorage is reverted first; new = old op value; valueStorage = |new - old|,
//    valueStorageSign = new > old; answer Ok, value 1.
//  - RevertChange (0x18e1d0): value -= delta (sign) or += delta; answer Ok, value 1. Unlike the game, the storage is
//    then zeroed, so a second revert (or a later ApplyChange at the site) does not take the delta back twice.
//  - ChangeAttribute (0x183ed0): scratch = old; value = old op value; answer Ok, value 1.
//  - SetAttribute (0x18e810): value = v; answer Ok, value 1.
//  - FetchAttribute / FetchOptionalAttribute (0x184df0 / 0x185770): out = value; answer Ok, value 1.
// A write to the root id acts on the Adder slot; a read of the root is the effective value.
//
// Values are kept as deltas from the defaults (Base - default, Multiplier - 1, Adder), so a zeroed cell is "no value of
// its own" and a redefinition with a new default moves every entity's Base with it.
#pragma once
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <vector>

namespace kc::modattr {

constexpr uint32_t kMax = 256;          // KILN_MODATTR_MAX
constexpr uint32_t kEntities = 4096;    // KILN_MODATTR_ENTITIES
constexpr uint32_t kMapCap = 8192;      // entity map capacity (power of two, 2 x kEntities)
constexpr uint32_t kIdCap = 2048;       // id map capacity (power of two, 2 x 4 x kMax)
constexpr uint32_t kPlayerMax = 1023;   // a player's entity is its slot + 1

enum Slot : uint32_t { kRoot = 0, kBase = 1, kMult = 2, kAdder = 3 };
enum Flag : uint32_t { kWhole = 1, kFormula = 2, kReplicated = 4 };
enum Op : uint32_t { kAdd = 0, kSub = 1, kMul = 2, kDiv = 3, kSet = 4 };

// impact type hashes (FNV-1a-32 of the type names) and the ImpactVariable layout (24 bytes: name, configId, type,
// u16 size, u16 offsetInBytes, BlobString dbgName)
constexpr uint32_t kTypeF32 = 0xe89f7410u, kTypeS32 = 0x9859f31eu, kTypeU32 = 0x32940becu, kTypeBool = 0xc894953du;
constexpr uint32_t kTypeAttrRef = 0xb8172c5cu, kTypeEntity = 0x737c8f86u, kTypeMathOp = 0x02484651u;
// The layout kiln.combat reads keen::ImpactVariable by: reflected per build at on_ready (modattr.cpp, kiln.types: its size,
// "type", "size", "offsetInBytes"); the natives' handler is not attached without it. These defaults are for the host tests.
struct VarLayout {
    uint32_t stride = 24, type = 8, size = 0x0c, offset = 0x0e;  // kiln-game-value: kiln.types keen::ImpactVariable (modattr.cpp reflect_layout; these are the host tests' defaults)
};

// the natives (hash = FNV-1a-32 of the node name)
enum Native : uint32_t { kApply = 0, kRevert, kChange, kSetAttr, kFetch, kFetchOpt, kNatives };
constexpr uint32_t kNativeHash[kNatives] = {0x798388dfu, 0xe41652a7u, 0x044e4187u, 0x93853d29u, 0xdb35d7c9u, 0xa385dcb9u};
constexpr const char* kNativeName[kNatives] = {"applyAttributeValue", "revertApplyAttributeValue", "changeAttributeValue",
                                               "setAttribute", "fetchAttribute", "fetchOptionalAttribute"};

inline uint32_t fnv(const uint8_t* b, size_t n) {
    uint32_t h = 0x811c9dc5u;
    for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 0x01000193u;
    return h;
}
// The game's AttributeReference -> id (0x41550): FNV-1a-32 of the 16 bytes, 0 for the empty GUID.
inline uint32_t attr_id(const uint8_t* guid) {
    for (int i = 0; i < 16; ++i)
        if (guid[i]) return fnv(guid, 16);
    return 0;
}

struct Def {
    uint32_t ids[4] = {};
    float def = 0, min = -std::numeric_limits<float>::infinity(), max = std::numeric_limits<float>::infinity();
    uint32_t flags = 0;
};

inline float clampf(float v, float lo, float hi) {
    if (std::isnan(v)) return lo > -std::numeric_limits<float>::infinity() ? lo : 0.0f;
    return v < lo ? lo : (v > hi ? hi : v);
}

// The definitions and the id map, immutable once published (copy on write on the tick thread; readers on any thread).
struct Table {
    uint32_t count = 0;
    Def defs[kMax];
    uint32_t keys[kIdCap] = {};   // 0 = empty
    uint32_t codes[kIdCap] = {};  // index << 2 | slot
    // false: not a mod attribute
    bool find(uint32_t id, uint32_t* index, uint32_t* slot) const {
        if (!id || !count) return false;
        for (uint32_t i = id & (kIdCap - 1), n = 0; n < kIdCap; i = (i + 1) & (kIdCap - 1), ++n) {
            if (keys[i] == 0) return false;
            if (keys[i] == id) {
                *index = codes[i] >> 2;
                *slot = codes[i] & 3;
                return true;
            }
        }
        return false;
    }
    bool put(uint32_t id, uint32_t code) {
        for (uint32_t i = id & (kIdCap - 1), n = 0; n < kIdCap; i = (i + 1) & (kIdCap - 1), ++n)
            if (keys[i] == 0 || keys[i] == id) {
                keys[i] = id;
                codes[i] = code;
                return true;
            }
        return false;
    }
    float inner(uint32_t index, float base_d, float mult_d, float adder) const {
        const Def& d = defs[index];
        return clampf((d.def + base_d) * (1.0f + mult_d) + adder, d.min, d.max);
    }
    float dflt(uint32_t index) const { return inner(index, 0, 0, 0); }
};

struct Cell {
    std::atomic<float> base_d{0}, mult_d{0}, adder{0};
    std::atomic<float> inner{0}, eff{0};
    std::atomic<uint32_t> state{0};  // bit 0: inner/eff computed; bit 1: eff is a formula value
};

struct Row {
    std::atomic<uint32_t> entity{0};
    std::atomic<uint32_t> active{0};  // holds values of its own
    std::atomic_flag lock = ATOMIC_FLAG_INIT;
    std::atomic<uint64_t> dirty[kMax / 64] = {};
    Cell cells[kMax];
    void lk() {
        while (lock.test_and_set(std::memory_order_acquire)) {
        }
    }
    void ul() { lock.clear(std::memory_order_release); }
};

struct Counters {
    std::atomic<uint64_t> answered{0}, passed{0}, refused{0}, bad_calls{0};
};

// The per-entity values. Lookups are lock-free; a new entity takes the insert lock (job threads, rare); removal is the
// tick thread's, between steps (clear + sweep).
class Store {
public:
    Store() {
        for (auto& k : keys_) k.store(0, std::memory_order_relaxed);
        for (auto& r : rows_) r.store(nullptr, std::memory_order_relaxed);
    }
    ~Store() {
        for (auto& r : rows_) delete r.load();
        for (Row* r : free_) delete r;
    }
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;

    Row* find(uint32_t entity) const {
        if (!entity || entity == kTomb) return nullptr;
        for (uint32_t i = hash(entity), n = 0; n < kMapCap; i = (i + 1) & (kMapCap - 1), ++n) {
            const uint32_t k = keys_[i].load(std::memory_order_acquire);
            if (k == 0) return nullptr;
            if (k == entity) {
                Row* r = rows_[i].load(std::memory_order_acquire);
                return r && r->entity.load(std::memory_order_acquire) == entity ? r : nullptr;
            }
        }
        return nullptr;
    }
    // The entity's row, made when it has none. nullptr: kEntities entities already hold values (refused).
    Row* get_or_make(uint32_t entity) {
        if (Row* r = find(entity)) return r;
        if (!entity || entity == kTomb) return nullptr;
        std::lock_guard g(mu_);
        if (Row* r = find(entity)) return r;
        if (count_.load(std::memory_order_relaxed) >= kEntities) return nullptr;
        uint32_t at = kMapCap;
        for (uint32_t i = hash(entity), n = 0; n < kMapCap; i = (i + 1) & (kMapCap - 1), ++n) {
            const uint32_t k = keys_[i].load(std::memory_order_relaxed);
            if (k == 0 || k == kTomb) {
                at = i;
                break;
            }
        }
        if (at == kMapCap) return nullptr;
        Row* r = nullptr;
        if (!free_.empty()) {
            r = free_.back();
            free_.pop_back();
        } else {
            r = new (std::nothrow) Row();
            if (!r) return nullptr;
        }
        r->entity.store(entity, std::memory_order_relaxed);
        r->active.store(1, std::memory_order_relaxed);
        rows_[at].store(r, std::memory_order_release);
        keys_[at].store(entity, std::memory_order_release);
        count_.fetch_add(1, std::memory_order_relaxed);
        return r;
    }
    // Tick thread, between steps: the entity's values go back to the defaults (reported by changes()) and its row is
    // recycled once those are reported.
    void clear(uint32_t entity) {
        Row* r = find(entity);
        if (!r) return;
        r->lk();
        for (uint32_t i = 0; i < kMax; ++i) {
            Cell& c = r->cells[i];
            if (!c.state.load(std::memory_order_relaxed) && c.base_d.load() == 0 && c.mult_d.load() == 0 && c.adder.load() == 0)
                continue;
            c.base_d.store(0), c.mult_d.store(0), c.adder.store(0), c.state.store(0);
            r->dirty[i / 64].fetch_or(1ull << (i % 64), std::memory_order_release);  // reported as the default
        }
        r->active.store(0, std::memory_order_release);
        r->ul();
    }
    // Tick thread, between steps: rows that hold nothing and have nothing left to report leave the map.
    void sweep() {
        std::lock_guard g(mu_);
        for (uint32_t i = 0; i < kMapCap; ++i) {
            const uint32_t k = keys_[i].load(std::memory_order_relaxed);
            if (k == 0 || k == kTomb) continue;
            Row* r = rows_[i].load(std::memory_order_relaxed);
            if (!r || r->active.load() || any_dirty(*r)) continue;
            keys_[i].store(kTomb, std::memory_order_release);
            rows_[i].store(nullptr, std::memory_order_release);
            r->entity.store(0, std::memory_order_release);
            for (auto& c : r->cells) c.base_d.store(0), c.mult_d.store(0), c.adder.store(0), c.inner.store(0), c.eff.store(0), c.state.store(0);
            free_.push_back(r);
            count_.fetch_sub(1, std::memory_order_relaxed);
        }
        // a map full of tombstones probes long: rebuild it when they outnumber the live keys
        uint32_t tombs = 0;
        for (auto& k : keys_) tombs += k.load(std::memory_order_relaxed) == kTomb;
        if (tombs > kMapCap / 4) rehash();
    }
    // Every row (tick thread, or any thread for a racy listing).
    template <class F>
    void each(F&& f) const {
        for (uint32_t i = 0; i < kMapCap; ++i) {
            const uint32_t k = keys_[i].load(std::memory_order_acquire);
            if (k == 0 || k == kTomb) continue;
            if (Row* r = rows_[i].load(std::memory_order_acquire)) f(*r);
        }
    }
    uint32_t count() const { return count_.load(std::memory_order_relaxed); }
    void reset() {  // the world closed (tick thread, no step running)
        std::lock_guard g(mu_);
        for (uint32_t i = 0; i < kMapCap; ++i) {
            Row* r = rows_[i].load();
            keys_[i].store(0);
            rows_[i].store(nullptr);
            if (r) {
                r->entity.store(0);
                r->active.store(0);
                for (auto& d : r->dirty) d.store(0);
                for (auto& c : r->cells) c.base_d.store(0), c.mult_d.store(0), c.adder.store(0), c.inner.store(0), c.eff.store(0), c.state.store(0);
                free_.push_back(r);
            }
        }
        count_.store(0);
    }
    static bool any_dirty(const Row& r) {
        for (auto& d : r.dirty)
            if (d.load(std::memory_order_relaxed)) return true;
        return false;
    }

private:
    static constexpr uint32_t kTomb = 0xffffffffu;
    static uint32_t hash(uint32_t e) { return (e * 0x9e3779b1u) & (kMapCap - 1); }
    void rehash() {  // mu_ held
        std::vector<std::pair<uint32_t, Row*>> live;
        for (uint32_t i = 0; i < kMapCap; ++i) {
            const uint32_t k = keys_[i].load(std::memory_order_relaxed);
            if (k != 0 && k != kTomb) live.emplace_back(k, rows_[i].load(std::memory_order_relaxed));
            keys_[i].store(0, std::memory_order_relaxed);
            rows_[i].store(nullptr, std::memory_order_relaxed);
        }
        for (auto& [k, r] : live)
            for (uint32_t i = hash(k);; i = (i + 1) & (kMapCap - 1))
                if (keys_[i].load(std::memory_order_relaxed) == 0) {
                    rows_[i].store(r, std::memory_order_release);
                    keys_[i].store(k, std::memory_order_release);
                    break;
                }
    }
    std::atomic<uint32_t> keys_[kMapCap];
    std::atomic<Row*> rows_[kMapCap];
    std::atomic<uint32_t> count_{0};
    std::mutex mu_;
    std::vector<Row*> free_;
};

// ---------------------------------------------------------------------------------------------- values ---------------

// Recomputes inner/eff of one cell (row locked); marks it dirty when the effective value changed.
inline void settle(const Table& t, Row& r, uint32_t index) {
    Cell& c = r.cells[index];
    const float inner = t.inner(index, c.base_d.load(std::memory_order_relaxed), c.mult_d.load(std::memory_order_relaxed),
                                c.adder.load(std::memory_order_relaxed));
    const uint32_t st = c.state.load(std::memory_order_relaxed);
    const float before = (st & 1) ? c.eff.load(std::memory_order_relaxed) : t.dflt(index);
    c.inner.store(inner, std::memory_order_relaxed);
    const bool formula = (t.defs[index].flags & kFormula) && (st & 2);
    const float eff = formula ? c.eff.load(std::memory_order_relaxed) : inner;
    c.eff.store(eff, std::memory_order_release);
    c.state.store(st | 1, std::memory_order_release);
    if (std::memcmp(&before, &eff, 4) != 0) r.dirty[index / 64].fetch_or(1ull << (index % 64), std::memory_order_release);
}

inline std::atomic<float>& slot_ref(Cell& c, uint32_t slot) {
    return slot == kBase ? c.base_d : slot == kMult ? c.mult_d : c.adder;  // root writes act on Adder
}
inline float slot_abs(const Table& t, uint32_t index, uint32_t slot, float stored) {
    return slot == kBase ? t.defs[index].def + stored : slot == kMult ? 1.0f + stored : stored;
}
inline float slot_store(const Table& t, uint32_t index, uint32_t slot, float abs) {
    return slot == kBase ? abs - t.defs[index].def : slot == kMult ? abs - 1.0f : abs;
}

// The value a read of (index, slot) gives for an entity (row may be null: the defaults).
inline float read_value(const Table& t, const Row* r, uint32_t index, uint32_t slot) {
    if (slot == kRoot) {
        if (!r) return t.dflt(index);
        const Cell& c = r->cells[index];
        return (c.state.load(std::memory_order_acquire) & 1) ? c.eff.load(std::memory_order_acquire) : t.dflt(index);
    }
    if (!r) return slot_abs(t, index, slot, 0);
    Cell& c = const_cast<Cell&>(r->cells[index]);
    return slot_abs(t, index, slot, slot_ref(c, slot).load(std::memory_order_acquire));
}

inline bool apply_op(uint32_t op, float old, float v, float* out) {
    switch (op) {
        case kAdd: *out = old + v; return true;
        case kSub: *out = old - v; return true;
        case kMul: *out = old * v; return true;
        case kDiv: *out = v == 0.0f ? old : old / v; return true;  // the game's x/0 leaves the value (no inf in a stat)
        case kSet: *out = v; return true;
        default: return false;
    }
}

// A write to (index, slot) of a locked row: returns the absolute value before; *after the value after.
inline float write_slot(const Table& t, Row& r, uint32_t index, uint32_t slot, uint32_t op, float v, float* after) {
    std::atomic<float>& s = slot_ref(r.cells[index], slot);
    const uint32_t eff_slot = slot == kRoot ? kAdder : slot;
    const float old = slot_abs(t, index, eff_slot, s.load(std::memory_order_relaxed));
    float nv = old;
    apply_op(op, old, v, &nv);
    if (!std::isfinite(nv)) nv = old;
    s.store(slot_store(t, index, eff_slot, nv), std::memory_order_release);
    settle(t, r, index);
    if (after) *after = nv;
    return old;
}
// Adds `delta` (absolute) to a slot of a locked row: the revert path.
inline void add_slot(const Table& t, Row& r, uint32_t index, uint32_t slot, float delta) {
    std::atomic<float>& s = slot_ref(r.cells[index], slot);
    s.store(s.load(std::memory_order_relaxed) + delta, std::memory_order_release);
    settle(t, r, index);
}

// --------------------------------------------------------------------------------------------- natives ---------------

// One native call as kiln.abilities hands it over (KilnNativeCall's fields).
struct Call {
    const uint32_t* args = nullptr;
    uint32_t argc = 0;
    const uint8_t* layout = nullptr;
    uint64_t layout_count = 0;
    uint8_t* data = nullptr;
    uint64_t data_size = 0;
    VarLayout vl{};
};
struct Var {
    uint8_t* p = nullptr;
    uint32_t type = 0;
    uint16_t size = 0;
};
enum class VarState { Missing, Bad, Ok };  // Missing: not connected (handle 0)
inline VarState var(const Call& c, uint32_t arg, Var* out) {
    if (!c.args || arg >= c.argc) return VarState::Bad;
    const uint32_t h = c.args[arg];
    if (!h) return VarState::Missing;
    const uint32_t idx = h & 0xFFFFu;  // the natives' movzx of the low word (the tag is never checked)
    if (!c.layout || idx >= c.layout_count || !c.data) return VarState::Bad;
    const uint8_t* e = c.layout + static_cast<size_t>(idx) * c.vl.stride;
    uint16_t size = 0, off = 0;
    std::memcpy(&out->type, e + c.vl.type, 4);
    std::memcpy(&size, e + c.vl.size, 2);
    std::memcpy(&off, e + c.vl.offset, 2);
    if (static_cast<uint64_t>(off) + size > c.data_size || size == 0) return VarState::Bad;
    out->p = c.data + off;
    out->size = size;
    return VarState::Ok;
}
inline bool read_num(const Var& v, float* out) {
    switch (v.type) {
        case kTypeF32: if (v.size < 4) return false; std::memcpy(out, v.p, 4); return true;
        case kTypeS32: { if (v.size < 4) return false; int32_t i; std::memcpy(&i, v.p, 4); *out = static_cast<float>(i); return true; }
        case kTypeU32: { if (v.size < 4) return false; uint32_t u; std::memcpy(&u, v.p, 4); *out = static_cast<float>(u); return true; }
        case kTypeBool: *out = v.p[0] ? 1.0f : 0.0f; return true;
        default: return false;
    }
}
inline bool write_num(const Var& v, float x) {
    switch (v.type) {
        case kTypeF32: if (v.size < 4) return false; std::memcpy(v.p, &x, 4); return true;
        case kTypeS32: {
            if (v.size < 4) return false;
            const float c = std::isfinite(x) ? clampf(x, -2147483648.0f, 2147483520.0f) : 0.0f;
            const int32_t i = static_cast<int32_t>(c);  // truncation, as the game's cvttss2si
            std::memcpy(v.p, &i, 4);
            return true;
        }
        case kTypeU32: {
            if (v.size < 4) return false;
            const float c = std::isfinite(x) ? clampf(x, 0.0f, 4294967040.0f) : 0.0f;
            const uint32_t u = static_cast<uint32_t>(c);
            std::memcpy(v.p, &u, 4);
            return true;
        }
        case kTypeBool: v.p[0] = x != 0.0f; return true;
        default: return false;
    }
}

struct Answer {
    bool answered = false;  // false: the game's native runs
    uint8_t error = 0, value = 0;
};

// Which mod attribute a call names: the override when connected (as the natives do), else the attribute.
// Returns false for a game attribute (or a bad call: *bad set).
inline bool target(const Call& c, uint32_t attr_arg, int32_t override_arg, const Table& t, uint32_t* index, uint32_t* slot,
                   bool* bad) {
    Var a;
    uint32_t id = 0;
    if (override_arg >= 0) {
        Var o;
        const VarState s = var(c, static_cast<uint32_t>(override_arg), &o);
        if (s == VarState::Bad) return *bad = true, false;
        if (s == VarState::Ok) {
            if (o.size < 16) return *bad = true, false;
            id = attr_id(o.p);
            return t.find(id, index, slot);
        }
    }
    const VarState s = var(c, attr_arg, &a);
    if (s != VarState::Ok || a.size < 16) return *bad = s == VarState::Bad, false;
    id = attr_id(a.p);
    return t.find(id, index, slot);
}

// The handler of one native call. Game ids: not answered (the game's native runs). Mod ids: answered here.
// on_refused(): no row could be made (kEntities entities hold values).
inline Answer handle(Native n, const Call& c, const Table& t, Store& s, Counters& k) {
    Answer a;
    if (!t.count) return a;
    uint32_t attr = 0, ent = 0, val = 0;
    int32_t over = -1;
    switch (n) {
        case kApply: case kRevert: attr = 0, ent = 4, over = 5, val = 6; break;
        case kChange: attr = 0, ent = 3, over = 4, val = 5; break;
        case kSetAttr: attr = 0, ent = 1, val = 2; break;
        case kFetch: case kFetchOpt: attr = 1, ent = 2, val = 0; break;
        default: return a;
    }
    uint32_t index = 0, slot = 0;
    bool bad = false;
    if (!target(c, attr, over, t, &index, &slot, &bad)) {
        k.passed.fetch_add(1, std::memory_order_relaxed);
        return a;
    }
    if (index >= t.count) return a;
    // from here the call is a mod attribute's: every outcome is answered (the game's native would only say "Ok, nothing")
    a.answered = true;
    k.answered.fetch_add(1, std::memory_order_relaxed);
    Var ev, vv;
    uint32_t entity = 0;
    if (var(c, ent, &ev) != VarState::Ok || ev.size < 4) {
        k.bad_calls.fetch_add(1, std::memory_order_relaxed);
        a.error = n == kFetch || n == kFetchOpt ? 0x11 : 0x1f;  // the natives' own answer to an unconnected argument
        return a;
    }
    std::memcpy(&entity, ev.p, 4);
    if (var(c, val, &vv) != VarState::Ok) {
        k.bad_calls.fetch_add(1, std::memory_order_relaxed);
        a.error = n == kFetch || n == kFetchOpt ? 0x11 : 0x1f;
        return a;
    }
    if (n == kFetch || n == kFetchOpt) {
        const float x = read_value(t, s.find(entity), index, slot);
        if (!write_num(vv, x)) {
            k.bad_calls.fetch_add(1, std::memory_order_relaxed);
            a.error = 0x2c;  // TypeMismatch
            return a;
        }
        a.value = 1;
        return a;
    }
    float value = 0;
    if (!read_num(vv, &value)) {
        k.bad_calls.fetch_add(1, std::memory_order_relaxed);
        a.error = 0x2c;
        return a;
    }
    uint32_t op = kSet;
    Var ov, sv, gv;
    if (n != kSetAttr) {
        if (var(c, 1, &ov) != VarState::Ok) {
            k.bad_calls.fetch_add(1, std::memory_order_relaxed);
            a.error = 0x1f;
            return a;
        }
        op = ov.p[0];
        if (op > kDiv) {
            k.bad_calls.fetch_add(1, std::memory_order_relaxed);
            a.error = 0x16;  // InvalidValue
            return a;
        }
        if (var(c, 2, &sv) != VarState::Ok) {
            k.bad_calls.fetch_add(1, std::memory_order_relaxed);
            a.error = 0x1f;
            return a;
        }
        if ((n == kApply || n == kRevert) && var(c, 3, &gv) != VarState::Ok) {
            k.bad_calls.fetch_add(1, std::memory_order_relaxed);
            a.error = 0x1f;
            return a;
        }
    }
    Row* r = s.get_or_make(entity);
    if (!r) {
        k.refused.fetch_add(1, std::memory_order_relaxed);
        a.value = 0;  // Ok, nothing applied: what the game answers for an attribute it cannot hold
        return a;
    }
    const uint32_t wslot = slot == kRoot ? kAdder : slot;
    r->lk();
    r->active.store(1, std::memory_order_relaxed);  // a row cleared this step holds values again
    switch (n) {
        case kApply: {
            float stored = 0;
            read_num(sv, &stored);
            const bool rose = gv.p[0] != 0;
            if (stored != 0) add_slot(t, *r, index, wslot, rose ? -stored : stored);
            float after = 0;
            const float before = write_slot(t, *r, index, wslot, op, value, &after);
            const float delta = after - before;
            write_num(sv, std::fabs(delta));
            gv.p[0] = (before - after) < 0.0f;
            a.value = 1;
            break;
        }
        case kRevert: {
            float stored = 0;
            read_num(sv, &stored);
            const bool rose = gv.p[0] != 0;
            if (stored != 0) add_slot(t, *r, index, wslot, rose ? -stored : stored);
            write_num(sv, 0.0f);
            gv.p[0] = 0;
            a.value = 1;
            break;
        }
        case kChange: {
            float after = 0;
            const float before = write_slot(t, *r, index, wslot, op, value, &after);
            write_num(sv, before);
            a.value = 1;
            break;
        }
        case kSetAttr: {
            write_slot(t, *r, index, wslot, kSet, value, nullptr);
            a.value = 1;
            break;
        }
        default: break;
    }
    r->ul();
    return a;
}

// ------------------------------------------------------------------------------------------ the tick side ----------

// A one-off change from code (tick thread): (index, slot) op= v. false: no room for the entity (refused).
inline bool change(const Table& t, Store& s, uint32_t entity, uint32_t index, uint32_t slot, uint32_t op, float v,
                   float* after) {
    Row* r = s.get_or_make(entity);
    if (!r) return false;
    r->lk();
    r->active.store(1, std::memory_order_relaxed);
    write_slot(t, *r, index, slot == kRoot ? kAdder : slot, op, v, after);
    r->ul();
    return true;
}

// The formula's value (tick thread). false: no room for the entity.
inline bool set_formula(const Table& t, Store& s, uint32_t entity, uint32_t index, float v) {
    Row* r = s.get_or_make(entity);
    if (!r) return false;
    r->lk();
    r->active.store(1, std::memory_order_relaxed);
    Cell& c = r->cells[index];
    const uint32_t st = c.state.load(std::memory_order_relaxed);
    const float before = (st & 1) ? c.eff.load(std::memory_order_relaxed) : t.dflt(index);
    const float x = std::isfinite(v) ? clampf(v, t.defs[index].min, t.defs[index].max) : t.dflt(index);
    c.inner.store(t.inner(index, c.base_d.load(std::memory_order_relaxed), c.mult_d.load(std::memory_order_relaxed),
                          c.adder.load(std::memory_order_relaxed)),
                  std::memory_order_relaxed);
    c.eff.store(x, std::memory_order_release);
    c.state.store(st | 3, std::memory_order_release);
    if (std::memcmp(&before, &x, 4) != 0) r->dirty[index / 64].fetch_or(1ull << (index % 64), std::memory_order_release);
    r->ul();
    return true;
}

// The effective values that changed (tick thread): emit(entity, index, value) for each, at most `cap`; the rest stay.
template <class Emit>
inline uint32_t collect(const Table& t, Store& s, uint32_t cap, Emit&& emit) {
    uint32_t n = 0;
    s.each([&](Row& r) {
        const uint32_t e = r.entity.load(std::memory_order_acquire);
        for (uint32_t w = 0; w < kMax / 64; ++w) {
            uint64_t bits = r.dirty[w].load(std::memory_order_acquire);
            while (bits && n < cap) {
                const uint32_t b = static_cast<uint32_t>(__builtin_ctzll(bits));
                bits &= bits - 1;
                const uint32_t i = w * 64 + b;
                r.dirty[w].fetch_and(~(1ull << b), std::memory_order_acq_rel);
                if (i < t.count) emit(e, i, read_value(t, &r, i, kRoot)), ++n;
            }
        }
    });
    return n;
}
inline uint32_t pending(const Store& s) {
    uint32_t n = 0;
    s.each([&](Row& r) {
        for (auto& d : r.dirty) n += static_cast<uint32_t>(__builtin_popcountll(d.load(std::memory_order_relaxed)));
    });
    return n;
}

}  // namespace kc::modattr
