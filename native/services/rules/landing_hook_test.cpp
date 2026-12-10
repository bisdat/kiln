// SPDX-License-Identifier: MIT
// Execute the production landing read (landing.cpp, kiln_rules.h landing(); since 0.2.0-dev.32.17) on fake worlds: the
// game's GetComponent, a fake kiln.types and the real rule snapshots and late hooks (rules.cpp's store, falls.cpp).
#define KILN_RULES_HOST_TEST
#include "rules.cpp"
#include "falls.cpp"
#include "landing.cpp"
#include "fake_gf.h"

#include <cstdlib>
#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace {
int failures = 0;
void check(bool ok, const char* why) { std::printf("%s %s\n", ok ? "PASS" : "FAIL", why); failures += !ok; }

// ---- the game: three worlds, components by (world, hash, entity) ----
constexpr uintptr_t kServer = 0x5000, kPrediction = 0x6000, kClient = 0x7000;
constexpr uint32_t kColliderHash = 0x11111111u, kTeleportHash = 0x22222222u;
std::map<std::tuple<uintptr_t, uint32_t, uint32_t>, std::vector<uint8_t>> g_components;
bool g_fault = false;
kiln_rules_test::GfHost g_gf;
kiln::gate::functions::CallResult<void*> get_component(void* out, void* world_ptr, uint32_t hash, uint32_t entity) {
    if (g_fault) return {KILN_GF_ERR_FAULTED, nullptr};  // a fault in the game's function (SEH on Windows)
    const auto world = reinterpret_cast<uintptr_t>(world_ptr);
    auto* s = static_cast<kiln_rules_landing::Slice*>(out);
    auto it = g_components.find({world, hash, entity});
    *s = it == g_components.end() ? kiln_rules_landing::Slice{} : kiln_rules_landing::Slice{it->second.data(), it->second.size()};
    return {KILN_OK, out};
}
void collider(uintptr_t world, uint32_t e, uint8_t ready) {
    std::vector<uint8_t> c(84, 0);  // keen::ecs::MovementCollider: 84 bytes on the pinned builds
    c[4] = ready;
    c[5] = 1;  // isEnabled
    g_components[{world, kColliderHash, e}] = c;
}
void teleports(uintptr_t world, uint32_t e, uint8_t count) {
    std::vector<uint8_t> t(16, 0xee);  // keen::ecs::TeleportCount: 16 bytes, the counter a byte at 0
    t[0] = count;
    g_components[{world, kTeleportHash, e}] = t;
}

// ---- the Kiln core ----
bool feature_on = true, has_get = true, has_ready = true;
int thread_kind = -1;  // the world kind whose thread this is, -1: none
uintptr_t live[3] = {kServer, kPrediction, kClient};
bool KILN_CALL feature(KilnStr n) {
    const std::string s(n.ptr, n.len);
    return (s == "rules.landing" && feature_on) || s == "rules.no_glider" || s == "rules.fall_speed";
}
KilnResult KILN_CALL symbol(KilnStr n, uintptr_t* out) {
    const std::string s(n.ptr, n.len);
    if (s == "GetComponent" && has_get) *out = reinterpret_cast<uintptr_t>(&get_component);
    else if (s == "rules/GliderAllowed") *out = 0x1000;
    else if (s == "rules/FallLimit") *out = 0x2000;
    else if (s == "rules/CurrentEntityId" || s == "world/CurrentEntityId") *out = 0x3000;
    else return KILN_ERR_NOT_FOUND;
    return KILN_OK;
}
const void* KILN_CALL service(KilnStr n, uint32_t) {
    return std::string_view(n.ptr, n.len) == KILN_GATE_FUNCTIONS_SERVICE ? g_gf.table() : nullptr;
}
int64_t ready_sig = 4;
KilnResult KILN_CALL constant(KilnStr n, int64_t* out) {
    const std::string s(n.ptr, n.len);
    if (s == "rules/collider.ready" && has_ready) *out = ready_sig;
    else if (s == "rules/grav.actor") *out = 0xd8;
    else if (s == "rules/grav.velocity") *out = 0xcf;
    else if (s == "rules/velocity.y") *out = 4;
    else return KILN_ERR_NOT_FOUND;
    return KILN_OK;
}
bool KILN_CALL on_world_thread(uint32_t kind) { return thread_kind >= 0 && kind == static_cast<uint32_t>(thread_kind); }
uintptr_t KILN_CALL world(uint32_t kind) { return kind < 3 ? live[kind] : 0; }

// ---- kiln.types: the two structs as the pinned builds' reflection has them (sigdb/types/*) ----
struct FakeField { const char* name; uint64_t offset; uint32_t size; };
struct FakeStruct { const char* name; uint32_t hash; uint32_t size; std::vector<FakeField> fields; };
std::vector<FakeStruct> g_types;
uint32_t g_byte = 0;  // a KilnType* standing for a field's type of `size` bytes: &g_byte + size
const KilnType* KILN_CALL by_name(KilnStr n) {
    for (auto& t : g_types)
        if (std::string(n.ptr, n.len) == t.name) return reinterpret_cast<const KilnType*>(&t);
    return nullptr;
}
KilnResult KILN_CALL info(const KilnType* ty, KilnTypeInfo* out) {
    const auto p = reinterpret_cast<uintptr_t>(ty), b = reinterpret_cast<uintptr_t>(&g_byte);
    *out = KilnTypeInfo{};
    out->size = sizeof *out;
    if (p > b && p <= b + 8) {  // a field's scalar type
        out->kind = KILN_TYPE_U8;
        out->type_size = static_cast<uint32_t>(p - b);
        return KILN_OK;
    }
    const auto* t = reinterpret_cast<const FakeStruct*>(ty);
    out->kind = KILN_TYPE_STRUCT;
    out->type_size = t->size;
    out->hash = t->hash;
    out->field_count = static_cast<uint32_t>(t->fields.size());
    return KILN_OK;
}
KilnResult KILN_CALL field(const KilnType* ty, uint32_t i, KilnTypeField* out) {
    const auto* t = reinterpret_cast<const FakeStruct*>(ty);
    if (i >= t->fields.size()) return KILN_ERR_NOT_FOUND;
    const FakeField& f = t->fields[i];
    *out = KilnTypeField{};
    out->name = KilnStr{f.name, std::strlen(f.name)};
    out->type = reinterpret_cast<const KilnType*>(reinterpret_cast<uintptr_t>(&g_byte) + f.size);
    out->offset = f.offset;
    return KILN_OK;
}
void pinned_types() {
    g_types = {{"keen::ecs::MovementCollider", kColliderHash, 84, {{"isEnabled", 5, 1}, {"isWorldColliderReady", 4, 1}}},
               {"keen::ecs::TeleportCount", kTeleportHash, 16, {{"counter", 0, 1}}}};
}
KilnTypesApi make_types() {
    KilnTypesApi t{};
    t.header.size = sizeof t;
    t.type_by_name = &by_name;
    t.type_info = &info;
    t.type_field = &field;
    return t;
}

uint32_t local = 0;
KilnRulesLanding fresh() {
    KilnRulesLanding r{};
    r.size = sizeof r;
    return r;
}
}  // namespace

// rules.cpp's bridge, as the DLL has it (outside the host build): the local player from kiln.client, the program lookups
uint32_t kiln_rules_bridge::local_entity() { return local; }
bool kiln_rules_bridge::program_rules(void*, KilnRulesPlayer*) { return false; }
bool kiln_rules_bridge::actor_gliding(void*) { return false; }

int main() {
    namespace la = kiln_rules_landing;
    KilnApi api{};
    api.size = sizeof api;
    api.service = &service;
    api.feature = &feature;
    api.symbol = &symbol;
    api.constant = &constant;
    api.on_world_thread = &on_world_thread;
    api.world = &world;
    g_gf.custom_resolve = [](std::string_view name, uintptr_t* out) {
        return symbol(KilnStr{name.data(), name.size()}, out) == KILN_OK;
    };
    g_gf.custom_feature = [](std::string_view name) {
        return feature(KilnStr{name.data(), name.size()});
    };
    g_gf.rebuild();
    auto fake_get = kiln::gate::functions::world::getComponent::set_fake(&get_component);
    pinned_types();
    KilnTypesApi types = make_types();
    std::string off;
    KilnRulesLanding r = fresh();

    // ---- what turns the read off, each with its reason ----
    feature_on = false;
    check(la::install(&api, off) == 0 && off.find("rules.landing") != std::string::npos && la::resolve(&types, off) == 0 &&
              !la::on(),
          "without the rules.landing feature the read stays off and status says so");
    feature_on = true;
    has_ready = false;
    off.clear();
    check(la::install(&api, off) == 0 && !off.empty() && la::resolve(&types, off) == 0 && !la::on(),
          "without the collision step's ready capture (rules/collider.ready) the read stays off");
    has_ready = true;
    off.clear();
    check(la::install(&api, off) == 0 && off.empty() && !la::on(), "with the sigdb half in, nothing is on before kiln.types");
    thread_kind = KILN_WORLD_SERVER;
    check(la::read(3, &r) == KILN_ERR_UNAVAILABLE, "until the reflection agrees, landing() refuses: UNAVAILABLE, never a guess");
    check(la::resolve(nullptr, off) == 0 && off.find("kiln.types") != std::string::npos && !la::on(),
          "without kiln.types: off, with the reason");
    g_types[0].fields[1].offset = 6;
    off.clear();
    check(la::resolve(&types, off) == 0 && off.find("not the byte the collision step reads") != std::string::npos,
          "a reflection whose isWorldColliderReady is not where the collision step reads: off (no compiled-in fallback)");
    g_types[0].fields[1] = {"isWorldColliderReady", 4, 4};
    off.clear();
    check(la::resolve(&types, off) == 0 && !off.empty(), "a ready field that is not one byte: off");
    pinned_types();
    g_types[0].fields.pop_back();
    off.clear();
    check(la::resolve(&types, off) == 0 && off.find("isWorldColliderReady") != std::string::npos,
          "a build whose MovementCollider has no isWorldColliderReady: off");
    pinned_types();
    g_types.pop_back();
    off.clear();
    check(la::resolve(&types, off) == 0 && off.find("TeleportCount") != std::string::npos,
          "a build without TeleportCount: off (a second teleport could not be told)");
    pinned_types();
    g_types[1].fields[0].size = 3;
    off.clear();
    check(la::resolve(&types, off) == 0 && off.find("count") != std::string::npos, "a counter that is not 1, 2 or 4 bytes: off");
    pinned_types();
    off.clear();
    check(la::resolve(&types, off) == KILN_RULES_HOOK_LANDING && off.empty() && la::on(),
          "the pinned builds' reflection agrees with sigdb: KILN_RULES_HOOK_LANDING");

    // ---- arguments and threads ----
    KilnRulesLanding small = fresh();
    small.size = 16;
    check(la::read(3, &small) == KILN_ERR_INVALID_ARGUMENT && la::read(3, nullptr) == KILN_ERR_INVALID_ARGUMENT,
          "a smaller struct or none: INVALID_ARGUMENT");
    thread_kind = -1;
    check(la::read(3, &r) == KILN_ERR_WRONG_THREAD, "off every world's thread: WRONG_THREAD");

    // ---- the server world ----
    thread_kind = KILN_WORLD_SERVER;
    check(la::read(0, &r) == KILN_ERR_INVALID_ARGUMENT, "the server world: entity 0 is no player");
    check(la::read(3, &r) == KILN_ERR_NOT_FOUND, "a character without a MovementCollider: NOT_FOUND");
    collider(kServer, 3, 0);
    teleports(kServer, 3, 7);
    r = fresh();
    check(la::read(3, &r) == KILN_OK && r.size == sizeof r && r.entity == 3 && r.world_kind == KILN_WORLD_SERVER &&
              r.flags == (KILN_RULES_LANDING_READY_KNOWN | KILN_RULES_LANDING_TELEPORTS_KNOWN) && r.teleports == 7 &&
              r.rules_flags == 0 && r.fall_speed == 1.0f && r.hooks == 0,
          "ground not loaded: READY_KNOWN without READY; the teleport count; no rules, the game's fall, no hook placed");
    collider(kServer, 3, 1);
    teleports(kServer, 3, 8);
    check(la::read(3, &r) == KILN_OK && (r.flags & KILN_RULES_LANDING_READY) && r.teleports == 8,
          "the game set isWorldColliderReady: READY; a teleport the game carried out: the count moved on");
    g_components.erase({kServer, kTeleportHash, 3});
    check(la::read(3, &r) == KILN_OK && !(r.flags & KILN_RULES_LANDING_TELEPORTS_KNOWN) && r.teleports == 0,
          "no TeleportCount on the character: TELEPORTS_KNOWN clear (the caller cannot tell teleports apart)");
    teleports(kServer, 3, 8);
    g_components[{kServer, kColliderHash, 3}].resize(4);
    check(la::read(3, &r) == KILN_OK && !(r.flags & KILN_RULES_LANDING_READY_KNOWN),
          "a MovementCollider too short for the byte: READY_KNOWN clear, nothing read past it");
    collider(kServer, 3, 1);
    g_fault = true;
    check(la::read(3, &r) == KILN_ERR_NOT_FOUND, "GetComponent faults: NOT_FOUND (guarded)");
    g_fault = false;

    // the protection in effect: the snapshot the hooks read, and which late hooks are placed
    std::string falls_off;
    kiln_rules_falls::install(&api, 0, true, falls_off);
    KilnRulesPlayer protect = kDefault;
    protect.flags = KILN_RULES_NO_GLIDER;
    protect.fall_speed = 0.0f;
    store(g_players[3], &protect);
    check(la::read(3, &r) == KILN_OK && r.rules_flags == KILN_RULES_NO_GLIDER && r.fall_speed == 0.0f && r.hooks == 0,
          "the rules are set but no world started: the hooks are not placed, and landing() says so");
    kiln_rules_falls::world_started();
    kiln_rules_falls::tick();
    check(la::read(3, &r) == KILN_OK && r.hooks == (KILN_RULES_HOOK_NO_GLIDER | KILN_RULES_HOOK_FALL_SPEED),
          "after the next tick both late hooks are placed: hooks carries them");
    check(la::read(4, &r) == KILN_ERR_NOT_FOUND, "another player without a collider: NOT_FOUND, not player 3's state");

    // ---- a game's client thread: the local player, its readiness in the prediction world, its teleport count in the
    // client world (the server's, replicated) ----
    thread_kind = KILN_WORLD_CLIENT;
    check(la::read(0, &r) == KILN_ERR_UNAVAILABLE, "a game with no local player yet: UNAVAILABLE");
    local = 5;
    check(la::read(3, &r) == KILN_ERR_NOT_FOUND, "a game reads only its own player");
    collider(kPrediction, 5, 0);
    teleports(kPrediction, 5, 9);  // the prediction world's copy: never read
    teleports(kClient, 5, 2);
    collider(kClient, 5, 1);       // nor the client world's readiness
    KilnRulesPlayer mine = kDefault;
    mine.flags = KILN_RULES_NO_GLIDER;
    mine.fall_speed = 0.0f;
    store(g_local, &mine);
    r = fresh();
    check(la::read(0, &r) == KILN_OK && r.entity == 5 && r.world_kind == KILN_WORLD_PREDICTION &&
              r.flags == (KILN_RULES_LANDING_READY_KNOWN | KILN_RULES_LANDING_TELEPORTS_KNOWN) && r.teleports == 2 &&
              r.rules_flags == KILN_RULES_NO_GLIDER && r.fall_speed == 0.0f,
          "entity 0 on a game: the local player's readiness from the prediction world (not ready), its teleport count "
          "from the client world (2, not the prediction world's 9), with the rules its prediction applies");
    {
        // what the game reports to the server (Kiln.Rules RulesNet.NextReport / ProtectedTrips.ClientGround): it confirmed
        // the protection at one count and has seen the trip's teleport once its count moves on from that one
        const uint32_t confirmed = r.teleports;
        teleports(kClient, 5, 3);  // the server's teleport, replicated into the client world
        r = fresh();
        check(la::read(0, &r) == KILN_OK && (r.flags & KILN_RULES_LANDING_TELEPORTS_KNOWN) && r.teleports == 3 &&
                  r.teleports != confirmed,
              "the counter changed on the replicated (client) world: the game's read moves on, so it reports the teleport "
              "seen, though the prediction world's copy stayed");
        teleports(kClient, 5, 2);
        teleports(kPrediction, 5, 10);
        check(la::read(0, &r) == KILN_OK && r.teleports == confirmed,
              "only the prediction world's copy moved: the game has not seen a teleport");
    }
    collider(kPrediction, 5, 1);
    check(la::read(5, &r) == KILN_OK && (r.flags & KILN_RULES_LANDING_READY), "the local player's id works as 0 does");
    g_components.erase({kClient, kTeleportHash, 5});
    r = fresh();
    check(la::read(0, &r) == KILN_OK && (r.flags & KILN_RULES_LANDING_READY) &&
              !(r.flags & KILN_RULES_LANDING_TELEPORTS_KNOWN) && r.teleports == 0,
          "no TeleportCount on the client world's player: TELEPORTS_KNOWN clear, the prediction world's never stands in");
    teleports(kClient, 5, 2);
    live[KILN_WORLD_CLIENT] = 0;
    r = fresh();
    check(la::read(0, &r) == KILN_OK && (r.flags & KILN_RULES_LANDING_READY_KNOWN) &&
              !(r.flags & KILN_RULES_LANDING_TELEPORTS_KNOWN),
          "no client world now: readiness still read, the count unknown");
    live[KILN_WORLD_CLIENT] = kClient;
    live[KILN_WORLD_PREDICTION] = 0;
    check(la::read(0, &r) == KILN_ERR_UNAVAILABLE, "no prediction world now (loading): UNAVAILABLE");
    live[KILN_WORLD_PREDICTION] = kPrediction;
    store(g_local, nullptr);
    check(la::read(0, &r) == KILN_OK && r.rules_flags == 0 && r.fall_speed == 1.0f, "the server's rules ended: the game's fall");

    std::printf(failures ? "landing: %d FAILED\n" : "landing: all passed\n", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
