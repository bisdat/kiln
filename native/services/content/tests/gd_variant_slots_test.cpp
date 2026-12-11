// SPDX-License-Identifier: MIT
// Ability list slots over the real walker and pack slot resolver, not the live binder's fake.
#include "../gamedata_walk.cpp"
#include "../gamedata_packs.cpp"
#include <array>
#include <stdexcept>

namespace kc {
StoreMutex mu;
StoreMutex& store_mutex() { return mu; }
void StoreMutex::lock() { m_.lock(); }
void StoreMutex::unlock() { m_.unlock(); }
bool StoreMutex::try_lock() { return m_.try_lock(); }
bool rd(uintptr_t p, void* out, size_t n) { if (!p) return false; std::memcpy(out, reinterpret_cast<void*>(p), n); return true; }
std::string lower(std::string s) { for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return s; }
uint32_t fnv1a(const void* p, size_t n) { uint32_t h = 2166136261u; for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<const uint8_t*>(p)[i]) * 16777619u; return h; }
std::string ref_text(const uint8_t[16]) { return "none"; }
std::string read_blob_string(uintptr_t) { return {}; }
bool clones_registry_known(const uint8_t[16]) { return false; }
void logf(int, const char*, ...) {}
bool guid_parse(const std::string&, uint8_t[16]) { return false; }
KilnContentValue decode(const Field&, const uint8_t*) { return {}; }
std::map<uintptr_t, std::array<uint8_t, 16>> originals;
bool store_original(uintptr_t p, uint8_t n, uint8_t* out) { const auto it = originals.find(p); if (it == originals.end()) return false; std::memcpy(out, it->second.data(), n); return true; }
bool store_below_registry(uintptr_t, uint8_t, uint8_t*) { return false; }  // attr-gear: no layers here (memory as it is)
namespace gd {
std::map<uint32_t, const TType*> types;
GRegistry fixture_registry;
uintptr_t resource = 0;
uint64_t resource_size = 0;
GRegistry& greg(uint32_t) { return fixture_registry; }
const GEntry* GRegistry::get(uint32_t) const { return entries.empty() ? nullptr : &entries[0]; }
const TType* TType::resolved() const { return this; }
const TType* TType::inner() const { return reinterpret_cast<const TType*>(inner_rec); }
const TType* TField::type() const { return reinterpret_cast<const TType*>(type_rec); }
const TField* TType::field(const std::string& n) const { for (const auto& f : fields) if (f.name == n) return &f; return nullptr; }
const TType* type_hash(uint32_t h) { const auto it = types.find(h); return it == types.end() ? nullptr : it->second; }
const TType* type_named(const std::string& n) { for (const auto& [_, t] : types) if (t->name == n) return t; return nullptr; }
bool res_list(uint32_t, std::vector<std::array<uint8_t, 16>>*) { return false; }
uintptr_t res_data(const uint8_t[16], uint32_t, uint64_t* size) { if (size) *size = resource_size; return resource; }
bool valid_section(uint32_t s) { return s == KILN_GD_SEQUENCES; }
const char* section_name(uint32_t) { return "sequences"; }
}
}

namespace {
using namespace kc;
using namespace kc::gd;
int checks = 0;
void check(bool ok, const char* why) { ++checks; if (!ok) throw std::runtime_error(why); }
uintptr_t rec(const TType& t) { return reinterpret_cast<uintptr_t>(&t); }
TType scalar, time_type, variant, array, configs, event, part, parts, sequence;
void setup() {
    scalar = {.name="keen::sint64", .size=8, .kind=K_S64};
    time_type = {.name="keen::Time", .size=8, .kind=K_STRUCT};
    time_type.fields = {{"value", rec(scalar), 0}};
    variant = {.name="variant", .size=12, .kind=K_BLOBVAR};
    array = {.name="variants", .size=8, .kind=K_BLOBARRAY, .inner_rec=rec(variant)};
    configs = {.name="keen::impact::Configurations", .size=16, .kind=K_STRUCT};
    configs.fields = {{"simple", rec(array), 0}, {"scaled", rec(array), 8}};
    event = {.name="keen::actor::PayUsageCost", .brief="PayUsageCost", .hash=1, .size=24, .kind=K_STRUCT};
    event.fields = {{"time", rec(time_type), 0}, {"impactValues", rec(configs), 8}};
    part = {.name="part", .size=8, .kind=K_STRUCT};
    part.fields = {{"events", rec(array), 0}};
    parts = {.name="parts", .size=8, .kind=K_BLOBARRAY, .inner_rec=rec(part)};
    sequence = {.name="keen::actor::ActorSequenceResource", .hash=2, .size=8, .kind=K_STRUCT};
    sequence.fields = {{"subSequences", rec(parts), 0}};
    types = {{1, &event}, {2, &sequence}};
    fixture_registry.type = &part, fixture_registry.available = true;
}
template<class T> void put(std::vector<uint8_t>& b, size_t at, T v) { std::memcpy(b.data() + at, &v, sizeof v); }
void cases() {
    setup();
    // resource: parts header +0, part/events header +8, two variant headers +16/+28, payloads +40/+64.
    std::vector<uint8_t> b(88);
    resource = reinterpret_cast<uintptr_t>(b.data()), resource_size = b.size();
    put<int32_t>(b, 0, 8), put<uint32_t>(b, 4, 1);
    put<int32_t>(b, 8, 8), put<uint32_t>(b, 12, 2);
    for (size_t i = 0; i < 2; ++i) {
        put<uint32_t>(b, 16 + i * 12, 1), put<int32_t>(b, 20 + i * 12, 20 + i * 12), put<uint32_t>(b, 24 + i * 12, 24);
        put<int64_t>(b, 40 + i * 24, i ? 900 : 650);
    }
    Entry e; e.id = 7, e.addr = resource;
    GEntry sub; sub.id = e.id, sub.addr = resource + 8; fixture_registry.entries = {sub};
    std::vector<std::vector<GdValueSlot>> slots;
    std::string why;
    auto walk = [&](std::vector<std::string> paths) { why.clear(); return gd_variant_slots(KILN_GD_SEQUENCES, e, "subSequences[0].events", event.name, paths, &slots, &why); };
    check(walk({"time", "impactValues.0xaf236ece"}), "normal slots and absent configs resolve");
    check(slots.size() == 2 && slots[0][1].absent && slots[1][1].absent, "absent configs are null slots");
    const int32_t field0 = slots[0][0].field, field1 = slots[1][0].field;
    std::array<uint8_t, 16> original{}; std::memcpy(original.data(), b.data() + 8, 8); originals[resource + 8] = original;
    put<int32_t>(b, 8, 20), put<uint32_t>(b, 12, 1); // patched header selects only the second event
    check(walk({"time"}) && slots.size() == 2 && slots[0][0].addr == resource + 40 && slots[1][0].addr == resource + 64, "original header preserves event identities");
    check(slots[0][0].field == field0 && slots[1][0].field == field1, "slot names stay stable after header replacement");
    originals.clear(); put<int32_t>(b, 8, 8), put<uint32_t>(b, 12, 2);
    put<uint32_t>(b, 36, 4);
    check(!walk({"time"}), "truncated advertised event payload refuses before exposing a leaf");
    put<uint32_t>(b, 36, 24);
    resource_size = 68; // the second event's time and config headers run past this resource
    check(!walk({"impactValues.0xaf236ece"}), "truncated resource refuses instead of reading absent config headers past its end");
    resource_size = 24; // first variant header itself is truncated
    check(!walk({"time"}), "truncated variant header refuses");
    resource_size = b.size();
    check(walk({"time"}) && slots[0][0].field == field0 && slots[1][0].field == field1, "slot names stay stable on reload");
}
// attr-gear: an item can hold one config id twice (27235125: wands' 0x63d242a0 two floats, gliders' 0x9c371827 two whole numbers, the
// unused health-over-time potions' 0xbbe4bf53 a whole and a float). The game's binder writes every config in order (simple, then
// scaled) into the program variable with its id, so the LAST copy is the one a program reads: the configs' JSON names it, the path
// resolves it and Kiln writes it, so the registry's kind of the key (read from this JSON) is the kind kiln.gamedata writes.
void duplicate_configs() {
    TType u32 = {.name="keen::uint32", .size=4, .kind=K_U32};
    TType s32 = {.name="keen::sint32", .size=4, .kind=K_S32};
    TType whole = {.name="keen::impact::Sint32ImpactConfig", .brief="Sint32ImpactConfig", .hash=11, .size=8, .kind=K_STRUCT};
    whole.fields = {{"configId", rec(u32), 0}, {"value", rec(s32), 4}};
    TType timed = {.name="keen::impact::TimeImpactConfig", .brief="TimeImpactConfig", .hash=12, .size=16, .kind=K_STRUCT};
    timed.fields = {{"configId", rec(u32), 0}, {"value", rec(time_type), 8}};
    types[11] = &whole, types[12] = &timed;
    // simple header +0 (two variants at +16), scaled header +8 (none); variant headers +16 (time) and +28 (whole); payloads +40, +56
    std::vector<uint8_t> b(64);
    resource = reinterpret_cast<uintptr_t>(b.data()), resource_size = b.size();
    put<int32_t>(b, 0, 16), put<uint32_t>(b, 4, 2);
    put<uint32_t>(b, 16, 12), put<int32_t>(b, 20, 20), put<uint32_t>(b, 24, 16);  // +20 + 20 = +40
    put<uint32_t>(b, 28, 11), put<int32_t>(b, 32, 24), put<uint32_t>(b, 36, 8);   // +32 + 24 = +56
    put<uint32_t>(b, 40, 0x63d242a0u), put<int64_t>(b, 48, 2500000000);
    put<uint32_t>(b, 56, 0x63d242a0u), put<int32_t>(b, 60, 7);
    const gjson j = node_json(Node{&configs, resource});
    check(j.is_object() && j.size() == 1 && j.begin().value().value("$config", "") == "Sint32ImpactConfig",
          ("a config id held twice reads as the last one (the one a program reads): " + j.dump()).c_str());
    std::vector<Resolved> rs;
    std::string err;
    check(resolve(Root::Plain, Node{&configs, resource}, j.begin().key(), &rs, &err, nullptr) && rs.size() == 1 && rs[0].config == resource + 56,
          "the path of the id resolves the same last config");
    // a copy in scaled comes after every simple one: the last of the id is there (the binder applies scaled after simple)
    b.resize(96);
    resource = reinterpret_cast<uintptr_t>(b.data()), resource_size = b.size();
    put<uint32_t>(b, 4, 1);                                                          // simple: the time config alone
    put<int32_t>(b, 8, 64 - 8), put<uint32_t>(b, 12, 1);                             // scaled header +8: one variant at +64
    put<uint32_t>(b, 64, 11), put<int32_t>(b, 68, 80 - 68), put<uint32_t>(b, 72, 8);  // the whole config's payload at +80
    put<uint32_t>(b, 80, 0x63d242a0u), put<int32_t>(b, 84, 9);
    const gjson j2 = node_json(Node{&configs, resource});
    rs.clear();
    check(j2.is_object() && j2.size() == 1 && j2.begin().value().value("$config", "") == "Sint32ImpactConfig" &&
              resolve(Root::Plain, Node{&configs, resource}, j2.begin().key(), &rs, &err, nullptr) && rs.size() == 1 && rs[0].config == resource + 80,
          ("an id in simple and in scaled: the scaled copy, last in the binder's order: " + j2.dump()).c_str());
    types.erase(11), types.erase(12);
}
}
int main() {
    try { cases(); duplicate_configs(); std::printf("gd-variant-slots-test: %d checks passed\n", checks); return 0; }
    catch (const std::exception& e) { std::printf("gd-variant-slots-test: FAIL: %s\n", e.what()); return 1; }
}
