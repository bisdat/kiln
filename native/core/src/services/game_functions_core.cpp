// SPDX-License-Identifier: MIT
// gate: binder raw (kiln.gate.functions portable core multiplexer engine)
// Portable C++20 core multiplexer for kiln.gate.functions v1 (game_functions_core.h).
#include "game_functions_core.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <deque>
#include <exception>
#include <limits>
#include <mutex>
#include <new>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "nlohmann/json.hpp"

namespace kiln::gate {

void apply_reg_write_mask(KilnRegisters* dst, const KilnRegisters& src, uint64_t mask) noexcept {
    if (!dst || mask == 0) return;
    if (mask & KILN_GF_REG_XMM0) dst->xmm0 = src.xmm0;
    if (mask & KILN_GF_REG_XMM1) dst->xmm1 = src.xmm1;
    if (mask & KILN_GF_REG_XMM2) dst->xmm2 = src.xmm2;
    if (mask & KILN_GF_REG_XMM3) dst->xmm3 = src.xmm3;
    if (mask & KILN_GF_REG_XMM4) dst->xmm4 = src.xmm4;
    if (mask & KILN_GF_REG_XMM5) dst->xmm5 = src.xmm5;
    if (mask & KILN_GF_REG_XMM6) dst->xmm6 = src.xmm6;
    if (mask & KILN_GF_REG_XMM7) dst->xmm7 = src.xmm7;
    if (mask & KILN_GF_REG_XMM8) dst->xmm8 = src.xmm8;
    if (mask & KILN_GF_REG_XMM9) dst->xmm9 = src.xmm9;
    if (mask & KILN_GF_REG_XMM10) dst->xmm10 = src.xmm10;
    if (mask & KILN_GF_REG_XMM11) dst->xmm11 = src.xmm11;
    if (mask & KILN_GF_REG_XMM12) dst->xmm12 = src.xmm12;
    if (mask & KILN_GF_REG_XMM13) dst->xmm13 = src.xmm13;
    if (mask & KILN_GF_REG_XMM14) dst->xmm14 = src.xmm14;
    if (mask & KILN_GF_REG_XMM15) dst->xmm15 = src.xmm15;
    if (mask & KILN_GF_REG_RAX) dst->rax = src.rax;
    if (mask & KILN_GF_REG_RBX) dst->rbx = src.rbx;
    if (mask & KILN_GF_REG_RCX) dst->rcx = src.rcx;
    if (mask & KILN_GF_REG_RDX) dst->rdx = src.rdx;
    if (mask & KILN_GF_REG_RSI) dst->rsi = src.rsi;
    if (mask & KILN_GF_REG_RDI) dst->rdi = src.rdi;
    if (mask & KILN_GF_REG_RBP) dst->rbp = src.rbp;
    if (mask & KILN_GF_REG_RSP) dst->rsp = src.rsp;
    if (mask & KILN_GF_REG_R8) dst->r8 = src.r8;
    if (mask & KILN_GF_REG_R9) dst->r9 = src.r9;
    if (mask & KILN_GF_REG_R10) dst->r10 = src.r10;
    if (mask & KILN_GF_REG_R11) dst->r11 = src.r11;
    if (mask & KILN_GF_REG_R12) dst->r12 = src.r12;
    if (mask & KILN_GF_REG_R13) dst->r13 = src.r13;
    if (mask & KILN_GF_REG_R14) dst->r14 = src.r14;
    if (mask & KILN_GF_REG_R15) dst->r15 = src.r15;
    if (mask & KILN_GF_REG_RFLAGS) dst->rflags = src.rflags;
    if (mask & KILN_GF_REG_TRAMPOLINE_RSP) dst->trampoline_rsp = src.trampoline_rsp;
    if (mask & KILN_GF_REG_RIP) dst->rip = src.rip;
}

namespace {

// The shortest physical patch Kiln writes (jmp rel32). A hook already installed counts with its real length
// (Env::patch_len); a new one is only known once written, so it counts with this lower bound.
constexpr uintptr_t kMinPatchBytes = 5u;
constexpr uintptr_t kFuncBodyWindow = 0x4000u;
constexpr uint32_t kKnownSubFlags = KILN_GF_SUB_CHECKED | KILN_GF_SUB_ADVANCED_MOD;
constexpr uint32_t kKnownCallExFlags = KILN_GF_CALL_EX_BYPASS_ALL | KILN_GF_CALL_EX_DOWNSTREAM;

inline std::string_view sv(KilnStr s) noexcept {
    return s.ptr && s.len ? std::string_view(s.ptr, s.len) : std::string_view();
}

inline bool str_valid(KilnStr s) noexcept { return s.len == 0 || s.ptr != nullptr; }

inline std::string safe_cstr(const char* p) { return p ? std::string(p) : std::string(); }

inline bool side_matches(uint32_t env_side, uint32_t func_side_mask) noexcept {
    const uint32_t bit = (env_side == KILN_SIDE_SERVER) ? KILN_GF_SIDE_SERVER
                         : (env_side == KILN_SIDE_CLIENT) ? KILN_GF_SIDE_CLIENT
                                                          : 0u;
    return (func_side_mask & bit) != 0;
}

inline uintptr_t compute_rva(uintptr_t addr, uintptr_t base, size_t size) noexcept {
    if (!addr || !base || addr < base) return 0;
    if (size != 0 && addr >= base + size) return 0;
    return addr - base;
}

template <size_t N>
void copy_field(char (&dst)[N], std::string_view src) noexcept {
    const size_t n = std::min(src.size(), N - 1);
    if (n) std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

KilnResult copy_out(const std::string& text, char* buf, size_t cap, size_t* out_len) noexcept {
    if (!buf && cap > 0) return KILN_ERR_INVALID_ARGUMENT;
    if (out_len) *out_len = text.size();
    if (cap > 0) {
        const size_t n = std::min(text.size(), cap - 1);
        if (n) std::memcpy(buf, text.data(), n);
        buf[n] = '\0';
    }
    return text.size() + 1 <= cap ? KILN_OK : KILN_ERR_BUFFER_TOO_SMALL;
}

std::string hex_str(uintptr_t v) {
    char b[32];
    std::snprintf(b, sizeof(b), "0x%llx", static_cast<unsigned long long>(v));
    return b;
}

const char* side_name_of(uint32_t side_mask) noexcept {
    if (side_mask == KILN_GF_SIDE_SERVER) return "server";
    if (side_mask == KILN_GF_SIDE_CLIENT) return "client";
    if (side_mask == KILN_GF_SIDE_BOTH) return "both";
    return "unknown";
}

const char* stability_name_of(uint32_t st) noexcept {
    switch (st) {
        case KILN_GF_STABILITY_INTERNAL: return "internal";
        case KILN_GF_STABILITY_SERVICE: return "service";
        case KILN_GF_STABILITY_ADVANCED: return "advanced";
        default: return "unknown";
    }
}

const char* state_name_of(uint32_t st) noexcept {
    switch (st) {
        case KILN_GF_STATE_UNRESOLVED: return "unresolved";
        case KILN_GF_STATE_RESOLVED: return "resolved";
        case KILN_GF_STATE_HOOKED: return "hooked";
        case KILN_GF_STATE_FAULTED: return "faulted";
        case KILN_GF_STATE_UNAVAILABLE: return "unavailable";
        default: return "unknown";
    }
}

const char* phase_name_of(uint32_t ph) noexcept {
    switch (ph) {
        case KILN_GF_PHASE_OBSERVE: return "observe";
        case KILN_GF_PHASE_BEFORE: return "before";
        case KILN_GF_PHASE_AFTER: return "after";
        case KILN_GF_PHASE_OVERRIDE: return "override";
        default: return "unknown";
    }
}

const char* tap_mode_name_of(uint32_t m) noexcept {
    return m == KILN_GF_TAP_MODIFY ? "modify" : "observe";
}

uint32_t phase_required_mode(uint32_t phase) noexcept {
    switch (phase) {
        case KILN_GF_PHASE_OBSERVE: return KILN_GF_MODE_OBSERVE;
        case KILN_GF_PHASE_BEFORE: return KILN_GF_MODE_BEFORE;
        case KILN_GF_PHASE_AFTER: return KILN_GF_MODE_AFTER;
        case KILN_GF_PHASE_OVERRIDE: return KILN_GF_MODE_OVERRIDE;
        default: return 0u;
    }
}

struct SubRecord {
    KilnHandle handle = 0;
    KilnOwner owner = 0;
    uint32_t phase = 0;
    int32_t priority = 0;
    uint64_t seq = 0;
    std::string owner_name;
    std::string label;
    KilnGameFuncFn fn = nullptr;
    void* user = nullptr;
    KilnGameFuncDestroyFn destroy_user = nullptr;
    KilnGameFuncDisabledFn on_disabled = nullptr;  // called by disable_faulted only
    void* account = nullptr;  // env.subscriber_account: this subscription's handler time (null: on the link)
    std::atomic<bool> active{true};
    std::atomic<bool> faulted{false};

    ~SubRecord() {
        if (destroy_user) destroy_user(user);
    }
};

struct TapSubRecord {
    KilnHandle handle = 0;
    KilnOwner owner = 0;
    uint32_t mode = 0;
    int32_t priority = 0;
    uint64_t seq = 0;
    std::string owner_name;
    std::string label;
    KilnGameTapFn fn = nullptr;
    void* user = nullptr;
    KilnGameFuncDestroyFn destroy_user = nullptr;
    KilnGameFuncDisabledFn on_disabled = nullptr;  // called by disable_faulted only
    void* account = nullptr;  // env.subscriber_account: this subscription's handler time (null: on the link)
    std::atomic<bool> active{true};
    std::atomic<bool> faulted{false};

    ~TapSubRecord() {
        if (destroy_user) destroy_user(user);
    }
};

struct FakeRecord {
    KilnHandle handle = 0;
    KilnGameFuncFakeFn fn = nullptr;
    void* user = nullptr;
};

struct EntryPlan {
    std::vector<std::shared_ptr<SubRecord>> before;     // priority DESC, seq ASC
    std::vector<std::shared_ptr<SubRecord>> overrides;  // seq ASC (back() = later-wins)
    std::vector<std::shared_ptr<SubRecord>> after;      // priority ASC, seq DESC (LIFO)
    std::vector<std::shared_ptr<SubRecord>> observe;    // priority DESC, seq ASC
};

struct TapPlan {
    std::vector<std::shared_ptr<TapSubRecord>> subs;  // priority DESC, seq ASC
};

enum class OrigMode : uint8_t { TestNoop, LiveHook, DirectTarget };

struct OrigContext {
    static constexpr uint64_t kMagic = 0x4B47464F52494731ull;
    uint64_t magic = kMagic;
    GameFunctionsCore* core = nullptr;
    KilnGameFuncCall* expected_call = nullptr;
    KilnCallFrame* frame = nullptr;
    std::shared_ptr<FakeRecord> fake;
    OrigMode orig_mode = OrigMode::LiveHook;
    uint32_t func_idx = 0;
    uintptr_t direct_target = 0;
    uint32_t nstack = 0;
    bool called = false;
    volatile bool in_original = false;
    KilnResult orig_rc = KILN_OK;
    uint64_t saved_rax = 0;
    uint8_t saved_xmm0r[16]{};
    OrigContext* prev = nullptr;
};

thread_local OrigContext* t_orig_top = nullptr;

struct OrigScope {
    OrigContext& ctx;
    explicit OrigScope(OrigContext& c) noexcept : ctx(c) {
        ctx.prev = t_orig_top;
        t_orig_top = &ctx;
    }
    ~OrigScope() noexcept {
        if (ctx.expected_call && ctx.expected_call->reserved == &ctx) ctx.expected_call->reserved = nullptr;
        t_orig_top = ctx.prev;
        ctx.magic = 0;
    }
    OrigScope(const OrigScope&) = delete;
    OrigScope& operator=(const OrigScope&) = delete;
};

enum class HandleKind : uint8_t { Entry, Tap };

struct HandleEntry {
    HandleKind kind = HandleKind::Entry;
    uint32_t func_idx = 0;
    uint32_t tap_idx = 0;
};

// Active instance for GameFunctionsCore::table().
std::atomic<GameFunctionsCore*> g_bound_core{nullptr};

// ---- Read-side reclamation for dispatch (epoch based) ---------------------------------------------------------------
// dispatch_entry / dispatch_tap run on every call of a hooked game function, on whatever thread the game calls it from
// (job workers included). They read a function's immutable plan through one atomic pointer inside a ReadGuard: no
// lock and no read-modify-write on a cache line another thread writes (a dedicated kiln.hooks typed link costs the
// same: "nothing here allocates or locks"). A plan replaced by subscribe / unsubscribe / revoke / a fault is retired
// with the epoch it was replaced in and freed (its records' destroy_user run) once no thread can still be reading it:
// every thread inside a guard publishes the epoch it entered under, and a retired plan goes when every such epoch is
// newer than its own. A thread without a reader slot (allocation failed) falls back to the mutex and a shared_ptr.
namespace ebr {

struct alignas(64) Slot {
    std::atomic<uint64_t> epoch{0};  // 0: outside every guard; else g_epoch as read when the outermost guard began
    std::atomic<bool> taken{true};
    Slot* next = nullptr;  // immutable once published in g_slots
    uint32_t depth = 0;    // owning thread only (nested dispatch on one thread keeps the outermost epoch)
};

std::atomic<Slot*> g_slots{nullptr};  // never freed: a thread that exits gives its slot back for reuse
std::atomic<uint64_t> g_epoch{1};
std::atomic<size_t> g_pending{0};  // retired objects not yet freed (a hint read by guard exits)
std::atomic<uint64_t> g_max_tag{0};  // newest tag retired: a guard that began after it never holds anything back

struct Retired {
    uint64_t tag = 0;  // g_epoch before the increment that retired it
    std::shared_ptr<const void> obj;
};
struct RetireList {
    std::mutex mu;
    std::vector<Retired> items;
};
RetireList& retire_list() {
    static auto* list = new RetireList();  // process lifetime: guards may still run during static destruction
    return *list;
}

Slot* take_slot() noexcept {
    for (Slot* s = g_slots.load(std::memory_order_acquire); s; s = s->next) {
        bool expected = false;
        if (!s->taken.load(std::memory_order_relaxed) &&
            s->taken.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
            s->depth = 0;
            return s;
        }
    }
    auto* s = new (std::nothrow) Slot();
    if (!s) return nullptr;
    Slot* head = g_slots.load(std::memory_order_relaxed);
    do {
        s->next = head;
    } while (!g_slots.compare_exchange_weak(head, s, std::memory_order_release, std::memory_order_relaxed));
    return s;
}

struct ThreadSlot {
    Slot* slot = nullptr;
    bool tried = false;
    ~ThreadSlot() {
        if (!slot) return;
        slot->depth = 0;
        slot->epoch.store(0, std::memory_order_release);
        slot->taken.store(false, std::memory_order_release);
    }
};
thread_local ThreadSlot t_slot;

inline Slot* my_slot() noexcept {
    if (!t_slot.slot && !t_slot.tried) {
        t_slot.slot = take_slot();
        t_slot.tried = t_slot.slot == nullptr;  // allocation failed: this thread uses the locked fallback
    }
    return t_slot.slot;
}

uint64_t min_active_epoch() noexcept {
    uint64_t m = std::numeric_limits<uint64_t>::max();
    for (Slot* s = g_slots.load(std::memory_order_acquire); s; s = s->next) {
        const uint64_t e = s->epoch.load(std::memory_order_seq_cst);
        if (e != 0 && e < m) m = e;
    }
    return m;
}

// Frees every retired object no reader can still hold. Destruction (destroy_user) runs outside every lock.
void reclaim() {
    if (g_pending.load(std::memory_order_acquire) == 0) return;
    std::vector<Retired> dead;
    {
        RetireList& r = retire_list();
        std::lock_guard l(r.mu);
        if (r.items.empty()) return;
        const uint64_t min_e = min_active_epoch();
        const auto split = std::partition(r.items.begin(), r.items.end(),
                                          [min_e](const Retired& x) { return x.tag >= min_e; });
        if (split == r.items.end()) return;
        dead.reserve(static_cast<size_t>(r.items.end() - split));
        for (auto it = split; it != r.items.end(); ++it) dead.push_back(std::move(*it));
        r.items.erase(split, r.items.end());
        g_pending.store(r.items.size(), std::memory_order_release);
    }
    dead.clear();
}

// Called after the replacement was published (plan_raw stored), outside the caller's locks.
void retire(std::shared_ptr<const void> obj) {
    if (!obj) return;
    {
        RetireList& r = retire_list();
        std::lock_guard l(r.mu);
        const uint64_t tag = g_epoch.fetch_add(1, std::memory_order_seq_cst);
        if (tag > g_max_tag.load(std::memory_order_relaxed)) g_max_tag.store(tag, std::memory_order_release);
        try {
            r.items.push_back(Retired{tag, obj});
        } catch (...) {
            // Out of memory: a reader may still hold it, so it is kept for the life of the process instead.
            if (!new (std::nothrow) std::shared_ptr<const void>(obj)) std::terminate();
        }
        g_pending.store(r.items.size(), std::memory_order_release);
    }
    obj.reset();
    reclaim();
}

class ReadGuard {
public:
    ReadGuard() noexcept : s_(my_slot()) {
        if (s_ && s_->depth++ == 0) s_->epoch.store(g_epoch.load(std::memory_order_seq_cst), std::memory_order_seq_cst);
    }
    ~ReadGuard() {
        if (!s_ || --s_->depth != 0) return;
        const uint64_t entered = s_->epoch.load(std::memory_order_relaxed);
        s_->epoch.store(0, std::memory_order_release);
        // What this call alone kept alive goes now, as with the last shared_ptr. Only a guard that began no later than
        // the newest retirement can have held something back, so a game thread pays for this once per replaced plan
        // at most, not on every call while another thread sits in a long call. Not while an exception unwinds through
        // the dispatch (destroy_user would run inside the unwind): the next registration change frees it then.
        if (g_pending.load(std::memory_order_relaxed) != 0 && entered <= g_max_tag.load(std::memory_order_acquire) &&
            std::uncaught_exceptions() == 0) {
            try {
                reclaim();
            } catch (...) {
            }
        }
    }
    bool active() const noexcept { return s_ != nullptr; }
    ReadGuard(const ReadGuard&) = delete;
    ReadGuard& operator=(const ReadGuard&) = delete;

private:
    Slot* s_;
};

}  // namespace ebr

}  // namespace

struct GameFunctionsCore::Impl {
    struct TapState {
        GameFunctionsCore* core = nullptr;
        uint32_t func_idx = 0;
        uint32_t tap_idx = 0;
        functions_schema::TapDesc desc{};
        std::string name;
        std::string symbol;
        std::string capability;
        uintptr_t address = 0;
        uintptr_t rva = 0;
        std::atomic<uintptr_t> address_fast{0};  // mirrors `address` once resolved (tap_state() reads it without mu)
        bool hooked = false;
        size_t patch_len = 0;  // bytes the installed physical patch overwrites (0: unknown; under mu)
        std::atomic<KilnHandle> hook_handle{0};
        std::atomic<uint64_t> fault_count{0};
        std::vector<std::shared_ptr<TapSubRecord>> subs;
        std::shared_ptr<const TapPlan> plan = std::make_shared<TapPlan>();  // owner of the published plan (under mu)
        std::atomic<const TapPlan*> plan_raw{plan.get()};                    // what dispatch_tap reads (ReadGuard)
        std::atomic<uint32_t> live_subs{0};  // plan_raw's subscriber count: 0 = the trampoline returns at once
    };

    struct FuncState {
        GameFunctionsCore* core = nullptr;
        uint32_t index = 0;
        functions_schema::FuncDesc desc{};
        bool has_sig = false;
        KilnSig sig{};
        std::string id;
        std::string display_name;
        std::string symbol;
        std::string capability;
        uintptr_t address = 0;
        uintptr_t rva = 0;
        std::atomic<uintptr_t> address_fast{0};  // mirrors `address` once resolved (call() reads it without mu)
        bool hooked = false;
        size_t patch_len = 0;  // bytes the installed physical patch overwrites (0: unknown; under mu)
        std::atomic<KilnHandle> hook_handle{0};
        std::atomic<uint64_t> fault_count{0};
        std::vector<std::shared_ptr<SubRecord>> subs;
        std::shared_ptr<const EntryPlan> plan = std::make_shared<EntryPlan>();  // the published plan's owner (under mu)
        std::atomic<const EntryPlan*> plan_raw{plan.get()};                      // what dispatch reads (ReadGuard)
        std::atomic<uint32_t> live_subs{0};  // plan_raw's subscriber count: 0 (and no fake) = the hook just continues
        std::shared_ptr<FakeRecord> fake;
        std::atomic<bool> has_fake{false};  // set_fake / clear_fake: dispatch and call() lock mu only when set
        std::deque<TapState> taps;  // deque: pointers stay stable for mid-hook trampoline user data
    };

    GameFunctionsCore* owner_core = nullptr;
    Env env;
    std::deque<FuncState> funcs;  // deque: pointers stay stable for typed-hook trampoline user data

    // call() / call_ex() counts (hooks.json "calls"), striped: job workers calling one function in parallel each add to
    // their own cache line instead of all fighting over one. Exact: the report sums the stripes.
    struct alignas(64) CountLine {
        std::atomic<uint64_t> c[8]{};
    };
    static constexpr uint32_t kCountStripes = 16;
    uint32_t count_lines = 0;  // per stripe
    std::unique_ptr<CountLine[]> call_counts;
    static uint32_t my_count_stripe() noexcept {
        static std::atomic<uint32_t> next{0};
        thread_local const uint32_t stripe = next.fetch_add(1, std::memory_order_relaxed) % kCountStripes;
        return stripe;
    }
    void count_call(uint32_t idx) noexcept {
        call_counts[my_count_stripe() * count_lines + idx / 8].c[idx % 8].fetch_add(1, std::memory_order_relaxed);
    }
    uint64_t calls_of(uint32_t idx) const noexcept {
        uint64_t n = 0;
        for (uint32_t s = 0; s < kCountStripes; ++s)
            n += call_counts[s * count_lines + idx / 8].c[idx % 8].load(std::memory_order_relaxed);
        return n;
    }
    std::unordered_map<std::string, uint32_t> by_id;
    std::unordered_map<std::string, uint32_t> by_symbol;
    std::unordered_map<uint32_t, uint32_t> by_stable_id;
    std::unordered_map<std::string, std::pair<uint32_t, uint32_t>> tap_by_symbol;

    std::mutex install_mu;  // lock order: install_mu < mu
    std::mutex mu;
    uint64_t next_handle = 1;
    uint64_t next_seq = 1;
    std::unordered_map<KilnHandle, HandleEntry> handles;
    std::unordered_map<KilnHandle, uint32_t> fake_handles;

    // Static trampolines installed into kiln.hooks (one per function / one per tap).
    static uintptr_t KILN_CALL entry_trampoline(KilnCallFrame* frame, void* user) {
        auto* fn = static_cast<FuncState*>(user);
        if (!fn || !fn->core || !frame) return KILN_TYPED_CONTINUE;
        // Nobody subscribed (the hook stays installed after the last unsubscribe): the rest of the chain and the game
        // function run as if the link were not there; no caller lookup, no dispatch.
        if (fn->live_subs.load(std::memory_order_relaxed) == 0 && !fn->has_fake.load(std::memory_order_relaxed))
            return KILN_TYPED_CONTINUE;
        uintptr_t caller = 0;
        if (fn->core->impl_->env.caller_of) {
            const KilnHandle link = frame->slot ? frame->slot : fn->hook_handle.load(std::memory_order_acquire);
            if (link) caller = fn->core->impl_->env.caller_of(fn->core->impl_->env.ctx, link);
        }
        (void)fn->core->dispatch_entry(fn->index, frame, caller);
        return KILN_TYPED_SKIP;
    }

    static void KILN_CALL tap_trampoline(KilnRegisters* regs, void* user) {
        auto* tap = static_cast<TapState*>(user);
        if (!tap || !tap->core || !regs) return;
        if (tap->live_subs.load(std::memory_order_relaxed) == 0) return;
        uintptr_t caller = 0;
        if (tap->core->impl_->env.caller_of) {
            const KilnHandle link = tap->hook_handle.load(std::memory_order_acquire);
            if (link) caller = tap->core->impl_->env.caller_of(tap->core->impl_->env.ctx, link);
        }
        tap->core->dispatch_tap(tap->func_idx, tap->tap_idx, regs, caller);
    }

    bool owner_is_alive(KilnOwner o) const {
        if (o == 0) return true;
        return !env.owner_alive || env.owner_alive(env.ctx, o);
    }

    bool owner_is_adv_mod(KilnOwner o) const {
        if (o == 0) return false;
        return env.owner_is_advanced_mod && env.owner_is_advanced_mod(env.ctx, o);
    }

    // A Kiln service (or Kiln plugin) subscribed through `link`: the physical link answers to its name in other links'
    // before/after, as that service's own kiln.hooks link did before gameFunctions. Advanced mods and owner 0 add none.
    void alias_link(KilnHandle link, KilnOwner o) const {
        if (!env.add_link_alias || !env.owner_name || link == 0 || o == 0 || owner_is_adv_mod(o) || !owner_is_alive(o))
            return;
        if (env.owner_may_alias && !env.owner_may_alias(env.ctx, o)) return;
        const std::string n = env.owner_name(env.ctx, o);
        if (!n.empty()) env.add_link_alias(env.ctx, link, n);
    }

    std::string name_of_owner(KilnOwner o) const {
        if (env.owner_name) {
            std::string n = env.owner_name(env.ctx, o);
            if (!n.empty()) return n;
        }
        return o == 0 ? std::string("kiln") : ("owner:" + std::to_string(o));
    }

    bool capability_enabled(std::string_view cap) const {
        if (cap.empty()) return true;
        return !env.feature_on || env.feature_on(env.ctx, cap);
    }

    static std::shared_ptr<const EntryPlan> build_entry_plan(const std::vector<std::shared_ptr<SubRecord>>& subs) {
        auto p = std::make_shared<EntryPlan>();
        for (const auto& s : subs) {
            if (!s->active.load(std::memory_order_acquire)) continue;
            switch (s->phase) {
                case KILN_GF_PHASE_BEFORE: p->before.push_back(s); break;
                case KILN_GF_PHASE_OVERRIDE: p->overrides.push_back(s); break;
                case KILN_GF_PHASE_AFTER: p->after.push_back(s); break;
                case KILN_GF_PHASE_OBSERVE: p->observe.push_back(s); break;
                default: break;
            }
        }
        // before: priority DESC, seq ASC (outermost first: 110 -> 100 -> 90 -> 0)
        std::sort(p->before.begin(), p->before.end(), [](const auto& a, const auto& b) {
            return a->priority != b->priority ? a->priority > b->priority : a->seq < b->seq;
        });
        // overrides: seq ASC (overrides.back() is later-wins)
        std::sort(p->overrides.begin(), p->overrides.end(), [](const auto& a, const auto& b) {
            return a->seq < b->seq;
        });
        // after: priority ASC, seq DESC (LIFO nesting: 0 -> 90 -> 100 -> 110)
        std::sort(p->after.begin(), p->after.end(), [](const auto& a, const auto& b) {
            return a->priority != b->priority ? a->priority < b->priority : a->seq > b->seq;
        });
        // observe: priority DESC, seq ASC
        std::sort(p->observe.begin(), p->observe.end(), [](const auto& a, const auto& b) {
            return a->priority != b->priority ? a->priority > b->priority : a->seq < b->seq;
        });
        return p;
    }

    static std::shared_ptr<const TapPlan> build_tap_plan(const std::vector<std::shared_ptr<TapSubRecord>>& subs) {
        auto p = std::make_shared<TapPlan>();
        for (const auto& s : subs) {
            if (!s->active.load(std::memory_order_acquire)) continue;
            p->subs.push_back(s);
        }
        std::sort(p->subs.begin(), p->subs.end(), [](const auto& a, const auto& b) {
            return a->priority != b->priority ? a->priority > b->priority : a->seq < b->seq;
        });
        return p;
    }

    // Builds and publishes a function's / tap's new plan (mu held). The replaced plan goes to `old_out`; the caller hands
    // it to ebr::retire after releasing mu (never just drops it: a dispatch may still be reading it).
    static void publish_entry_plan(FuncState& fs, std::shared_ptr<const EntryPlan>& old_out) {
        auto np = build_entry_plan(fs.subs);
        old_out = std::move(fs.plan);
        fs.plan = std::move(np);
        fs.plan_raw.store(fs.plan.get(), std::memory_order_seq_cst);
        fs.live_subs.store(plan_size(*fs.plan), std::memory_order_relaxed);
    }
    static void publish_tap_plan(TapState& tap, std::shared_ptr<const TapPlan>& old_out) {
        auto np = build_tap_plan(tap.subs);
        old_out = std::move(tap.plan);
        tap.plan = std::move(np);
        tap.plan_raw.store(tap.plan.get(), std::memory_order_seq_cst);
        tap.live_subs.store(static_cast<uint32_t>(tap.plan->subs.size()), std::memory_order_relaxed);
    }
    static uint32_t plan_size(const EntryPlan& p) noexcept {
        return static_cast<uint32_t>(p.before.size() + p.overrides.size() + p.after.size() + p.observe.size());
    }

    uint32_t compute_func_state(const FuncState& fn, bool cap_on) const noexcept {
        if (!side_matches(env.side, fn.desc.side)) return KILN_GF_STATE_UNAVAILABLE;
        if (fn.hooked) return KILN_GF_STATE_HOOKED;
        if (!cap_on) return KILN_GF_STATE_UNAVAILABLE;
        if (fn.address != 0) return KILN_GF_STATE_RESOLVED;
        return KILN_GF_STATE_UNRESOLVED;
    }

    uint32_t compute_tap_state(const FuncState& fn, const TapState& tap, bool cap_on) const noexcept {
        if (!side_matches(env.side, fn.desc.side)) return KILN_GF_STATE_UNAVAILABLE;
        if (tap.hooked) return KILN_GF_STATE_HOOKED;
        if (!cap_on) return KILN_GF_STATE_UNAVAILABLE;
        if (tap.address != 0) return KILN_GF_STATE_RESOLVED;
        return KILN_GF_STATE_UNRESOLVED;
    }

    // Lock-free state (info(), state(), the generated is_resolved()): address and hook are set once, never cleared.
    uint32_t func_state_fast(const FuncState& fn) const {
        if (!side_matches(env.side, fn.desc.side)) return KILN_GF_STATE_UNAVAILABLE;
        if (fn.hook_handle.load(std::memory_order_acquire) != 0) return KILN_GF_STATE_HOOKED;
        if (!capability_enabled(fn.capability)) return KILN_GF_STATE_UNAVAILABLE;
        return fn.address_fast.load(std::memory_order_acquire) != 0 ? KILN_GF_STATE_RESOLVED : KILN_GF_STATE_UNRESOLVED;
    }

    uint32_t tap_state_fast(const FuncState& fn, const TapState& tap) const {
        if (!side_matches(env.side, fn.desc.side)) return KILN_GF_STATE_UNAVAILABLE;
        if (tap.hook_handle.load(std::memory_order_acquire) != 0) return KILN_GF_STATE_HOOKED;
        if (!capability_enabled(tap.capability)) return KILN_GF_STATE_UNAVAILABLE;
        return tap.address_fast.load(std::memory_order_acquire) != 0 ? KILN_GF_STATE_RESOLVED : KILN_GF_STATE_UNRESOLVED;
    }

    void fill_func_info(uint32_t idx, KilnGameFuncInfo* out) {
        const FuncState& fn = funcs[idx];
        std::memset(out, 0, sizeof(KilnGameFuncInfo));
        out->size = sizeof(KilnGameFuncInfo);
        out->stable_id = fn.desc.stable_id;
        out->side = fn.desc.side;
        out->thread = fn.desc.thread;
        out->stability = fn.desc.stability;
        out->modes = fn.desc.modes;
        out->tap_count = static_cast<uint32_t>(fn.taps.size());
        // Lock-free (the counts are the published plan's).
        const uintptr_t addr = fn.address_fast.load(std::memory_order_acquire);
        out->state = func_state_fast(fn);
        {
            ebr::ReadGuard guard;
            std::shared_ptr<const EntryPlan> pinned;  // only without a reader slot
            const EntryPlan* plan = nullptr;
            if (guard.active()) {
                plan = fn.plan_raw.load(std::memory_order_seq_cst);
            } else {
                std::lock_guard l(mu);
                pinned = fn.plan;
                plan = pinned.get();
            }
            const uint32_t ov_cnt = static_cast<uint32_t>(plan->overrides.size());
            out->subscriber_count = plan_size(*plan);
            out->override_count = ov_cnt;
            out->conflict_count = ov_cnt >= 2 ? 1u : 0u;
        }
        out->address = addr;
        out->rva = addr != 0 ? compute_rva(addr, env.image_base, env.image_size) : 0;
        copy_field(out->id, fn.id);
        copy_field(out->symbol, fn.symbol);
        copy_field(out->capability, fn.capability);
        copy_field(out->display_name, fn.display_name);
    }

    void fill_tap_info(uint32_t func_idx, uint32_t tap_idx, KilnGameFuncTapInfo* out) {
        const FuncState& fn = funcs[func_idx];
        const TapState& tap = fn.taps[tap_idx];
        const bool cap_on = capability_enabled(tap.capability);
        std::memset(out, 0, sizeof(KilnGameFuncTapInfo));
        out->size = sizeof(KilnGameFuncTapInfo);
        out->func_id = fn.desc.stable_id;
        out->tap_index = tap_idx;
        out->mode = tap.desc.mode;
        out->checked = tap.desc.checked ? 1u : 0u;
        out->read_mask = tap.desc.read_mask;
        out->write_mask = tap.desc.write_mask;
        {
            std::lock_guard l(mu);
            out->state = compute_tap_state(fn, tap, cap_on);
            uint32_t sub_cnt = 0;
            for (const auto& s : tap.subs) {
                if (s->active.load(std::memory_order_acquire)) ++sub_cnt;
            }
            out->subscriber_count = sub_cnt;
            out->address = tap.address;
            out->rva = tap.rva;
        }
        copy_field(out->name, tap.name);
        copy_field(out->symbol, tap.symbol);
        copy_field(out->capability, tap.capability);
    }

    uintptr_t ensure_func_resolved(uint32_t func_idx) {
        FuncState& fn = funcs[func_idx];
        if (const uintptr_t a = fn.address_fast.load(std::memory_order_acquire)) return a;  // set once, never cleared
        {
            std::lock_guard l(mu);
            if (fn.address != 0) return fn.address;
        }
        if (!env.resolve_symbol || fn.symbol.empty() || !side_matches(env.side, fn.desc.side)) return 0;
        uintptr_t addr = 0;
        if (!env.resolve_symbol(env.ctx, fn.symbol, &addr) || addr == 0) return 0;
        std::lock_guard l(mu);
        if (fn.address == 0) {
            fn.address = addr;
            fn.rva = compute_rva(addr, env.image_base, env.image_size);
            fn.address_fast.store(addr, std::memory_order_release);
        }
        return fn.address;
    }

    uintptr_t ensure_tap_resolved(uint32_t func_idx, uint32_t tap_idx) {
        FuncState& fn = funcs[func_idx];
        TapState& tap = fn.taps[tap_idx];
        {
            std::lock_guard l(mu);
            if (tap.address != 0) return tap.address;
        }
        if (!env.resolve_symbol || tap.symbol.empty() || !side_matches(env.side, fn.desc.side)) return 0;
        uintptr_t addr = 0;
        if (!env.resolve_symbol(env.ctx, tap.symbol, &addr) || addr == 0) return 0;
        std::lock_guard l(mu);
        if (tap.address == 0) {
            tap.address = addr;
            tap.rva = compute_rva(addr, env.image_base, env.image_size);
            tap.address_fast.store(addr, std::memory_order_release);
        }
        return tap.address;
    }

    // A subscriber faulted. Like a kiln.hooks link, it is switched off and the fault does not reach the game; it is
    // logged through env.report_fault. Every other subscription its owner holds on the same function goes with it,
    // entry stages and taps alike (not for owner 0, which Kiln-internal callers without an owner of their own share):
    // halves of a pair (BEFORE/AFTER, tap/AFTER) depend on each other, and one half left running alone keeps redoing
    // or undoing what nothing pairs with any more (a BEFORE that turns collision off with its restoring AFTER gone).
    // They are switched off at once: later stages of the call in flight skip them too. Each one switched off gets its
    // on_disabled (if it gave one) once, after report_fault, outside every lock, before its destroy_user can run.
    void disable_faulted(uint32_t func_idx, KilnOwner owner, KilnHandle handle, std::string_view where) {
        FuncState& fn = funcs[func_idx];
        auto hit = [owner, handle](KilnHandle h, KilnOwner o) { return h == handle || (owner != 0 && o == owner); };

        // Everything that allocates happens before the first change, so a throw leaves the subscriptions as they were.
        std::vector<std::shared_ptr<SubRecord>> keep;
        std::shared_ptr<const EntryPlan> new_plan;
        struct TapChange {
            size_t tap_idx = 0;
            std::vector<std::shared_ptr<TapSubRecord>> keep;
            std::shared_ptr<const TapPlan> new_plan;
            std::shared_ptr<const TapPlan> old_plan;
        };
        std::vector<TapChange> tap_changes;
        std::vector<std::shared_ptr<SubRecord>> old_subs;  // destroyed (destroy_user) outside mu
        std::vector<std::vector<std::shared_ptr<TapSubRecord>>> old_tap_subs;
        std::shared_ptr<const EntryPlan> old_plan;
        struct Disabled {
            KilnGameFuncDisabledFn fn = nullptr;
            KilnHandle handle = 0;
            void* user = nullptr;
            std::shared_ptr<const void> record;  // keeps destroy_user(user) from running before fn(handle, user)
        };
        std::vector<Disabled> notify;
        std::string label, owner_label;
        uint32_t removed = 0;
        {
            std::lock_guard l(mu);
            bool entry_hit = false;
            size_t hits = 0;
            for (const auto& s : fn.subs) {
                const bool h = hit(s->handle, s->owner);
                entry_hit = entry_hit || h;
                if (h && s->on_disabled) ++hits;
                if (s->handle == handle) {
                    label = s->label;
                    owner_label = s->owner_name;
                }
            }
            for (const TapState& tap : fn.taps)
                for (const auto& s : tap.subs) {
                    if (hit(s->handle, s->owner) && s->on_disabled) ++hits;
                    if (s->handle == handle) {
                        label = s->label;
                        owner_label = s->owner_name;
                    }
                }
            notify.reserve(hits);
            if (entry_hit) {
                keep.reserve(fn.subs.size());
                for (const auto& s : fn.subs)
                    if (!hit(s->handle, s->owner)) keep.push_back(s);
                new_plan = build_entry_plan(keep);
            }
            for (size_t t = 0; t < fn.taps.size(); ++t) {
                const TapState& tap = fn.taps[t];
                bool tap_hit = false;
                for (const auto& s : tap.subs) tap_hit = tap_hit || hit(s->handle, s->owner);
                if (!tap_hit) continue;
                TapChange& c = tap_changes.emplace_back();
                c.tap_idx = t;
                c.keep.reserve(tap.subs.size());
                for (const auto& s : tap.subs)
                    if (!hit(s->handle, s->owner)) c.keep.push_back(s);
                c.new_plan = build_tap_plan(c.keep);
            }
            old_tap_subs.reserve(tap_changes.size());

            // Commit (nothing below throws).
            auto drop = [&](auto& rec) {
                rec->active.store(false, std::memory_order_release);
                if (rec->handle == handle) rec->faulted.store(true, std::memory_order_release);
                handles.erase(rec->handle);
                if (rec->on_disabled) notify.push_back(Disabled{rec->on_disabled, rec->handle, rec->user, rec});
                ++removed;
            };
            if (entry_hit) {
                for (auto& s : fn.subs)
                    if (hit(s->handle, s->owner)) drop(s);
                old_subs.swap(fn.subs);
                fn.subs.swap(keep);
                old_plan = std::move(fn.plan);
                fn.plan = std::move(new_plan);
                fn.plan_raw.store(fn.plan.get(), std::memory_order_seq_cst);
                fn.live_subs.store(plan_size(*fn.plan), std::memory_order_relaxed);
            }
            for (TapChange& c : tap_changes) {
                TapState& tap = fn.taps[c.tap_idx];
                for (auto& s : tap.subs)
                    if (hit(s->handle, s->owner)) drop(s);
                old_tap_subs.emplace_back().swap(tap.subs);
                tap.subs.swap(c.keep);
                c.old_plan = std::move(tap.plan);
                tap.plan = std::move(c.new_plan);
                tap.plan_raw.store(tap.plan.get(), std::memory_order_seq_cst);
                tap.live_subs.store(static_cast<uint32_t>(tap.plan->subs.size()), std::memory_order_relaxed);
            }
        }
        if (removed == 0) return;  // already removed (another thread's fault, an unsubscribe or a revoke)
        old_subs.clear();
        old_tap_subs.clear();
        ebr::retire(std::move(old_plan));
        for (TapChange& c : tap_changes) ebr::retire(std::move(c.old_plan));
        if (env.notify_changed) env.notify_changed(env.ctx);
        if (env.report_fault) {
            GameFunctionFault f;
            f.func_id = fn.id;
            f.where = where;
            f.owner = owner;
            f.owner_name = owner_label;
            f.label = label;
            f.handle = handle;
            f.also_disabled = removed - 1;
            env.report_fault(env.ctx, f);
        }
        for (const Disabled& d : notify) {
            try {
                d.fn(d.handle, d.user);
            } catch (...) {
            }
        }
    }

    static std::string tap_where(const TapState& tap, uint32_t mode) {
        return "tap " + tap.name + (mode == KILN_GF_TAP_OBSERVE ? " (observe)" : " (modify)");
    }

    bool invoke_sub(KilnGameFuncFn fn, KilnGameFuncCall* call, void* user,
                    volatile const bool* in_original = nullptr, void* account = nullptr) const {
        if (account && env.timed_invoke_sub) return env.timed_invoke_sub(env.ctx, account, fn, call, user, in_original);
        if (env.guarded_invoke_sub) return env.guarded_invoke_sub(env.ctx, fn, call, user, in_original);
        fn(call, user);
        return true;
    }

    bool invoke_tap(KilnGameTapFn fn, KilnRegisters* regs, uintptr_t caller, void* user, void* account = nullptr) const {
        if (account && env.timed_invoke_tap) return env.timed_invoke_tap(env.ctx, account, fn, regs, caller, user);
        if (env.guarded_invoke_tap) return env.guarded_invoke_tap(env.ctx, fn, regs, caller, user);
        fn(regs, caller, user);
        return true;
    }

    KilnResult run_original(uint32_t func_idx, const std::shared_ptr<FakeRecord>& fake, KilnCallFrame* frame,
                            OrigMode orig_mode, uintptr_t direct_target, uint32_t nstack) {
        if (fake && fake->fn) return fake->fn(frame, fake->user);
        if (orig_mode == OrigMode::LiveHook) {
            if (env.call_original_frame) return env.call_original_frame(env.ctx, frame);
            return KILN_OK;
        }
        if (orig_mode == OrigMode::DirectTarget) {
            uintptr_t call_addr = direct_target;
            KilnHandle cont_link = 0;  // set when call_addr is the continuation (the entry stub is skipped)
            const KilnHandle entry_hook = funcs[func_idx].hook_handle.load(std::memory_order_acquire);
            if (entry_hook != 0 && env.entry_continuation) {
                const uintptr_t cont = env.entry_continuation(env.ctx, entry_hook);
                if (cont != 0) {
                    call_addr = cont;
                    cont_link = entry_hook;
                }
            }
            if (call_addr == 0 || !env.call_with_frame) return KILN_ERR_UNAVAILABLE;
            CallerScope caller_scope(env, cont_link);
            if (!env.call_with_frame(env.ctx, call_addr, frame, nstack)) {
                funcs[func_idx].fault_count.fetch_add(1, std::memory_order_relaxed);
                return KILN_GF_ERR_FAULTED;
            }
            return KILN_OK;
        }
        return KILN_OK;
    }

    // Returns true if a new patch at `target` would share bytes with another active hook (entry or tap) without
    // starting at the same address: `target` lies inside the other hook's patch (its real length when installed, else
    // kMinPatchBytes), or the other hook starts inside the first kMinPatchBytes of `target` (the new patch's real length
    // is known only once it is written). Exact same address (diff == 0) is allowed: kiln.hooks chains links at one
    // address cleanly.
    bool has_overlapping_hook_locked(uintptr_t target, uint32_t skip_func, uint32_t skip_tap,
                                     bool skip_is_tap) const noexcept {
        if (target == 0) return false;
        auto overlaps = [target](uintptr_t other, size_t other_len) noexcept -> bool {
            if (other == 0 || other == target) return false;
            if (target < other) return other - target < kMinPatchBytes;
            return target - other < std::max<uintptr_t>(other_len, kMinPatchBytes);
        };
        for (uint32_t fi = 0; fi < funcs.size(); ++fi) {
            const auto& fn = funcs[fi];
            if (!(!skip_is_tap && fi == skip_func)) {
                if ((fn.hooked || !fn.subs.empty()) && overlaps(fn.address, fn.patch_len)) return true;
            }
            for (uint32_t ti = 0; ti < fn.taps.size(); ++ti) {
                if (skip_is_tap && fi == skip_func && ti == skip_tap) continue;
                const auto& other = fn.taps[ti];
                if ((other.hooked || !other.subs.empty()) && overlaps(other.address, other.patch_len)) return true;
            }
        }
        return false;
    }

    // After a physical install: how many bytes it overwrote (outside mu: the host reads its own patch records).
    size_t installed_patch_len(uintptr_t target) const {
        return env.patch_len ? env.patch_len(env.ctx, target) : 0;
    }

    // F7: Kiln calls an entry continuation directly, past the entry stub that records the game caller for the links
    // after the multiplexer's (kiln.hooks caller()). Without this they would read whatever the last real call on this
    // thread left there. There is no game caller for a call Kiln makes, so they read 0 ("unknown"), as the multiplexer's
    // own subscribers do for call_ex; the old value is put back after (a nested call must not change the outer one's).
    struct CallerScope {
        const Env& env;
        KilnHandle link = 0;
        uintptr_t prev = 0;
        CallerScope(const Env& e, KilnHandle l) noexcept : env(e), link(e.exchange_caller ? l : 0) {
            if (link) prev = env.exchange_caller(env.ctx, link, 0);
        }
        ~CallerScope() {
            if (link) env.exchange_caller(env.ctx, link, prev);
        }
        CallerScope(const CallerScope&) = delete;
        CallerScope& operator=(const CallerScope&) = delete;
    };

    KilnResult dispatch_entry_impl(uint32_t func_idx, KilnCallFrame* frame, uintptr_t caller, OrigMode orig_mode,
                                   uintptr_t direct_target = 0, bool filter_priority = false,
                                   int32_t below_priority = 0,
                                   const std::shared_ptr<FakeRecord>* pinned_fake = nullptr);
};

// ---- Construction / Destruction -------------------------------------------------------------------------------------

GameFunctionsCore::GameFunctionsCore(const Env& env)
    : GameFunctionsCore(env, functions_schema::kFunctions, functions_schema::kFunctionCount, functions_schema::kSigs) {}

GameFunctionsCore::GameFunctionsCore(const Env& env, const functions_schema::FuncDesc* funcs, size_t count,
                                     const KilnSig* sigs)
    : impl_(std::make_unique<Impl>()) {
    impl_->owner_core = this;
    impl_->env = env;
    if (!funcs) count = 0;
    impl_->count_lines = static_cast<uint32_t>((count + 7) / 8);
    impl_->call_counts = std::make_unique<Impl::CountLine[]>(size_t{Impl::kCountStripes} * impl_->count_lines + 1);

    for (size_t i = 0; i < count; ++i) {
        const auto& fd = funcs[i];
        auto& fs = impl_->funcs.emplace_back();
        fs.core = this;
        fs.index = static_cast<uint32_t>(i);
        fs.desc = fd;
        if (sigs) {
            fs.has_sig = true;
            fs.sig = sigs[i];
        }
        fs.id = safe_cstr(fd.id);
        fs.display_name = safe_cstr(fd.display_name);
        fs.symbol = safe_cstr(fd.symbol);
        fs.capability = safe_cstr(fd.capability);

        if (!fs.id.empty()) impl_->by_id.emplace(fs.id, fs.index);
        const bool this_side = side_matches(impl_->env.side, fd.side);
        if (!fs.symbol.empty()) {
            auto [it, inserted] = impl_->by_symbol.emplace(fs.symbol, fs.index);
            if (!inserted && this_side && !side_matches(impl_->env.side, impl_->funcs[it->second].desc.side)) {
                it->second = fs.index;
            }
        }
        if (fd.stable_id != 0) impl_->by_stable_id.emplace(fd.stable_id, fs.index);

        const uint32_t tcount = fd.taps ? fd.tap_count : 0u;
        for (uint32_t ti = 0; ti < tcount; ++ti) {
            const auto& td = fd.taps[ti];
            auto& ts = fs.taps.emplace_back();
            ts.core = this;
            ts.func_idx = fs.index;
            ts.tap_idx = ti;
            ts.desc = td;
            ts.name = safe_cstr(td.name);
            ts.symbol = safe_cstr(td.symbol);
            ts.capability = safe_cstr(td.capability);
            if (ts.capability.empty()) ts.capability = fs.capability;
            if (!ts.symbol.empty()) {
                auto [tit, tinserted] = impl_->tap_by_symbol.emplace(ts.symbol, std::make_pair(fs.index, ti));
                if (!tinserted && this_side &&
                    !side_matches(impl_->env.side, impl_->funcs[tit->second.first].desc.side)) {
                    tit->second = std::make_pair(fs.index, ti);
                }
            }
        }
    }

    refresh_resolution();
}

GameFunctionsCore::~GameFunctionsCore() {
    GameFunctionsCore* expected = this;
    g_bound_core.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
    ebr::reclaim();  // this core's replaced plans (nothing dispatches into a core being destroyed)
}

void GameFunctionsCore::refresh_resolution() {
    if (!impl_->env.resolve_symbol) return;

    struct Pending {
        bool is_tap = false;
        uint32_t func_idx = 0;
        uint32_t tap_idx = 0;
        std::string symbol;
    };
    std::vector<Pending> todo;
    {
        std::lock_guard l(impl_->mu);
        for (uint32_t i = 0; i < impl_->funcs.size(); ++i) {
            const auto& fn = impl_->funcs[i];
            if (!side_matches(impl_->env.side, fn.desc.side)) continue;
            if (fn.address == 0 && !fn.symbol.empty()) todo.push_back({false, i, 0, fn.symbol});
            for (uint32_t t = 0; t < fn.taps.size(); ++t) {
                const auto& tap = fn.taps[t];
                if (tap.address == 0 && !tap.symbol.empty()) todo.push_back({true, i, t, tap.symbol});
            }
        }
    }
    if (todo.empty()) return;

    std::vector<std::pair<Pending, uintptr_t>> resolved;
    resolved.reserve(todo.size());
    for (const auto& item : todo) {
        uintptr_t addr = 0;
        if (impl_->env.resolve_symbol(impl_->env.ctx, item.symbol, &addr) && addr != 0) {
            resolved.emplace_back(item, addr);
        }
    }
    if (resolved.empty()) return;

    std::lock_guard l(impl_->mu);
    for (const auto& [item, addr] : resolved) {
        const uintptr_t rva = compute_rva(addr, impl_->env.image_base, impl_->env.image_size);
        if (!item.is_tap) {
            auto& fn = impl_->funcs[item.func_idx];
            if (fn.address == 0) {
                fn.address = addr;
                fn.rva = rva;
                fn.address_fast.store(addr, std::memory_order_release);
            }
        } else {
            auto& tap = impl_->funcs[item.func_idx].taps[item.tap_idx];
            if (tap.address == 0) {
                tap.address = addr;
                tap.rva = rva;
                tap.address_fast.store(addr, std::memory_order_release);
            }
        }
    }
}

// ---- Lookup & Enumeration -------------------------------------------------------------------------------------------

KilnResult GameFunctionsCore::find(KilnStr id, KilnGameFuncInfo* out) {
    if (!out || out->size < sizeof(KilnGameFuncInfo) || !str_valid(id) || id.len == 0)
        return KILN_ERR_INVALID_ARGUMENT;
    const auto it = impl_->by_id.find(std::string(sv(id)));
    if (it == impl_->by_id.end()) return KILN_ERR_NOT_FOUND;
    impl_->fill_func_info(it->second, out);
    return KILN_OK;
}

KilnResult GameFunctionsCore::find_by_symbol(KilnStr symbol, KilnGameFuncInfo* out) {
    if (!out || out->size < sizeof(KilnGameFuncInfo) || !str_valid(symbol) || symbol.len == 0)
        return KILN_ERR_INVALID_ARGUMENT;
    const auto it = impl_->by_symbol.find(std::string(sv(symbol)));
    if (it == impl_->by_symbol.end()) return KILN_ERR_NOT_FOUND;
    impl_->fill_func_info(it->second, out);
    return KILN_OK;
}

KilnResult GameFunctionsCore::info(uint32_t stable_id, KilnGameFuncInfo* out) {
    if (!out || out->size < sizeof(KilnGameFuncInfo)) return KILN_ERR_INVALID_ARGUMENT;
    const auto it = impl_->by_stable_id.find(stable_id);
    if (it == impl_->by_stable_id.end()) return KILN_ERR_NOT_FOUND;
    impl_->fill_func_info(it->second, out);
    return KILN_OK;
}

uint32_t GameFunctionsCore::count() const noexcept { return static_cast<uint32_t>(impl_->funcs.size()); }

KilnResult GameFunctionsCore::at(uint32_t index, KilnGameFuncInfo* out) {
    if (!out || out->size < sizeof(KilnGameFuncInfo)) return KILN_ERR_INVALID_ARGUMENT;
    if (index >= impl_->funcs.size()) return KILN_ERR_NOT_FOUND;
    impl_->fill_func_info(index, out);
    return KILN_OK;
}

KilnResult GameFunctionsCore::tap_info(uint32_t stable_id, uint32_t tap_index, KilnGameFuncTapInfo* out) {
    if (!out || out->size < sizeof(KilnGameFuncTapInfo)) return KILN_ERR_INVALID_ARGUMENT;
    const auto it = impl_->by_stable_id.find(stable_id);
    if (it == impl_->by_stable_id.end()) return KILN_ERR_NOT_FOUND;
    const auto& fn = impl_->funcs[it->second];
    if (tap_index >= fn.taps.size()) return KILN_ERR_NOT_FOUND;
    impl_->fill_tap_info(it->second, tap_index, out);
    return KILN_OK;
}

uint32_t GameFunctionsCore::state(uint32_t stable_id) const noexcept {
    const auto it = impl_->by_stable_id.find(stable_id);
    if (it == impl_->by_stable_id.end()) return KILN_GF_STATE_UNRESOLVED;
    try {
        return impl_->func_state_fast(impl_->funcs[it->second]);
    } catch (...) {  // a host feature_on that throws: report what an unknown id reports
        return KILN_GF_STATE_UNRESOLVED;
    }
}

uint32_t GameFunctionsCore::tap_state(uint32_t stable_id, uint32_t tap_index) const noexcept {
    const auto it = impl_->by_stable_id.find(stable_id);
    if (it == impl_->by_stable_id.end()) return KILN_GF_STATE_UNRESOLVED;
    const auto& fn = impl_->funcs[it->second];
    if (tap_index >= fn.taps.size()) return KILN_GF_STATE_UNRESOLVED;
    try {
        return impl_->tap_state_fast(fn, fn.taps[tap_index]);
    } catch (...) {
        return KILN_GF_STATE_UNRESOLVED;
    }
}

// ---- Subscriptions & Multiplexing -----------------------------------------------------------------------------------

KilnResult GameFunctionsCore::subscribe(KilnOwner owner, const KilnGameFuncSubDesc* desc, KilnGameFuncFn fn,
                                        void* user, KilnHandle* out) {
    // 48: the v1 descriptor; on_disabled is read only when the caller's descriptor has it.
    if (!desc || desc->size < offsetof(KilnGameFuncSubDesc, on_disabled) || !fn || !str_valid(desc->label))
        return KILN_ERR_INVALID_ARGUMENT;
    const KilnGameFuncDisabledFn on_disabled =
        desc->size >= offsetof(KilnGameFuncSubDesc, on_disabled) + sizeof(desc->on_disabled) ? desc->on_disabled
                                                                                            : nullptr;
    if ((desc->flags & ~kKnownSubFlags) != 0) return KILN_ERR_INVALID_ARGUMENT;
    const uint32_t req_mode = phase_required_mode(desc->phase);
    if (req_mode == 0u) return KILN_ERR_INVALID_ARGUMENT;

    if (!impl_->owner_is_alive(owner)) return KILN_ERR_REVOKED;

    const auto it = impl_->by_stable_id.find(desc->func_id);
    if (it == impl_->by_stable_id.end()) return KILN_ERR_NOT_FOUND;
    const uint32_t func_idx = it->second;
    auto& fs = impl_->funcs[func_idx];

    if (!side_matches(impl_->env.side, fs.desc.side)) return KILN_GF_ERR_WRONG_SIDE;

    const bool adv_mod = ((desc->flags & KILN_GF_SUB_ADVANCED_MOD) != 0) || impl_->owner_is_adv_mod(owner);
    if (adv_mod && fs.desc.stability != KILN_GF_STABILITY_ADVANCED) return KILN_GF_ERR_STABILITY_DENIED;

    if ((fs.desc.modes & req_mode) == 0) return KILN_GF_ERR_MODE_DENIED;

    const std::string owner_label = impl_->name_of_owner(owner);
    const std::string sub_label = desc->label.len ? std::string(sv(desc->label)) : fs.id;

    std::shared_ptr<const EntryPlan> old_plan;
    KilnHandle handle = 0;
    {
        // Serialize physical hook installation on first subscriber without holding mu_ during hook install,
        // and release install_mu_ before destroying old_plan (which may invoke destroy_user) or notify_changed.
        std::lock_guard ilock(impl_->install_mu);

        bool first_on_func = false;
        bool need_install = false;
        {
            std::lock_guard l(impl_->mu);
            first_on_func = !fs.hooked && fs.subs.empty();
            need_install = !fs.hooked && impl_->env.install_entry_hook != nullptr;
        }

        uintptr_t target = 0;
        if (first_on_func || need_install) {
            target = impl_->ensure_func_resolved(func_idx);
        }

        if (first_on_func && target != 0) {
            std::lock_guard l(impl_->mu);
            if (impl_->has_overlapping_hook_locked(target, func_idx, 0u, false)) return KILN_ERR_UNAVAILABLE;
        }

        if (need_install) {
            if (!impl_->capability_enabled(fs.capability)) return KILN_ERR_UNAVAILABLE;
            if (target == 0) return KILN_ERR_UNAVAILABLE;
            const bool checked = (desc->flags & KILN_GF_SUB_CHECKED) != 0;
            const uint32_t sret_size = fs.desc.sret ? fs.desc.ret_size : 0u;
            KilnHandle link_h = 0;
            const KilnResult hrc = impl_->env.install_entry_hook(
                impl_->env.ctx, func_idx, target, fs.desc.stack_args, sret_size, checked,
                &Impl::entry_trampoline, &fs, &link_h);
            if (hrc != KILN_OK) return hrc;
            fs.hook_handle.store(link_h, std::memory_order_release);
            const size_t plen = impl_->installed_patch_len(target);
            std::lock_guard l(impl_->mu);
            fs.hooked = true;
            fs.patch_len = plen;
        }

        void* const account = impl_->env.subscriber_account
                                  ? impl_->env.subscriber_account(impl_->env.ctx, fs.hook_handle.load(std::memory_order_acquire),
                                                                  owner_label, fs.id)
                                  : nullptr;
        // Build subscriber record; assign destroy_user only at final commit so errors never invoke destroy_user.
        auto rec = std::make_shared<SubRecord>();
        rec->account = account;
        rec->owner = owner;
        rec->phase = desc->phase;
        rec->priority = desc->priority;
        rec->owner_name = owner_label;
        rec->label = sub_label;
        rec->fn = fn;
        rec->user = user;

        std::lock_guard l(impl_->mu);
        if (!impl_->owner_is_alive(owner)) return KILN_ERR_REVOKED;
        handle = impl_->next_handle++;
        rec->handle = handle;
        rec->seq = impl_->next_seq++;
        fs.subs.push_back(rec);
        try {
            impl_->handles.emplace(handle, HandleEntry{HandleKind::Entry, func_idx, 0});
            Impl::publish_entry_plan(fs, old_plan);
        } catch (...) {
            fs.subs.pop_back();
            impl_->handles.erase(handle);
            throw;
        }
        // Final non-throwing commit point: transfer user destructor ownership now that KILN_OK is guaranteed.
        rec->destroy_user = desc->destroy_user;
        rec->on_disabled = on_disabled;
    }
    ebr::retire(std::move(old_plan));
    impl_->alias_link(fs.hook_handle.load(std::memory_order_acquire), owner);
    if (out) *out = handle;
    if (impl_->env.notify_changed) impl_->env.notify_changed(impl_->env.ctx);
    return KILN_OK;
}

KilnResult GameFunctionsCore::subscribe_tap(KilnOwner owner, const KilnGameFuncTapDesc* desc, KilnGameTapFn fn,
                                            void* user, KilnHandle* out) {
    if (!desc || desc->size < offsetof(KilnGameFuncTapDesc, on_disabled) || !fn || !str_valid(desc->label))
        return KILN_ERR_INVALID_ARGUMENT;
    const KilnGameFuncDisabledFn on_disabled =
        desc->size >= offsetof(KilnGameFuncTapDesc, on_disabled) + sizeof(desc->on_disabled) ? desc->on_disabled
                                                                                            : nullptr;
    if ((desc->flags & ~kKnownSubFlags) != 0) return KILN_ERR_INVALID_ARGUMENT;
    if (desc->mode != KILN_GF_TAP_OBSERVE && desc->mode != KILN_GF_TAP_MODIFY) return KILN_ERR_INVALID_ARGUMENT;

    if (!impl_->owner_is_alive(owner)) return KILN_ERR_REVOKED;

    const auto it = impl_->by_stable_id.find(desc->func_id);
    if (it == impl_->by_stable_id.end()) return KILN_ERR_NOT_FOUND;
    const uint32_t func_idx = it->second;
    auto& fs = impl_->funcs[func_idx];
    if (desc->tap_index >= fs.taps.size()) return KILN_ERR_NOT_FOUND;
    auto& tap = fs.taps[desc->tap_index];

    if (!side_matches(impl_->env.side, fs.desc.side)) return KILN_GF_ERR_WRONG_SIDE;

    const bool adv_mod = ((desc->flags & KILN_GF_SUB_ADVANCED_MOD) != 0) || impl_->owner_is_adv_mod(owner);
    if (adv_mod && fs.desc.stability != KILN_GF_STABILITY_ADVANCED) return KILN_GF_ERR_STABILITY_DENIED;

    // KILN_GF_TAP_MODIFY requires tap.mode == MODIFY; KILN_GF_TAP_OBSERVE is allowed on both observe and modify taps.
    if (desc->mode == KILN_GF_TAP_MODIFY && tap.desc.mode != KILN_GF_TAP_MODIFY) return KILN_GF_ERR_MODE_DENIED;

    const std::string owner_label = impl_->name_of_owner(owner);
    const std::string sub_label = desc->label.len ? std::string(sv(desc->label)) : (fs.id + "#" + tap.name);

    std::shared_ptr<const TapPlan> old_plan;
    KilnHandle handle = 0;
    {
        std::lock_guard ilock(impl_->install_mu);

        bool first_on_tap = false;
        bool need_install = false;
        {
            std::lock_guard l(impl_->mu);
            first_on_tap = !tap.hooked && tap.subs.empty();
            need_install = !tap.hooked && impl_->env.install_tap_hook != nullptr;
        }

        uintptr_t target = 0;
        if (first_on_tap || need_install) {
            target = impl_->ensure_tap_resolved(func_idx, desc->tap_index);
        }

        // Refuse overlapping patch bytes with any other active tap or hooked entry (has_overlapping_hook_locked).
        // Exact same address (target == other) is explicitly allowed (kiln.hooks chains cleanly on one physical MidHook).
        if (first_on_tap && target != 0) {
            std::lock_guard l(impl_->mu);
            if (impl_->has_overlapping_hook_locked(target, func_idx, desc->tap_index, true)) return KILN_ERR_UNAVAILABLE;
        }

        if (need_install) {
            if (!impl_->capability_enabled(tap.capability)) return KILN_ERR_UNAVAILABLE;
            if (target == 0) return KILN_ERR_UNAVAILABLE;
            const bool checked = tap.desc.checked || ((desc->flags & KILN_GF_SUB_CHECKED) != 0);
            KilnHandle link_h = 0;
            const KilnResult hrc = impl_->env.install_tap_hook(
                impl_->env.ctx, func_idx, desc->tap_index, target, checked,
                &Impl::tap_trampoline, &tap, &link_h);
            if (hrc != KILN_OK) return hrc;
            tap.hook_handle.store(link_h, std::memory_order_release);
            const size_t plen = impl_->installed_patch_len(target);
            std::lock_guard l(impl_->mu);
            tap.hooked = true;
            tap.patch_len = plen;
        }

        void* const account =
            impl_->env.subscriber_account
                ? impl_->env.subscriber_account(impl_->env.ctx, tap.hook_handle.load(std::memory_order_acquire), owner_label,
                                                fs.id + "#" + tap.name)
                : nullptr;
        auto rec = std::make_shared<TapSubRecord>();
        rec->account = account;
        rec->owner = owner;
        rec->mode = desc->mode;
        rec->priority = desc->priority;
        rec->owner_name = owner_label;
        rec->label = sub_label;
        rec->fn = fn;
        rec->user = user;

        std::lock_guard l(impl_->mu);
        if (!impl_->owner_is_alive(owner)) return KILN_ERR_REVOKED;
        handle = impl_->next_handle++;
        rec->handle = handle;
        rec->seq = impl_->next_seq++;
        tap.subs.push_back(rec);
        try {
            impl_->handles.emplace(handle, HandleEntry{HandleKind::Tap, func_idx, desc->tap_index});
            Impl::publish_tap_plan(tap, old_plan);
        } catch (...) {
            tap.subs.pop_back();
            impl_->handles.erase(handle);
            throw;
        }
        rec->destroy_user = desc->destroy_user;
        rec->on_disabled = on_disabled;
    }
    ebr::retire(std::move(old_plan));
    impl_->alias_link(tap.hook_handle.load(std::memory_order_acquire), owner);
    if (out) *out = handle;
    if (impl_->env.notify_changed) impl_->env.notify_changed(impl_->env.ctx);
    return KILN_OK;
}

KilnResult GameFunctionsCore::unsubscribe(KilnHandle h) {
    if (h == 0) return KILN_ERR_NOT_FOUND;

    std::shared_ptr<SubRecord> dropped_entry;
    std::shared_ptr<TapSubRecord> dropped_tap;
    std::shared_ptr<const EntryPlan> old_entry_plan;
    std::shared_ptr<const TapPlan> old_tap_plan;
    {
        std::lock_guard l(impl_->mu);
        const auto hit = impl_->handles.find(h);
        if (hit == impl_->handles.end()) return KILN_ERR_NOT_FOUND;
        const HandleEntry he = hit->second;
        impl_->handles.erase(hit);

        if (he.kind == HandleKind::Entry) {
            auto& fs = impl_->funcs[he.func_idx];
            auto it = std::find_if(fs.subs.begin(), fs.subs.end(), [h](const auto& s) { return s->handle == h; });
            if (it != fs.subs.end()) {
                (*it)->active.store(false, std::memory_order_release);
                dropped_entry = std::move(*it);
                fs.subs.erase(it);
                Impl::publish_entry_plan(fs, old_entry_plan);
            }
        } else {
            auto& tap = impl_->funcs[he.func_idx].taps[he.tap_idx];
            auto it = std::find_if(tap.subs.begin(), tap.subs.end(), [h](const auto& s) { return s->handle == h; });
            if (it != tap.subs.end()) {
                (*it)->active.store(false, std::memory_order_release);
                dropped_tap = std::move(*it);
                tap.subs.erase(it);
                Impl::publish_tap_plan(tap, old_tap_plan);
            }
        }
    }
    // Records & plans go outside mu_ so destroy_user never runs under lock, and only once no dispatch reads them.
    dropped_entry.reset();
    dropped_tap.reset();
    ebr::retire(std::move(old_entry_plan));
    ebr::retire(std::move(old_tap_plan));
    ebr::reclaim();
    if (impl_->env.notify_changed) impl_->env.notify_changed(impl_->env.ctx);
    return KILN_OK;
}

uint32_t GameFunctionsCore::revoke_owner(KilnOwner owner) {
    if (owner == 0) return 0;

    std::vector<std::shared_ptr<SubRecord>> dropped_entries;
    std::vector<std::shared_ptr<TapSubRecord>> dropped_taps;
    std::vector<std::shared_ptr<const EntryPlan>> old_entry_plans;
    std::vector<std::shared_ptr<const TapPlan>> old_tap_plans;
    uint32_t removed = 0;
    {
        // Reserved up front: every replaced plan must reach ebr::retire (a failed push_back would free it under readers).
        size_t taps_total = 0;
        for (const auto& fs : impl_->funcs) taps_total += fs.taps.size();
        old_entry_plans.reserve(impl_->funcs.size());
        old_tap_plans.reserve(taps_total);
    }

    {
        std::lock_guard l(impl_->mu);
        for (auto& fs : impl_->funcs) {
            bool fn_changed = false;
            for (auto it = fs.subs.begin(); it != fs.subs.end();) {
                if ((*it)->owner == owner) {
                    (*it)->active.store(false, std::memory_order_release);
                    impl_->handles.erase((*it)->handle);
                    dropped_entries.push_back(std::move(*it));
                    it = fs.subs.erase(it);
                    fn_changed = true;
                    ++removed;
                } else {
                    ++it;
                }
            }
            if (fn_changed) {
                std::shared_ptr<const EntryPlan> old;
                Impl::publish_entry_plan(fs, old);
                old_entry_plans.push_back(std::move(old));
            }
            for (auto& tap : fs.taps) {
                bool tap_changed = false;
                for (auto it = tap.subs.begin(); it != tap.subs.end();) {
                    if ((*it)->owner == owner) {
                        (*it)->active.store(false, std::memory_order_release);
                        impl_->handles.erase((*it)->handle);
                        dropped_taps.push_back(std::move(*it));
                        it = tap.subs.erase(it);
                        tap_changed = true;
                        ++removed;
                    } else {
                        ++it;
                    }
                }
                if (tap_changed) {
                    std::shared_ptr<const TapPlan> old;
                    Impl::publish_tap_plan(tap, old);
                    old_tap_plans.push_back(std::move(old));
                }
            }
        }
    }

    dropped_entries.clear();
    dropped_taps.clear();
    for (auto& p : old_entry_plans) ebr::retire(std::move(p));
    for (auto& p : old_tap_plans) ebr::retire(std::move(p));
    ebr::reclaim();
    if (removed > 0 && impl_->env.notify_changed) impl_->env.notify_changed(impl_->env.ctx);
    return removed;
}

// ---- Direct Call & Original Invocation ------------------------------------------------------------------------------

KilnResult GameFunctionsCore::call(KilnOwner owner, uint32_t stable_id, KilnCallFrame* frame) {
    if (!frame) return KILN_ERR_INVALID_ARGUMENT;
    if (!impl_->owner_is_alive(owner)) return KILN_ERR_REVOKED;

    const auto it = impl_->by_stable_id.find(stable_id);
    if (it == impl_->by_stable_id.end()) return KILN_ERR_NOT_FOUND;
    const uint32_t func_idx = it->second;
    auto& fs = impl_->funcs[func_idx];

    if ((fs.desc.modes & KILN_GF_MODE_CALL) == 0) return KILN_GF_ERR_MODE_DENIED;
    if (!side_matches(impl_->env.side, fs.desc.side)) return KILN_GF_ERR_WRONG_SIDE;
    if (impl_->owner_is_adv_mod(owner) && fs.desc.stability != KILN_GF_STABILITY_ADVANCED)
        return KILN_GF_ERR_STABILITY_DENIED;
    if (fs.desc.thread != KILN_GF_THREAD_ANY && impl_->env.on_thread &&
        !impl_->env.on_thread(impl_->env.ctx, fs.desc.thread)) {
        return KILN_ERR_WRONG_THREAD;
    }

    std::shared_ptr<FakeRecord> fake;
    if (fs.has_fake.load(std::memory_order_acquire)) {
        std::lock_guard l(impl_->mu);
        fake = fs.fake;
    }
    if (fake && fake->fn) {
        impl_->count_call(func_idx);
        return fake->fn(frame, fake->user);
    }

    if (!impl_->capability_enabled(fs.capability)) return KILN_ERR_UNAVAILABLE;
    const uintptr_t target = impl_->ensure_func_resolved(func_idx);
    if (target == 0) return KILN_ERR_UNAVAILABLE;
    if (fs.desc.stack_args > 0 && !frame->stack) return KILN_ERR_INVALID_ARGUMENT;
    if (!impl_->env.call_with_frame) return KILN_ERR_UNAVAILABLE;

    impl_->count_call(func_idx);
    if (!impl_->env.call_with_frame(impl_->env.ctx, target, frame, fs.desc.stack_args)) {
        fs.fault_count.fetch_add(1, std::memory_order_relaxed);
        return KILN_GF_ERR_FAULTED;
    }
    return KILN_OK;
}

KilnResult GameFunctionsCore::call_ex(KilnOwner owner, uint32_t stable_id, KilnCallFrame* frame,
                                      int32_t below_priority, uint32_t flags) {
    if ((flags & ~kKnownCallExFlags) != 0) return KILN_ERR_INVALID_ARGUMENT;
    if ((flags & KILN_GF_CALL_EX_BYPASS_ALL) != 0 && (flags & KILN_GF_CALL_EX_DOWNSTREAM) != 0)
        return KILN_ERR_INVALID_ARGUMENT;
    if (flags == 0) return call(owner, stable_id, frame);

    if (!frame) return KILN_ERR_INVALID_ARGUMENT;
    if (!impl_->owner_is_alive(owner)) return KILN_ERR_REVOKED;

    const auto it = impl_->by_stable_id.find(stable_id);
    if (it == impl_->by_stable_id.end()) return KILN_ERR_NOT_FOUND;
    const uint32_t func_idx = it->second;
    auto& fs = impl_->funcs[func_idx];

    if ((fs.desc.modes & KILN_GF_MODE_CALL) == 0) return KILN_GF_ERR_MODE_DENIED;
    if (!side_matches(impl_->env.side, fs.desc.side)) return KILN_GF_ERR_WRONG_SIDE;
    if (impl_->owner_is_adv_mod(owner) && fs.desc.stability != KILN_GF_STABILITY_ADVANCED)
        return KILN_GF_ERR_STABILITY_DENIED;
    if (fs.desc.thread != KILN_GF_THREAD_ANY && impl_->env.on_thread &&
        !impl_->env.on_thread(impl_->env.ctx, fs.desc.thread)) {
        return KILN_ERR_WRONG_THREAD;
    }
    if (fs.desc.stack_args > 0 && !frame->stack) return KILN_ERR_INVALID_ARGUMENT;

    std::shared_ptr<FakeRecord> fake;
    if (fs.has_fake.load(std::memory_order_acquire)) {
        std::lock_guard l(impl_->mu);
        fake = fs.fake;
    }

    // *cont_link: the entry hook whose continuation the address is (0 when it is the target itself).
    auto resolve_continuation_or_target = [&](KilnHandle* cont_link) -> uintptr_t {
        if (!impl_->capability_enabled(fs.capability)) return 0;
        const uintptr_t target = impl_->ensure_func_resolved(func_idx);
        if (target == 0 || !impl_->env.call_with_frame) return 0;
        const KilnHandle entry_hook = fs.hook_handle.load(std::memory_order_acquire);
        const uintptr_t cont =
            (entry_hook != 0 && impl_->env.entry_continuation)
                ? impl_->env.entry_continuation(impl_->env.ctx, entry_hook)
                : 0;
        if (cont_link) *cont_link = cont != 0 ? entry_hook : 0;
        return cont != 0 ? cont : target;
    };

    if ((flags & KILN_GF_CALL_EX_BYPASS_ALL) != 0) {
        if (fake && fake->fn) {
            impl_->count_call(func_idx);
            return fake->fn(frame, fake->user);
        }
        KilnHandle cont_link = 0;
        const uintptr_t fn_addr = resolve_continuation_or_target(&cont_link);
        if (fn_addr == 0) return KILN_ERR_UNAVAILABLE;

        impl_->count_call(func_idx);
        Impl::CallerScope caller_scope(impl_->env, cont_link);
        if (!impl_->env.call_with_frame(impl_->env.ctx, fn_addr, frame, fs.desc.stack_args)) {
            fs.fault_count.fetch_add(1, std::memory_order_relaxed);
            return KILN_GF_ERR_FAULTED;
        }
        return KILN_OK;
    }

    // KILN_GF_CALL_EX_DOWNSTREAM: run only subscribers with priority < below_priority and invoke fake or continuation.
    uintptr_t fn_addr = 0;
    if (!(fake && fake->fn)) {
        fn_addr = resolve_continuation_or_target(nullptr);  // run_original sets the caller around the continuation
        if (fn_addr == 0) return KILN_ERR_UNAVAILABLE;
    }

    impl_->count_call(func_idx);
    return impl_->dispatch_entry_impl(func_idx, frame, 0, OrigMode::DirectTarget, fn_addr, true, below_priority,
                                      &fake);
}

KilnResult GameFunctionsCore::call_original(KilnGameFuncCall* call) {
    if (!call || !call->reserved) return KILN_ERR_INVALID_ARGUMENT;
    OrigContext* found = nullptr;
    for (OrigContext* cur = t_orig_top; cur != nullptr; cur = cur->prev) {
        if (cur == call->reserved) {
            found = cur;
            break;
        }
    }
    if (!found || found->magic != OrigContext::kMagic || found->core != this ||
        found->expected_call != call || found->frame != call->frame) {
        return KILN_ERR_INVALID_ARGUMENT;
    }
    if (found->called) return found->orig_rc;
    found->called = true;
    call->flags |= KILN_GF_CALL_ORIG_CALLED;
    struct InOriginalGuard {
        volatile bool& flag;
        explicit InOriginalGuard(volatile bool& f) noexcept : flag(f) { flag = true; }
        ~InOriginalGuard() { flag = false; }
    } orig_guard(found->in_original);
    const KilnResult rc = impl_->run_original(found->func_idx, found->fake, found->frame, found->orig_mode,
                                              found->direct_target, found->nstack);
    found->orig_rc = rc;
    found->saved_rax = found->frame->rax;
    std::memcpy(found->saved_xmm0r, found->frame->xmm0r, sizeof(found->saved_xmm0r));
    return rc;
}

// ---- Dispatch Engines -----------------------------------------------------------------------------------------------

KilnResult GameFunctionsCore::dispatch_entry(uint32_t func_idx, KilnCallFrame* frame, uintptr_t caller) {
    return impl_->dispatch_entry_impl(func_idx, frame, caller, OrigMode::LiveHook);
}

KilnResult GameFunctionsCore::Impl::dispatch_entry_impl(uint32_t func_idx, KilnCallFrame* frame, uintptr_t caller,
                                                        OrigMode orig_mode, uintptr_t direct_target,
                                                        bool filter_priority, int32_t below_priority,
                                                        const std::shared_ptr<FakeRecord>* pinned_fake) {
    if (func_idx >= funcs.size() || !frame) return KILN_ERR_INVALID_ARGUMENT;
    auto& fs = funcs[func_idx];

    // The plan stays readable until `guard` (declared first, destroyed last) ends, after AFTER and OBSERVE.
    ebr::ReadGuard guard;
    std::shared_ptr<const EntryPlan> pinned_plan;  // only without a reader slot
    const EntryPlan* plan = nullptr;
    if (guard.active()) {
        plan = fs.plan_raw.load(std::memory_order_seq_cst);
    } else {
        std::lock_guard l(mu);
        pinned_plan = fs.plan;
        plan = pinned_plan.get();
    }
    std::shared_ptr<FakeRecord> fake;
    if (pinned_fake && *pinned_fake) {
        fake = *pinned_fake;
    } else if (fs.has_fake.load(std::memory_order_acquire)) {
        std::lock_guard l(mu);
        fake = fs.fake;
    }

    auto matches_priority = [filter_priority, below_priority](const std::shared_ptr<SubRecord>& sub) noexcept {
        return !filter_priority || sub->priority < below_priority;
    };

    KilnGameFuncCall call{};
    call.size = sizeof(call);
    call.flags = 0;
    call.func_id = fs.desc.stable_id;
    call.frame = frame;
    call.caller = caller;

    const bool cancel_allowed = (fs.desc.modes & KILN_GF_MODE_CANCEL) != 0;
    const SubRecord* canceller = nullptr;  // the BEFORE that cancelled the call (kept alive by the plan)
    size_t cancel_idx = 0;                 // its index in plan->before

    // 1. BEFORE: priority DESC, seq ASC
    for (size_t bi = 0; bi < plan->before.size(); ++bi) {
        const auto& sub = plan->before[bi];
        if (!matches_priority(sub) || !sub->active.load(std::memory_order_acquire)) continue;
        call.handle = sub->handle;
        call.reserved = nullptr;
        const uint32_t prev_flags = call.flags;
        const KilnCallFrame saved_frame = *frame;
        if (!invoke_sub(sub->fn, &call, sub->user, nullptr, sub->account)) {
            call.flags = prev_flags;
            std::memcpy(frame->gpr, saved_frame.gpr, sizeof(frame->gpr));
            std::memcpy(frame->xmm, saved_frame.xmm, sizeof(frame->xmm));
            frame->rax = saved_frame.rax;
            std::memcpy(frame->xmm0r, saved_frame.xmm0r, sizeof(frame->xmm0r));
            sub->faulted.store(true, std::memory_order_release);
            sub->active.store(false, std::memory_order_release);
            fs.fault_count.fetch_add(1, std::memory_order_relaxed);
            disable_faulted(func_idx, sub->owner, sub->handle, "before");
            continue;
        }
        if (cancel_allowed) {
            if ((call.flags & KILN_GF_CALL_CANCELLED) != 0) {
                canceller = sub.get();
                cancel_idx = bi;
                break;
            }
        } else {
            call.flags &= ~KILN_GF_CALL_CANCELLED;
        }
    }

    // A cancelled call reached only the part of the chain above the cancel (kiln_gate_functions.h, "Cancel"): an owner
    // (not 0) with a BEFORE here was reached when its first BEFORE in chain order ran, i.e. sits at or above the
    // cancelling one (all its AFTERs then run, else none); any other AFTER when it sits above the cancelling BEFORE.
    auto reached_by_cancel = [&](const SubRecord& a) noexcept -> bool {
        if (a.owner != 0) {
            for (size_t bi = 0; bi < plan->before.size(); ++bi) {
                const auto& b = plan->before[bi];
                if (b->owner == a.owner && matches_priority(b)) return bi <= cancel_idx;
            }
        }
        return a.priority > canceller->priority || (a.priority == canceller->priority && a.seq < canceller->seq);
    };

    bool after_ran = false;
    auto run_after = [&](bool unwinding) {
        if (after_ran) return;
        after_ran = true;
        // Unwinding (from ~AfterGuard): the call has no result; AFTERs still run so pairs can undo their state.
        if (unwinding) call.flags |= KILN_GF_CALL_UNWINDING;
        // 3. AFTER: priority ASC, seq DESC (LIFO nesting).
        // Isolate every subscriber individually (both SEH faults via invoke_sub and C++ exceptions on non-SEH hosts)
        // so one failing AFTER subscriber cannot skip remaining outer AFTER subscribers or trigger std::terminate
        // when ~AfterGuard runs during stack unwinding.
        for (const auto& sub : plan->after) {
            if (!matches_priority(sub) || !sub->active.load(std::memory_order_acquire)) continue;
            if (canceller && !reached_by_cancel(*sub)) continue;
            call.handle = sub->handle;
            call.reserved = nullptr;
            const uint64_t saved_rax = frame->rax;
            uint8_t saved_xmm0r[16];
            std::memcpy(saved_xmm0r, frame->xmm0r, sizeof(saved_xmm0r));
            bool ok = false;
            try {
                ok = invoke_sub(sub->fn, &call, sub->user, nullptr, sub->account);
            } catch (...) {
                ok = false;
            }
            if (!ok) {
                frame->rax = saved_rax;
                std::memcpy(frame->xmm0r, saved_xmm0r, sizeof(frame->xmm0r));
                sub->faulted.store(true, std::memory_order_release);
                sub->active.store(false, std::memory_order_release);
                fs.fault_count.fetch_add(1, std::memory_order_relaxed);
                try {
                    disable_faulted(func_idx, sub->owner, sub->handle, unwinding ? "after, while unwinding" : "after");
                } catch (...) {
                }
            }
        }
    };

    struct AfterGuard {
        decltype(run_after)& fn;
        bool& ran;
        AfterGuard(decltype(run_after)& f, bool& r) noexcept : fn(f), ran(r) {}
        ~AfterGuard() noexcept {
            if (!ran) {
                try {
                    fn(true);
                } catch (...) {
                }
            }
        }
        AfterGuard(const AfterGuard&) = delete;
        AfterGuard& operator=(const AfterGuard&) = delete;
    };

    // 2. ORIGINAL / OVERRIDE (when not cancelled), followed by 3. AFTER.
    // Guarded by AfterGuard so paired before/after services still get post-call cleanup if
    // run_original (or an active override's call_original) unwinds via a C++ or Win64 /EHa SEH exception.
    KilnResult orig_rc = KILN_OK;
    {
        AfterGuard after_guard(run_after, after_ran);
        if ((call.flags & KILN_GF_CALL_CANCELLED) == 0) {
            SubRecord* winner = nullptr;  // kept alive by the plan
            for (auto it = plan->overrides.rbegin(); it != plan->overrides.rend(); ++it) {
                if (matches_priority(*it) && (*it)->active.load(std::memory_order_acquire)) {
                    winner = it->get();
                    break;
                }
            }
            if (winner) {
                call.flags |= KILN_GF_CALL_OVERRIDDEN;
                call.handle = winner->handle;
                OrigContext orig_ctx{};
                orig_ctx.core = owner_core;
                orig_ctx.expected_call = &call;
                orig_ctx.frame = frame;
                orig_ctx.fake = fake;
                orig_ctx.orig_mode = orig_mode;
                orig_ctx.func_idx = func_idx;
                orig_ctx.direct_target = direct_target;
                orig_ctx.nstack = fs.desc.stack_args;
                bool ok = false;
                {
                    OrigScope scope(orig_ctx);
                    call.reserved = &orig_ctx;
                    ok = invoke_sub(winner->fn, &call, winner->user, &orig_ctx.in_original, winner->account);
                    call.reserved = nullptr;
                }
                if (!ok) {
                    winner->faulted.store(true, std::memory_order_release);
                    winner->active.store(false, std::memory_order_release);
                    fs.fault_count.fetch_add(1, std::memory_order_relaxed);
                    disable_faulted(func_idx, winner->owner, winner->handle, "override");
                    if (orig_ctx.called) {
                        frame->rax = orig_ctx.saved_rax;
                        std::memcpy(frame->xmm0r, orig_ctx.saved_xmm0r, sizeof(frame->xmm0r));
                        orig_rc = orig_ctx.orig_rc;
                    } else {
                        call.flags |= KILN_GF_CALL_ORIG_CALLED;
                        orig_rc = run_original(func_idx, fake, frame, orig_mode, direct_target, fs.desc.stack_args);
                    }
                } else if (orig_ctx.called) {
                    orig_rc = orig_ctx.orig_rc;
                }
            } else {
                orig_rc = run_original(func_idx, fake, frame, orig_mode, direct_target, fs.desc.stack_args);
            }
        }
        run_after(false);
    }

    // 4. OBSERVE: priority DESC, seq ASC on a read-only snapshot copy of *frame.
    // Intentionally runs only on normal return (skipped on exception unwind because no return value was produced).
    bool any_observe = false;
    for (const auto& sub : plan->observe) {
        if (matches_priority(sub) && sub->active.load(std::memory_order_acquire)) {
            any_observe = true;
            break;
        }
    }
    if (any_observe) {
        uint64_t saved_stack[KILN_SIG_MAX_ARGS]{};
        const uint32_t nstack =
            (frame->stack && fs.desc.stack_args > 0) ? std::min<uint32_t>(fs.desc.stack_args, KILN_SIG_MAX_ARGS - 4) : 0u;
        if (nstack > 0) std::memcpy(saved_stack, frame->stack, nstack * sizeof(uint64_t));

        for (const auto& sub : plan->observe) {
            if (!matches_priority(sub) || !sub->active.load(std::memory_order_acquire)) continue;
            KilnCallFrame snap = *frame;
            uint64_t obs_stack[KILN_SIG_MAX_ARGS]{};
            if (nstack > 0) {
                std::memcpy(obs_stack, saved_stack, nstack * sizeof(uint64_t));
                snap.stack = obs_stack;
            } else {
                snap.stack = nullptr;
            }
            KilnGameFuncCall obs_call = call;
            obs_call.frame = &snap;
            obs_call.handle = sub->handle;
            obs_call.reserved = nullptr;
            if (!invoke_sub(sub->fn, &obs_call, sub->user, nullptr, sub->account)) {
                sub->faulted.store(true, std::memory_order_release);
                sub->active.store(false, std::memory_order_release);
                fs.fault_count.fetch_add(1, std::memory_order_relaxed);
                disable_faulted(func_idx, sub->owner, sub->handle, "observe");
            }
        }
    }

    return orig_rc;
}

void GameFunctionsCore::dispatch_tap(uint32_t func_idx, uint32_t tap_idx, KilnRegisters* regs, uintptr_t caller) {
    if (func_idx >= impl_->funcs.size() || !regs) return;
    auto& fs = impl_->funcs[func_idx];
    if (tap_idx >= fs.taps.size()) return;
    auto& tap = fs.taps[tap_idx];

    ebr::ReadGuard guard;  // declared first: the plan stays readable until the last subscriber returned
    std::shared_ptr<const TapPlan> pinned_plan;  // only without a reader slot
    const TapPlan* plan = nullptr;
    if (guard.active()) {
        plan = tap.plan_raw.load(std::memory_order_seq_cst);
    } else {
        std::lock_guard l(impl_->mu);
        pinned_plan = tap.plan;
        plan = pinned_plan.get();
    }

    for (const auto& sub : plan->subs) {
        if (!sub->active.load(std::memory_order_acquire)) continue;
        if (sub->mode == KILN_GF_TAP_OBSERVE) {
            KilnRegisters snap = *regs;
            if (!impl_->invoke_tap(sub->fn, &snap, caller, sub->user, sub->account)) {
                sub->faulted.store(true, std::memory_order_release);
                sub->active.store(false, std::memory_order_release);
                tap.fault_count.fetch_add(1, std::memory_order_relaxed);
                impl_->disable_faulted(func_idx, sub->owner, sub->handle, Impl::tap_where(tap, sub->mode));
            }
        } else {
            KilnRegisters work = *regs;
            if (!impl_->invoke_tap(sub->fn, &work, caller, sub->user, sub->account)) {
                sub->faulted.store(true, std::memory_order_release);
                sub->active.store(false, std::memory_order_release);
                tap.fault_count.fetch_add(1, std::memory_order_relaxed);
                impl_->disable_faulted(func_idx, sub->owner, sub->handle, Impl::tap_where(tap, sub->mode));
            } else {
                apply_reg_write_mask(regs, work, tap.desc.write_mask);
            }
        }
    }
}

// ---- Test Seams -----------------------------------------------------------------------------------------------------

KilnResult GameFunctionsCore::set_fake(uint32_t stable_id, KilnGameFuncFakeFn fn, void* user, KilnHandle* out) {
    if (!fn || !out) return KILN_ERR_INVALID_ARGUMENT;
    const auto it = impl_->by_stable_id.find(stable_id);
    if (it == impl_->by_stable_id.end()) return KILN_ERR_NOT_FOUND;
    const uint32_t func_idx = it->second;

    std::shared_ptr<FakeRecord> old_fake;
    KilnHandle h = 0;
    {
        std::lock_guard l(impl_->mu);
        auto& fs = impl_->funcs[func_idx];
        h = impl_->next_handle++;
        if (fs.fake) {
            impl_->fake_handles.erase(fs.fake->handle);
            old_fake = std::move(fs.fake);
        }
        fs.fake = std::make_shared<FakeRecord>(FakeRecord{h, fn, user});
        fs.has_fake.store(true, std::memory_order_release);
        impl_->fake_handles.emplace(h, func_idx);
    }
    old_fake.reset();
    *out = h;
    return KILN_OK;
}

KilnResult GameFunctionsCore::clear_fake(KilnHandle h) {
    if (h == 0) return KILN_ERR_NOT_FOUND;
    std::shared_ptr<FakeRecord> old_fake;
    {
        std::lock_guard l(impl_->mu);
        const auto it = impl_->fake_handles.find(h);
        if (it == impl_->fake_handles.end()) return KILN_ERR_NOT_FOUND;
        auto& fs = impl_->funcs[it->second];
        if (fs.fake && fs.fake->handle == h) {
            old_fake = std::move(fs.fake);
            fs.has_fake.store(false, std::memory_order_release);
        }
        impl_->fake_handles.erase(it);
    }
    old_fake.reset();
    return KILN_OK;
}

KilnResult GameFunctionsCore::invoke_hook_for_test(uint32_t stable_id, KilnCallFrame* frame, uintptr_t caller) {
    if (!frame) return KILN_ERR_INVALID_ARGUMENT;
    const auto it = impl_->by_stable_id.find(stable_id);
    if (it == impl_->by_stable_id.end()) return KILN_ERR_NOT_FOUND;
    if (impl_->funcs[it->second].desc.stack_args > 0 && !frame->stack) return KILN_ERR_INVALID_ARGUMENT;
    return impl_->dispatch_entry_impl(it->second, frame, caller, OrigMode::TestNoop);
}

KilnResult GameFunctionsCore::trigger_tap_for_test(uint32_t stable_id, uint32_t tap_index, KilnRegisters* regs,
                                                   uintptr_t caller) {
    if (!regs) return KILN_ERR_INVALID_ARGUMENT;
    const auto it = impl_->by_stable_id.find(stable_id);
    if (it == impl_->by_stable_id.end()) return KILN_ERR_NOT_FOUND;
    if (tap_index >= impl_->funcs[it->second].taps.size()) return KILN_ERR_NOT_FOUND;
    dispatch_tap(it->second, tap_index, regs, caller);
    return KILN_OK;
}

// ---- Diagnostics & Reporting ----------------------------------------------------------------------------------------

std::string GameFunctionsCore::resolve_address_string(uintptr_t addr) {
    if (addr == 0) return {};
    std::lock_guard l(impl_->mu);

    // 1. Exact function entry match
    for (const auto& fn : impl_->funcs) {
        if (fn.address != 0 && fn.address == addr) return fn.id;
    }
    // 2. Exact tap address match
    for (const auto& fn : impl_->funcs) {
        for (const auto& tap : fn.taps) {
            if (tap.address != 0 && tap.address == addr) return fn.id + "#" + tap.name;
        }
    }
    // 3. Closest preceding registered function within kFuncBodyWindow
    const Impl::FuncState* best = nullptr;
    uintptr_t best_diff = kFuncBodyWindow;
    for (const auto& fn : impl_->funcs) {
        if (fn.address != 0 && addr > fn.address) {
            const uintptr_t diff = addr - fn.address;
            if (diff < best_diff) {
                best_diff = diff;
                best = &fn;
            }
        }
    }
    if (best) return best->id + "+" + hex_str(best_diff);
    return {};
}

std::string GameFunctionsCore::resolve_symbol_label(std::string_view symbol) {
    if (symbol.empty()) return {};
    const std::string key(symbol);
    if (const auto it = impl_->by_symbol.find(key); it != impl_->by_symbol.end()) {
        return impl_->funcs[it->second].id;
    }
    if (const auto it = impl_->tap_by_symbol.find(key); it != impl_->tap_by_symbol.end()) {
        const auto& fn = impl_->funcs[it->second.first];
        const auto& tap = fn.taps[it->second.second];
        return fn.id + "#" + tap.name;
    }
    return {};
}

KilnResult GameFunctionsCore::resolve_address(uintptr_t addr, char* buf, size_t cap, size_t* out_len) {
    if (!buf && cap > 0) return KILN_ERR_INVALID_ARGUMENT;
    const std::string label = resolve_address_string(addr);
    if (label.empty()) {
        if (out_len) *out_len = 0;
        if (buf && cap > 0) buf[0] = '\0';
        return KILN_ERR_NOT_FOUND;
    }
    return copy_out(label, buf, cap, out_len);
}

std::string GameFunctionsCore::report_json_string() {
    using ojson = nlohmann::ordered_json;

    // Evaluate capability flags outside mu_ so env_.feature_on is never called under lock.
    std::vector<bool> fn_caps(impl_->funcs.size(), true);
    std::vector<std::vector<bool>> tap_caps(impl_->funcs.size());
    for (size_t i = 0; i < impl_->funcs.size(); ++i) {
        fn_caps[i] = impl_->capability_enabled(impl_->funcs[i].capability);
        tap_caps[i].resize(impl_->funcs[i].taps.size(), true);
        for (size_t t = 0; t < impl_->funcs[i].taps.size(); ++t) {
            tap_caps[i][t] = impl_->capability_enabled(impl_->funcs[i].taps[t].capability);
        }
    }

    uint64_t cnt_registered = impl_->funcs.size();
    uint64_t cnt_resolved = 0;
    uint64_t cnt_hooked = 0;
    uint64_t cnt_subscribers = 0;
    uint64_t cnt_overrides = 0;
    uint64_t cnt_conflicts = 0;
    uint64_t cnt_calls = 0;
    uint64_t cnt_faults = 0;

    ojson jfuncs = ojson::array();
    ojson jconflicts = ojson::array();

    {
        std::lock_guard l(impl_->mu);
        for (size_t i = 0; i < impl_->funcs.size(); ++i) {
            const auto& fn = impl_->funcs[i];
            if (fn.address != 0) ++cnt_resolved;
            if (fn.hooked) ++cnt_hooked;

            const uint64_t fcalls = impl_->calls_of(static_cast<uint32_t>(i));
            const uint64_t ffaults = fn.fault_count.load(std::memory_order_relaxed);
            cnt_calls += fcalls;
            cnt_faults += ffaults;

            std::vector<const SubRecord*> active_subs;
            std::vector<const SubRecord*> active_overrides;
            for (const auto& s : fn.subs) {
                if (!s->active.load(std::memory_order_acquire)) continue;
                active_subs.push_back(s.get());
                if (s->phase == KILN_GF_PHASE_OVERRIDE) active_overrides.push_back(s.get());
            }
            std::sort(active_overrides.begin(), active_overrides.end(),
                      [](const SubRecord* a, const SubRecord* b) { return a->seq < b->seq; });

            cnt_subscribers += active_subs.size();
            cnt_overrides += active_overrides.size();

            const bool has_conflict = active_overrides.size() >= 2;
            if (has_conflict) {
                ++cnt_conflicts;
                const SubRecord* win = active_overrides.back();
                ojson losers = ojson::array();
                for (size_t k = 0; k + 1 < active_overrides.size(); ++k) {
                    losers.push_back({{"owner", active_overrides[k]->owner_name},
                                      {"label", active_overrides[k]->label}});
                }
                jconflicts.push_back({
                    {"function", fn.id},
                    {"displayName", fn.display_name},
                    {"symbol", fn.symbol},
                    {"kind", "override"},
                    {"winner", win->owner_name},
                    {"winnerLabel", win->label},
                    {"losers", std::move(losers)},
                });
            }

            ojson jtaps = ojson::array();
            bool any_tap_active = false;
            for (size_t ti = 0; ti < fn.taps.size(); ++ti) {
                const auto& tap = fn.taps[ti];
                if (tap.hooked) ++cnt_hooked;
                const uint64_t tfaults = tap.fault_count.load(std::memory_order_relaxed);
                cnt_faults += tfaults;

                ojson jtsubs = ojson::array();
                for (const auto& ts : tap.subs) {
                    if (!ts->active.load(std::memory_order_acquire)) continue;
                    ++cnt_subscribers;
                    jtsubs.push_back({
                        {"owner", ts->owner_name},
                        {"mode", tap_mode_name_of(ts->mode)},
                        {"priority", ts->priority},
                        {"label", ts->label},
                    });
                }
                if (tap.hooked || !jtsubs.empty() || tfaults > 0) {
                    any_tap_active = true;
                    ojson jt;
                    jt["name"] = tap.name;
                    jt["symbol"] = tap.symbol;
                    jt["mode"] = tap_mode_name_of(tap.desc.mode);
                    jt["state"] = state_name_of(impl_->compute_tap_state(fn, tap, tap_caps[i][ti]));
                    if (tap.rva != 0) jt["rva"] = hex_str(tap.rva);
                    jt["hooked"] = tap.hooked;
                    jt["faults"] = tfaults;
                    jt["subscribers"] = std::move(jtsubs);
                    jtaps.push_back(std::move(jt));
                }
            }

            if (fn.hooked || !active_subs.empty() || fcalls > 0 || ffaults > 0 || has_conflict || any_tap_active) {
                ojson jsubs = ojson::array();
                for (const SubRecord* s : active_subs) {
                    jsubs.push_back({
                        {"owner", s->owner_name},
                        {"phase", phase_name_of(s->phase)},
                        {"priority", s->priority},
                        {"label", s->label},
                    });
                }
                ojson jf;
                jf["id"] = fn.id;
                jf["stableId"] = fn.desc.stable_id;
                jf["displayName"] = fn.display_name;
                jf["symbol"] = fn.symbol;
                jf["capability"] = fn.capability;
                jf["side"] = side_name_of(fn.desc.side);
                jf["stability"] = stability_name_of(fn.desc.stability);
                jf["state"] = state_name_of(impl_->compute_func_state(fn, fn_caps[i]));
                if (fn.rva != 0) jf["rva"] = hex_str(fn.rva);
                jf["hooked"] = fn.hooked;
                jf["calls"] = fcalls;
                jf["faults"] = ffaults;
                jf["subscribers"] = std::move(jsubs);
                if (!jtaps.empty()) jf["taps"] = std::move(jtaps);
                jfuncs.push_back(std::move(jf));
            }
        }
    }

    ojson doc;
    doc["format"] = 1;
    doc["counts"] = {
        {"registered", cnt_registered},
        {"resolved", cnt_resolved},
        {"hooked", cnt_hooked},
        {"subscribers", cnt_subscribers},
        {"overrides", cnt_overrides},
        {"conflicts", cnt_conflicts},
        {"calls", cnt_calls},
        {"faults", cnt_faults},
    };
    doc["functions"] = std::move(jfuncs);
    doc["conflicts"] = std::move(jconflicts);
    return doc.dump(-1, ' ', false, ojson::error_handler_t::replace);
}

KilnResult GameFunctionsCore::report_json(char* buf, size_t cap, size_t* out_len) {
    if (!buf && cap > 0) return KILN_ERR_INVALID_ARGUMENT;
    return copy_out(report_json_string(), buf, cap, out_len);
}

// ---- Bound C ABI Table Helper ---------------------------------------------------------------------------------------

namespace {

inline GameFunctionsCore* active_core() noexcept { return g_bound_core.load(std::memory_order_acquire); }

KilnResult KILN_CALL b_find(KilnStr id, KilnGameFuncInfo* out) {
    auto* c = active_core();
    return c ? c->find(id, out) : KILN_ERR_UNAVAILABLE;
}
KilnResult KILN_CALL b_find_by_symbol(KilnStr sym, KilnGameFuncInfo* out) {
    auto* c = active_core();
    return c ? c->find_by_symbol(sym, out) : KILN_ERR_UNAVAILABLE;
}
KilnResult KILN_CALL b_info(uint32_t sid, KilnGameFuncInfo* out) {
    auto* c = active_core();
    return c ? c->info(sid, out) : KILN_ERR_UNAVAILABLE;
}
uint32_t KILN_CALL b_count(void) {
    auto* c = active_core();
    return c ? c->count() : 0u;
}
KilnResult KILN_CALL b_at(uint32_t index, KilnGameFuncInfo* out) {
    auto* c = active_core();
    return c ? c->at(index, out) : KILN_ERR_UNAVAILABLE;
}
KilnResult KILN_CALL b_tap_info(uint32_t sid, uint32_t ti, KilnGameFuncTapInfo* out) {
    auto* c = active_core();
    return c ? c->tap_info(sid, ti, out) : KILN_ERR_UNAVAILABLE;
}
KilnResult KILN_CALL b_subscribe(KilnOwner o, const KilnGameFuncSubDesc* d, KilnGameFuncFn fn, void* u,
                                 KilnHandle* out) {
    auto* c = active_core();
    return c ? c->subscribe(o, d, fn, u, out) : KILN_ERR_UNAVAILABLE;
}
KilnResult KILN_CALL b_subscribe_tap(KilnOwner o, const KilnGameFuncTapDesc* d, KilnGameTapFn fn, void* u,
                                     KilnHandle* out) {
    auto* c = active_core();
    return c ? c->subscribe_tap(o, d, fn, u, out) : KILN_ERR_UNAVAILABLE;
}
KilnResult KILN_CALL b_unsubscribe(KilnHandle h) {
    auto* c = active_core();
    return c ? c->unsubscribe(h) : KILN_ERR_UNAVAILABLE;
}
uint32_t KILN_CALL b_revoke_owner(KilnOwner o) {
    auto* c = active_core();
    return c ? c->revoke_owner(o) : 0u;
}
KilnResult KILN_CALL b_call(KilnOwner o, uint32_t sid, KilnCallFrame* f) {
    auto* c = active_core();
    return c ? c->call(o, sid, f) : KILN_ERR_UNAVAILABLE;
}
KilnResult KILN_CALL b_call_original(KilnGameFuncCall* call) {
    auto* c = active_core();
    return c ? c->call_original(call) : KILN_ERR_UNAVAILABLE;
}
KilnResult KILN_CALL b_set_fake(uint32_t sid, KilnGameFuncFakeFn fn, void* u, KilnHandle* out) {
    auto* c = active_core();
    return c ? c->set_fake(sid, fn, u, out) : KILN_ERR_UNAVAILABLE;
}
KilnResult KILN_CALL b_clear_fake(KilnHandle h) {
    auto* c = active_core();
    return c ? c->clear_fake(h) : KILN_ERR_UNAVAILABLE;
}
KilnResult KILN_CALL b_invoke_hook_for_test(uint32_t sid, KilnCallFrame* f, uintptr_t caller) {
    auto* c = active_core();
    return c ? c->invoke_hook_for_test(sid, f, caller) : KILN_ERR_UNAVAILABLE;
}
KilnResult KILN_CALL b_trigger_tap_for_test(uint32_t sid, uint32_t ti, KilnRegisters* r, uintptr_t caller) {
    auto* c = active_core();
    return c ? c->trigger_tap_for_test(sid, ti, r, caller) : KILN_ERR_UNAVAILABLE;
}
KilnResult KILN_CALL b_resolve_address(uintptr_t addr, char* buf, size_t cap, size_t* out_len) {
    auto* c = active_core();
    return c ? c->resolve_address(addr, buf, cap, out_len) : KILN_ERR_UNAVAILABLE;
}
KilnResult KILN_CALL b_report_json(char* buf, size_t cap, size_t* out_len) {
    auto* c = active_core();
    return c ? c->report_json(buf, cap, out_len) : KILN_ERR_UNAVAILABLE;
}
KilnResult KILN_CALL b_call_ex(KilnOwner o, uint32_t sid, KilnCallFrame* f, int32_t below_priority, uint32_t flags) {
    auto* c = active_core();
    return c ? c->call_ex(o, sid, f, below_priority, flags) : KILN_ERR_UNAVAILABLE;
}
uint32_t KILN_CALL b_state(uint32_t sid) {
    auto* c = active_core();
    return c ? c->state(sid) : KILN_GF_STATE_UNRESOLVED;
}
uint32_t KILN_CALL b_tap_state(uint32_t sid, uint32_t ti) {
    auto* c = active_core();
    return c ? c->tap_state(sid, ti) : KILN_GF_STATE_UNRESOLVED;
}

const KilnGateFunctionsApi kBoundTable = {
    {sizeof(KilnGateFunctionsApi), KILN_GATE_FUNCTIONS_VERSION},
    &b_find,
    &b_find_by_symbol,
    &b_info,
    &b_count,
    &b_at,
    &b_tap_info,
    &b_subscribe,
    &b_subscribe_tap,
    &b_unsubscribe,
    &b_revoke_owner,
    &b_call,
    &b_call_original,
    &b_set_fake,
    &b_clear_fake,
    &b_invoke_hook_for_test,
    &b_trigger_tap_for_test,
    &b_resolve_address,
    &b_report_json,
    &b_call_ex,
    &b_state,
    &b_tap_state,
};

}  // namespace

const KilnGateFunctionsApi* GameFunctionsCore::table() noexcept {
    g_bound_core.store(this, std::memory_order_release);
    return &kBoundTable;
}

}  // namespace kiln::gate
