// SPDX-License-Identifier: MIT
// gate: binder personalPins (kiln.pins' read/write backend; the Gate kind is pins_gate.h, answering through kiln.pins' table)
#include "pins_watch.h"
#include "events.h"
#include <cstdio>
#include <thread>
#ifndef KILN_PINS_TEST
#include <windows.h>
#include "game_functions/pins.g.h"
#include "glue.h"
#include "services/kiln_hooks.h"
#include "../../core/src/owners_internal.h"
#endif

namespace kmk::pins {
namespace {
thread_local const void* current = nullptr;
struct Call { KilnPinEventFn fn; const KilnPinEvent* event; void* user; };
void invoke(void* p) { auto& c = *static_cast<Call*>(p); c.fn(c.event, c.user); }
}
Watch::Watch(bool client, bool sites, bool events, Access access, Owners owners, const char* reason)
    : client_(client), sites_(sites), events_(events), access_(access), owners_(owners),
      reason_(reason ? reason : !client ? "personal pins are client only" : !sites ? "needs markers.personal_pins" : "no current character registry") {}
bool Watch::alive(KilnOwner owner) const { return owner && owners_.alive && owners_.alive(owners_.user, owner); }
void Watch::events_enabled(bool enabled) { std::lock_guard lock(mu_); events_ = enabled; }
KilnResult Watch::status(KilnPinsStatus* out) {
    if (!out || out->size < sizeof *out) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard lock(mu_);
    const uint32_t size = out->size;
    *out = {}; out->size = size;
    if (ready_) {
        out->capabilities = KILN_PINS_READ | (events_ ? KILN_PINS_EVENTS : 0) |
                            (writes_ && events_ ? KILN_PINS_CREATE | KILN_PINS_REMOVE : 0);
        out->epoch = diff_.epoch(); out->generation = generation_; out->count = static_cast<uint32_t>(diff_.rows().size());
    }
    out->sequence = diff_.sequence();
    std::snprintf(out->detail, sizeof out->detail, "%s%s%s", ready_ ? "" : reason_.c_str(), ready_ ? "" : "; ",
                  writes_ && events_ ? "" : events_ ? "create/remove need qualified write sites and client Pre" : "events and writes need owner cleanup");
    return ready_ ? KILN_OK : KILN_ERR_UNAVAILABLE;
}
KilnResult Watch::snapshot(KilnPin* out, uint32_t cap, uint32_t* count) {
    if (!count || (!out && cap)) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard lock(mu_);
    *count = 0;
    if (!ready_) return KILN_ERR_UNAVAILABLE;
    *count = static_cast<uint32_t>(diff_.rows().size());
    if (!out && !cap) return KILN_OK;
    if (cap < *count) return KILN_ERR_BUFFER_TOO_SMALL;
    for (uint32_t i = 0; i < *count; ++i)
        if (out[i].size < sizeof(KilnPin)) return KILN_ERR_INVALID_ARGUMENT;
    for (uint32_t i = 0; i < *count; ++i) {
        const uint32_t size = out[i].size; out[i] = diff_.rows()[i].pin; out[i].size = size;
    }
    return KILN_OK;
}
KilnResult Watch::subscribe(KilnOwner owner, KilnPinEventFn fn, void* user, KilnHandle* out) {
    if (!out) return KILN_ERR_INVALID_ARGUMENT;
    *out = 0;
    if (!client_ || !sites_) return KILN_ERR_UNAVAILABLE;
    if (!owner || !fn) return KILN_ERR_INVALID_ARGUMENT;
    if (!alive(owner)) return KILN_ERR_REVOKED;
    auto sub = std::make_shared<Sub>();
    sub->owner = owner; sub->fn = fn; sub->user = user;
    std::lock_guard lock(mu_);
    if (!events_) return KILN_ERR_UNAVAILABLE;
    // Retirement may have happened after the first check but before insertion (observer uses this same mutex).
    if (!alive(owner)) return KILN_ERR_REVOKED;
    if (next_ == UINT64_MAX) return KILN_ERR_INTERNAL;
    sub->id = ++next_; sub->after = diff_.sequence(); subs_.push_back(sub); *out = sub->id;
    return KILN_OK;
}
KilnResult Watch::unsubscribe(KilnHandle handle) {
    std::shared_ptr<Sub> sub;
    {
        std::lock_guard lock(mu_);
        const auto it = std::find_if(subs_.begin(), subs_.end(), [handle](const auto& s) { return s->id == handle; });
        if (it == subs_.end()) return KILN_ERR_NOT_FOUND;
        sub = *it; sub->retired.store(true); subs_.erase(it);
    }
    if (current != sub.get()) while (sub->active.load()) std::this_thread::yield();
    return KILN_OK;
}
void Watch::owner_gone(KilnOwner owner) {
    std::lock_guard lock(mu_);
    std::erase_if(queue_, [owner](const auto& op) { return op.owner == owner; });
    subs_.erase(std::remove_if(subs_.begin(), subs_.end(), [owner](const auto& sub) {
        if (sub->owner != owner) return false;
        sub->retired.store(true); return true;
    }), subs_.end());
}
void Watch::lost_locked(const char* why) {
    for (auto& op : queue_) op.cancelled = true;
    ready_ = false; registry_ = 0; session_ = 0; generation_ = 0; reason_ = why;
    const auto reset = diff_.clear(); pending_.insert(pending_.end(), reset.begin(), reset.end());
}
void Watch::lost(const char* why) { std::lock_guard lock(mu_); lost_locked(why); }
void Watch::sample_locked(uint64_t session) {
    if (!client_ || !sites_) return;
    uintptr_t registry = 0; uint32_t generation = 0;
    if (!session || !access_.registry || !access_.registry(access_.user, &registry) || !registry)
        lost_locked("no safely reachable current character registry");
    else if (!access_.generation || !access_.generation(access_.user, registry, &generation))
        lost_locked("personal-pin generation could not be read safely");
    else if (!ready_ || registry != registry_ || session != session_ || generation != generation_) {
        Header header{}; std::vector<Observed> rows; const char* why = "";
        if (!access_.header || !access_.node || !access_.header(access_.user, registry, &header))
            lost_locked("personal-pin list header could not be read safely");
        else if (!walk(header, [&](uintptr_t at, Node* node) { return access_.node(access_.user, at, node); }, &rows, &why))
            lost_locked(why);
        else {
            auto events = diff_.update(session, registry, std::move(rows));
            pending_.insert(pending_.end(), events.begin(), events.end());
            ready_ = true; registry_ = registry; session_ = session; generation_ = generation; reason_.clear();
        }
    }
}
void Watch::poll(uint64_t session) {
    std::vector<KilnPinEvent> batch;
    {
        std::lock_guard lock(mu_);
        sample_locked(session);
        batch.swap(pending_);
    }
    deliver(batch);  // the published snapshot is complete; no game call or watcher lock spans consumer code
}
void Watch::deliver(const std::vector<KilnPinEvent>& batch) {
    std::vector<std::shared_ptr<Sub>> subs;
    { std::lock_guard lock(mu_); subs = subs_; }
    for (const auto& event : batch) for (const auto& sub : subs) {
        if (event.sequence <= sub->after) continue;  // a subscription made after publication sees no historical replay
        sub->active.fetch_add(1);
        if (sub->retired.load() || !alive(sub->owner)) { sub->active.fetch_sub(1); continue; }
        const void* was = current; current = sub.get();
        Call call{sub->fn, &event, sub->user};
        const bool ok = guarded_call(&invoke, &call);
        current = was; sub->active.fetch_sub(1);
        if (!ok) unsubscribe(sub->id);
    }
}
}  // namespace kmk::pins

#ifndef KILN_PINS_TEST
namespace kmk {
namespace {
namespace gf = kiln::gate::functions;
using namespace pins;
std::unique_ptr<Watch> watch;
const KilnOwnersInternalApi* owners = nullptr;
bool write_sites = false;
std::mutex types_mu;
std::shared_ptr<const std::vector<uint32_t>> types;
uint64_t client_session = 0;
// G38UiPlayData's published personal registry pointer: sigdb's pins/ui.registry, captured per build at the game's own
// publication store (0x4667f0 on client 26430625, 0x469e00 on 27054636); 0 until pins_start read it.
uintptr_t published_registry = 0;
KilnStr text(const char* s) { return {s, std::strlen(s)}; }
bool owner_alive(void*, KilnOwner owner) {
    uint32_t grants = 0;
    return owners && owners->grants(owner, &grants) == KILN_OK;
}
// No destructible C++ objects in these SEH frames. Reads run at client Post or write validation in client Pre; mutations only at client Pre.
bool registry_read(void*, uintptr_t* out) {
    __try {
        const uintptr_t world = g.api->world(KILN_WORLD_CLIENT);
        const uintptr_t ui = world ? g.api->singleton(world, text("G38UiPlayData")) : 0;
        *out = ui && published_registry ? *reinterpret_cast<const uintptr_t*>(ui + published_registry) : 0;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool generation_read(void*, uintptr_t registry, uint32_t* out) {
    const auto r = gf::pins::generation::call(g.owner, reinterpret_cast<void*>(registry));
    if (!r.ok()) return false;
    *out = r.value;
    return true;
}
bool header_read(void*, uintptr_t registry, Header* out) {
    const auto r = gf::pins::listHeader::call(g.owner, reinterpret_cast<void*>(registry));
    if (!r.ok() || reinterpret_cast<uintptr_t>(r.value) != registry + 0x80) return false;
    __try {
        std::memcpy(out, r.value, sizeof *out);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool node_read(void*, uintptr_t at, Node* out) {
    __try { std::memcpy(out, reinterpret_cast<const void*>(at), sizeof *out); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool create_native(void*, uintptr_t registry, const KilnPin* spec, uint32_t* status) {
    struct Result { uint8_t code, reserved[3]; uint32_t detail; };
    struct View { const char* data; size_t length; };
    Result result{0xff, {}, 0};
    int64_t position[3] = {spec->x, spec->y, spec->z};
    View name{spec->name, spec->name_len};
    if (!gf::pins::create::call(g.owner, &result, reinterpret_cast<void*>(registry), position, spec->type, spec->colour, &name).ok())
        return false;
    *status = result.code;
    return true;
}
bool remove_native(void*, uintptr_t registry, uint32_t slot) {
    return gf::pins::remove::call(g.owner, reinterpret_cast<void*>(registry), slot).ok();
}
bool pool_read(void*, uintptr_t registry, Pool* out) {
    __try {
        std::memcpy(&out->slots, reinterpret_cast<const void*>(registry + 0x68), 4);
        std::memcpy(&out->stride, reinterpret_cast<const void*>(registry + 0x6c), 4);
        std::memcpy(&out->nodes, reinterpret_cast<const void*>(registry + 0x40), 8);
        std::memcpy(&out->bitmap, reinterpret_cast<const void*>(registry + 0x98), 8); return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool bitmap_read(void*, uintptr_t at, uint64_t* out) {
    __try { std::memcpy(out, reinterpret_cast<const void*>(at), 8); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
int type_known(void*, uint32_t id) {
    std::lock_guard lock(types_mu);
    return types ? (std::find(types->begin(), types->end(), id) != types->end() ? 1 : 0) : -1;
}
void KILN_CALL retiring(KilnOwner owner, void*) { if (watch) watch->owner_gone(owner); }
KilnResult KILN_CALL t_status(KilnPinsStatus* out) {
    try { return watch ? watch->status(out) : KILN_ERR_UNAVAILABLE; } catch (...) { return KILN_ERR_INTERNAL; }
}
KilnResult KILN_CALL t_snapshot(KilnPin* out, uint32_t cap, uint32_t* count) {
    try { return watch ? watch->snapshot(out, cap, count) : KILN_ERR_UNAVAILABLE; } catch (...) { return KILN_ERR_INTERNAL; }
}
KilnResult KILN_CALL t_subscribe(KilnOwner owner, KilnPinEventFn fn, void* user, KilnHandle* out) {
    try { return watch ? watch->subscribe(owner, fn, user, out) : KILN_ERR_UNAVAILABLE; } catch (...) { return KILN_ERR_INTERNAL; }
}
KilnResult KILN_CALL t_unsubscribe(KilnHandle handle) {
    try { return watch ? watch->unsubscribe(handle) : KILN_ERR_UNAVAILABLE; } catch (...) { return KILN_ERR_INTERNAL; }
}
KilnResult KILN_CALL t_create(KilnOwner owner, const KilnPin* spec, KilnPinDoneFn done, void* user, uint64_t* ticket) {
    try { return watch ? watch->create(owner, spec, done, user, ticket) : KILN_ERR_UNAVAILABLE; } catch (...) { return KILN_ERR_INTERNAL; }
}
KilnResult KILN_CALL t_remove(KilnOwner owner, uint64_t id, KilnPinDoneFn done, void* user, uint64_t* ticket) {
    try { return watch ? watch->remove(owner, id, done, user, ticket) : KILN_ERR_UNAVAILABLE; } catch (...) { return KILN_ERR_INTERNAL; }
}
}
const KilnPinsApi kPinsTable = {{sizeof(KilnPinsApi), KILN_PINS_VERSION}, &t_status, &t_snapshot, &t_subscribe, &t_unsubscribe, &t_create, &t_remove};
void pins_start(bool pre) {
    const bool client = g.side == KILN_SIDE_CLIENT;
    bool sites = client && g.lifecycle && g.client_post && g.api->world && g.api->singleton && g.api->feature &&
                 g.api->feature(text("markers.personal_pins")) && gf::pins::generation::is_resolved() &&
                 gf::pins::listHeader::is_resolved();
    // Where G38UiPlayData publishes the registry: the build's own store, captured (its pattern ties it to the registry
    // the client state's getter returns: pins/client_state.registry needs both captures to agree).
    int64_t published = 0;
    if (sites && (!g.api->constant || g.api->constant(text("pins/ui.registry"), &published) != KILN_OK || published <= 0 ||
                  published % 8 != 0))
        sites = false;
    published_registry = sites ? static_cast<uintptr_t>(published) : 0;
    // The native copy layout is deliberately fixed; any captured change must be requalified before dereferencing it.
    const std::pair<const char*, int64_t> layout[] = {
        {"pins/node.size", sizeof(Node)}, {"pins/node.x", 0}, {"pins/node.y", 8},
        {"pins/node.z", 0x10}, {"pins/node.colour", 0x18}, {"pins/node.type", 0x1c}, {"pins/node.name", 0x20},
        {"pins/node.name_capacity", 128}, {"pins/node.name_len", 0xa0}, {"pins/node.slot", 0xa8},
        {"pins/node.prev", 0xb0}, {"pins/node.next", 0xb8}, {"pins/registry.head", 0x80},
        {"pins/registry.tail", 0x88}, {"pins/registry.count", 0x90}, {"pins/registry.generation", 0x38},
        {"pins/registry.slot_count", 0x68}, {"pins/registry.slot_stride", 0x6c}, {"pins/registry.pool", 0x40}, {"pins/registry.bitmap", 0x98},
    };
    if (sites) for (const auto& [name, expected] : layout) {
        int64_t value = 0;
        if (!g.api->constant || g.api->constant(text(name), &value) != KILN_OK || value != expected) { sites = false; break; }
    }
    write_sites = sites && pre && gf::pins::create::is_resolved() && gf::pins::remove::is_resolved();
    watch = std::make_unique<Watch>(client, sites, false, Access{nullptr, &registry_read, &generation_read, &header_read, &node_read,
                                   &create_native, &remove_native, &pool_read, &bitmap_read, &type_known},
                                   Owners{nullptr, &owner_alive}, !client ? "personal pins are client only" :
                                   !sites ? "needs markers.personal_pins, its checked layout, client Post and world.lifecycle" : nullptr);
}
void pins_ready() {
    owners = static_cast<const KilnOwnersInternalApi*>(g.api->service(text(KILN_OWNERS_INTERNAL_SERVICE), 1));
    if (owners && (owners->header.size < offsetof(KilnOwnersInternalApi, grants) + sizeof owners->grants || !owners->grants)) owners = nullptr;
    const auto* hooks = static_cast<const KilnHooksApi*>(g.api->service(text(KILN_HOOKS_SERVICE), KILN_HOOKS_VERSION));
    KilnHandle handle = 0;
    const bool cleanup = owners && hooks && hooks->header.size >= offsetof(KilnHooksApi, subscribe_owner_retiring) + sizeof hooks->subscribe_owner_retiring &&
                         hooks->subscribe_owner_retiring && hooks->subscribe_owner_retiring(g.owner, &retiring, nullptr, &handle) == KILN_OK;
    if (watch) { watch->events_enabled(cleanup); watch->writes_enabled(cleanup && write_sites); }
}
void pins_types(PinTypeRead read, void* user) {
    std::vector<uint8_t> bytes; auto ids = std::make_shared<std::vector<uint32_t>>();
    const bool ok = read && read(kRegistryGuid, kRegistryType, kMaxRegistryBytes, &bytes, user) && pin_type_ids(bytes, ids.get());
    std::lock_guard lock(types_mu); types = ok ? ids : nullptr;
}
void pins_pre() {
    if (!watch) return;
    try { watch->drain(client_session); }
    catch (const std::exception& e) { watch->lost(e.what()); logf(KILN_LOG_WARN, "pins: write drain failed: %s", e.what()); }
}
void pins_world(const KilnWorldEvent& event) {
    if (event.kind != KILN_WORLD_CLIENT) return;
    if (event.event == KILN_WORLD_STARTED) client_session = event.session;
    else if (event.event == KILN_WORLD_STOPPING) { client_session = 0; if (watch) watch->lost("client world stopped"); }
}
void pins_post() {
    if (!watch) return;
    try { watch->poll(client_session); }
    catch (const std::exception& e) { watch->lost(e.what()); logf(KILN_LOG_WARN, "pins: snapshot unavailable: %s", e.what()); }
}
}  // namespace kmk
#endif
