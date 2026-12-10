// SPDX-License-Identifier: MIT
// Execute the four production client distance hooks on the host, without running a game or a Windows binary.
#define KILN_RULES_HOST_TEST
#include "rules.cpp"
#include "view_ranges.cpp"
#include "fake_gf.h"

#include <array>
#include <limits>
#include <vector>

namespace {
int failures = 0;
void check(bool ok, const std::string& why) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", why.c_str());
    failures += !ok;
}
using Handler = void (*)(KilnRegisters&);
struct Site {
    const char* symbol;
    const char* feature;
    uint32_t bit;
    Handler handler;
    float KilnRulesPlayer::*field;
    float vanilla;
    bool squared;
    void (*write_scalar)(KilnRegisters&, float);
};
template <typename Tap, void (*Fn)(typename Tap::ModifyEvent&)>
void invoke_site(KilnRegisters& c) {
    auto ev = Tap::ModifyEvent::from_regs_(&c, 0);
    Fn(ev);
    ev.flush_(&c);
}
const std::array<Site, 4> sites{{
    {"rules/client.PlayerCompassDistance", "rules.player_compass", KILN_RULES_HOOK_PLAYER_COMPASS,
     &invoke_site<kiln_rules_view_ranges::CompassTap, &kiln_rules_view_ranges::hk_compass>,
     &KilnRulesPlayer::player_compass_distance, 200, true,
     [](KilnRegisters& c, float v) { std::memcpy(c.xmm7.bytes, &v, sizeof v); }},
    {"rules/client.PlayerNameplateDistance", "rules.player_nameplate", KILN_RULES_HOOK_PLAYER_NAMEPLATE,
     &invoke_site<kiln_rules_view_ranges::NameplateTap, &kiln_rules_view_ranges::hk_nameplate>,
     &KilnRulesPlayer::player_nameplate_distance, 70, false,
     [](KilnRegisters& c, float v) { std::memcpy(c.xmm6.bytes, &v, sizeof v); }},
    {"rules/client.PlayerNearDistance", "rules.player_near", KILN_RULES_HOOK_PLAYER_NEAR,
     &invoke_site<kiln_rules_view_ranges::NearTap, &kiln_rules_view_ranges::hk_near>,
     &KilnRulesPlayer::player_near_distance, 50, true,
     [](KilnRegisters& c, float v) { std::memcpy(c.xmm0.bytes, &v, sizeof v); }},
    {"rules/client.PlayerNearDistanceExtra", "rules.player_near_extra", KILN_RULES_HOOK_PLAYER_NEAR_EXTRA,
     &invoke_site<kiln_rules_view_ranges::NearExtraTap, &kiln_rules_view_ranges::hk_near_extra>,
     &KilnRulesPlayer::player_near_distance, 50, true,
     [](KilnRegisters& c, float v) { std::memcpy(c.xmm0.bytes, &v, sizeof v); }},
}};
kiln_rules_test::GfHost g_gf;
uint32_t side = KILN_SIDE_CLIENT;
std::string missing_feature, missing_symbol, wrong_literal;
std::vector<uintptr_t> installed;
std::vector<std::string> logs;
float compass_literal = 40000, base_literal = 50, extra_literal = 20, near_literal = 2500, bad_literal = 123;
uint32_t KILN_CALL get_side() { return side; }
bool KILN_CALL feature(KilnStr name) { return std::string(name.ptr, name.len) != missing_feature; }
void KILN_CALL log(KilnOwner, int32_t, KilnStr text) { logs.emplace_back(text.ptr, text.len); }
const void* KILN_CALL service(KilnStr name, uint32_t) {
    return std::string_view(name.ptr, name.len) == KILN_GATE_FUNCTIONS_SERVICE ? g_gf.table() : nullptr;
}
KilnResult KILN_CALL symbol(KilnStr name, uintptr_t* out) {
    const std::string n(name.ptr, name.len);
    *out = 0;
    for (size_t i = 0; i < sites.size(); ++i)
        if (n == sites[i].symbol) *out = 0x1000 + 0x100 * i;
    for (const auto& [key, value] : std::array<std::pair<const char*, float*>, 5>{{
             {"rules/client.CompassLiteral", &compass_literal}, {"rules/client.NameplateBaseLiteral", &base_literal},
             {"rules/client.NameplateExtraLiteral", &extra_literal}, {"rules/client.NearLiteral", &near_literal},
             {"rules/client.NearExtraLiteral", &near_literal}}})
        if (n == key) *out = reinterpret_cast<uintptr_t>(n == wrong_literal ? &bad_literal : value);
    if (n == missing_symbol) *out = 0;
    return *out ? KILN_OK : KILN_ERR_NOT_FOUND;
}
void on_install(uintptr_t target) { installed.push_back(target); }
constexpr uint32_t all_hooks = KILN_RULES_HOOK_PLAYER_COMPASS | KILN_RULES_HOOK_PLAYER_NAMEPLATE |
                               KILN_RULES_HOOK_PLAYER_NEAR | KILN_RULES_HOOK_PLAYER_NEAR_EXTRA;
void unchanged(const Site& s, const char* why) {
    KilnRegisters c;
    std::memset(&c, 0x5a, sizeof c);
    const auto before = c;
    s.handler(c);
    check(std::memcmp(&before, &c, sizeof c) == 0, std::string(s.feature) + ": " + why);
}
}  // namespace

int main() {
    // Store server rules for a displayed player: none of the HUD hooks may borrow these instead of the viewer's.
    auto other = kDefault;
    other.player_compass_distance = other.player_nameplate_distance = other.player_near_distance = 999;
    store(g_players[7], &other);
    for (const auto& s : sites) {
        store(g_local, nullptr);
        unchanged(s, "no local rule leaves every register intact despite another player's rules");
        for (float value : {25.0f, 350.0f}) {
            auto r = kDefault;
            r.*s.field = value;
            store(g_local, &r);
            KilnRulesPlayer out;
            check(load(g_local, &out) && !is_default(out), std::string(s.feature) + ": a distance-only rule is active");
            KilnRegisters c;
            std::memset(&c, 0x5a, sizeof c);
            auto expected = c;
            s.write_scalar(expected, s.squared ? value * value : value);
            s.handler(c);
            check(std::memcmp(&expected, &c, sizeof c) == 0,
                  std::string(s.feature) + ": only its scalar register changes, upper lanes and all other registers stay");
        }
        for (float value : {0.0f, s.vanilla, -1.0f, std::numeric_limits<float>::quiet_NaN(),
                            std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()}) {
            auto r = kDefault;
            r.*s.field = value;
            // Even with other active rules, 0 / explicit vanilla / invalid distances must not change the HUD register.
            r.flags = KILN_RULES_IGNORE_ENEMIES;
            store(g_local, &r);
            unchanged(s, "zero, vanilla or invalid value leaves every register intact");
        }
        for (uint32_t size : {24u, 48u, 56u}) {
            auto r = other;
            r.size = size;
            KilnRulesPlayer in, out;
            check(read_in(&r, &in), std::string(s.feature) + ": older ABI accepted");
            store(g_local, &in);
            check(!load(g_local, &out) && out.player_compass_distance == 0 && out.player_nameplate_distance == 0 &&
                  out.player_near_distance == 0, std::string(s.feature) + ": older ABI keeps all three vanilla defaults");
            unchanged(s, "older ABI leaves every register intact");
        }
        for (uint32_t size : {57u, 59u}) {
            auto r = other;
            r.size = size;
            KilnRulesPlayer in;
            check(read_in(&r, &in) && is_default(in), std::string(s.feature) + ": an incomplete tail float stays vanilla");
        }
        store(g_local, nullptr);
        unchanged(s, "reset restores vanilla without writing any register");
    }
    auto r = kDefault;
    r.player_compass_distance = 123;
    r.player_nameplate_distance = 234;
    r.player_near_distance = 345;
    store(g_local, &r);
    KilnRulesPlayer out;
    check(load(g_local, &out) && out.player_compass_distance == 123 && out.player_nameplate_distance == 234 &&
          out.player_near_distance == 345, "three independent distances round-trip without clamping increases");
    r = kDefault;
    r.player_compass_distance = 200;
    r.player_nameplate_distance = 70;
    r.player_near_distance = 50;
    check(is_default(r), "explicit vanilla distances are a default rule set");
    for (float value : {-1.0f, NAN, INFINITY, -INFINITY}) {
        r.player_compass_distance = r.player_nameplate_distance = r.player_near_distance = value;
        store(g_local, &r);
        check(!load(g_local, &out) && is_default(out), "invalid distances alone normalize to vanilla defaults");
    }

    KilnApi api{};
    api.size = sizeof api;
    api.service = &service;
    api.side = &get_side;
    api.feature = &feature;
    api.symbol = &symbol;
    api.log = &log;
    g_api = &api;
    g_gf.custom_resolve = [](std::string_view name, uintptr_t* out) {
        return symbol(KilnStr{name.data(), name.size()}, out) == KILN_OK;
    };
    g_gf.custom_feature = [](std::string_view name) {
        return feature(KilnStr{name.data(), name.size()});
    };
    g_gf.on_install = &on_install;
    auto rebuild_gf = [&] {
        kiln_rules_view_ranges::g_subs.compass.reset();
        kiln_rules_view_ranges::g_subs.nameplate.reset();
        kiln_rules_view_ranges::g_subs.near_dist.reset();
        kiln_rules_view_ranges::g_subs.near_extra.reset();
        g_gf.side = side;
        g_gf.rebuild();
    };
    std::string off;
    rebuild_gf();
    check(kiln_rules_view_ranges::install(&api, 1, off) == all_hooks && off.empty() && installed.size() == 4,
          "client installs all four distinct sites");
    check(installed == std::vector<uintptr_t>{0x1000, 0x1100, 0x1200, 0x1300}, "only the four client sites are installed");
    check(!kiln_rules_view_ranges::g_subs.compass && !kiln_rules_view_ranges::g_subs.nameplate &&
              !kiln_rules_view_ranges::g_subs.near_dist && !kiln_rules_view_ranges::g_subs.near_extra,
          "idle local rules park all four view-range subscriptions after install");
    {
        // Also verify full dispatch through GameFunctionsCore write-masking on an installed tap.
        auto r2 = kDefault;
        r2.player_compass_distance = 120.0f;
        store(g_local, &r2);
        check(kiln_rules_view_ranges::g_subs.compass && !kiln_rules_view_ranges::g_subs.nameplate &&
                  !kiln_rules_view_ranges::g_subs.near_dist && !kiln_rules_view_ranges::g_subs.near_extra,
              "setting only compass distance arms only the compass subscription");
        KilnRegisters c;
        std::memset(&c, 0x5a, sizeof c);
        auto expected = c;
        const float sq = 120.0f * 120.0f;
        std::memcpy(expected.xmm7.bytes, &sq, sizeof sq);
        kiln_rules_view_ranges::CompassTap::trigger_for_test(c);
        check(std::memcmp(&expected, &c, sizeof c) == 0,
              "installed tap dispatched via GameFunctionsCore changes only scalar xmm7");
        r2 = kDefault;
        r2.player_nameplate_distance = 90.0f;
        store(g_local, &r2);
        check(!kiln_rules_view_ranges::g_subs.compass && kiln_rules_view_ranges::g_subs.nameplate &&
                  !kiln_rules_view_ranges::g_subs.near_dist && !kiln_rules_view_ranges::g_subs.near_extra,
              "switching to nameplate distance disarms compass and arms only nameplate");
        r2 = kDefault;
        r2.player_near_distance = 80.0f;
        store(g_local, &r2);
        check(!kiln_rules_view_ranges::g_subs.compass && !kiln_rules_view_ranges::g_subs.nameplate &&
                  kiln_rules_view_ranges::g_subs.near_dist && kiln_rules_view_ranges::g_subs.near_extra,
              "switching to near distance arms both near subscriptions only");
        store(g_local, nullptr);
        check(!kiln_rules_view_ranges::g_subs.compass && !kiln_rules_view_ranges::g_subs.nameplate &&
                  !kiln_rules_view_ranges::g_subs.near_dist && !kiln_rules_view_ranges::g_subs.near_extra,
              "clearing local rules unsubscribes all view-range hooks again");
        g_gf.rebuild();
        g_gf.fail_target = 0x1000;
        logs.clear();
        r2 = kDefault;
        r2.player_compass_distance = 120.0f;
        store(g_local, &r2);
        check(!kiln_rules_view_ranges::g_subs.compass && logs.size() == 1 &&
                  logs[0].find("rules/client.PlayerCompassDistance") != std::string::npos,
              "re-arm failure in sync logs a diagnostic naming the site");
        g_gf.fail_target = 0;
        store(g_local, nullptr);
        logs.clear();
    }
    side = KILN_SIDE_SERVER;
    installed.clear();
    rebuild_gf();
    check(kiln_rules_view_ranges::install(&api, 1, off) == 0 && installed.empty() && off.empty(),
          "dedicated server installs none even with all client symbols and features supplied");
    side = KILN_SIDE_CLIENT;
    for (const auto& s : sites) {
        for (int mode = 0; mode < 3; ++mode) {
            missing_feature = mode == 0 ? s.feature : "";
            missing_symbol = mode == 1 ? s.symbol : "";
            g_gf.fail_target = mode == 2 ? 0x1000 + (&s - sites.data()) * 0x100 : 0;
            installed.clear();
            logs.clear();
            off.clear();
            rebuild_gf();
            const auto bits = kiln_rules_view_ranges::install(&api, 1, off);
            check(bits == (all_hooks & ~s.bit) && installed.size() == 3 && off.find(s.feature) != std::string::npos,
                  std::string(s.feature) + ": missing feature/symbol or refused install disables only its hook");
            if (mode == 2) check(logs.size() == 1 && logs[0].find(s.symbol) != std::string::npos, "install failure log names the site");
        }
        missing_feature.clear();
        missing_symbol.clear();
        g_gf.fail_target = 0;
    }
    for (const auto& [literal, bit] : std::array<std::pair<const char*, uint32_t>, 5>{{
             {"rules/client.CompassLiteral", KILN_RULES_HOOK_PLAYER_COMPASS},
             {"rules/client.NameplateBaseLiteral", KILN_RULES_HOOK_PLAYER_NAMEPLATE},
             {"rules/client.NameplateExtraLiteral", KILN_RULES_HOOK_PLAYER_NAMEPLATE},
             {"rules/client.NearLiteral", KILN_RULES_HOOK_PLAYER_NEAR},
             {"rules/client.NearExtraLiteral", KILN_RULES_HOOK_PLAYER_NEAR_EXTRA}}}) {
        wrong_literal = literal;
        installed.clear();
        off.clear();
        rebuild_gf();
        check(kiln_rules_view_ranges::install(&api, 1, off) == (all_hooks & ~bit) && installed.size() == 3 && !off.empty(),
              std::string(literal) + ": a changed literal refuses only its own hook");
    }
    store(g_local, nullptr);
    store(g_players[7], nullptr);
    std::printf("view ranges hook: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
