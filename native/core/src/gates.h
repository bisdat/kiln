// SPDX-License-Identifier: MIT
// The client gate can hold capabilities until guided real-game checks pass. Its list is empty in 0.2.0-dev.29.
// The list is native/core/gates/*.json (README.md there), compiled in. While a name is held:
//   - kiln.caps shows it unavailable, reason policy, text "game test pending: <check ids>" (caps.cpp, the core's own
//     report: unavailable beats whatever a service reports, and a sigdb feature whose symbols resolved);
//   - KilnApi.feature() answers false for it (api.cpp).
// kiln.json's "preview" lifts it (config.cpp): true for every name, or a list of names.
// The running exe's build record adds its own holds (set_build_holds, since 0.2.0-dev.32.6): held the same way, never
// lifted by "preview".
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace kiln::gates {

enum : uint32_t { kBoth = 0, kServer = 1, kClient = 2 };  // Gate.side (gen.py writes the numbers)

struct Gate {
    const char* name;    // the capability
    const char* checks;  // "03-c11, 03-c12": the guided checks that open it
    uint32_t side;       // kBoth, or the one side it is held on
};

struct Held {
    std::string name;
    std::string text;  // "game test pending: 03-c11, 03-c12"
};

// Once at boot, after kiln.json's side section was applied, before early plugins or service init. `side` is KILN_SIDE_*.
// preview_all / preview: kiln.json's "preview". A name in `preview` that the list does not hold is logged as a warning.
void configure(uint32_t side, bool preview_all, const std::vector<std::string>& preview);

// A snapshot of what is held on this side, sorted by name. Before configure(): everything in the list. Any thread.
std::vector<Held> held();
// `name` is held. Any thread, including before or during boot configuration.
bool is_held(std::string_view name);
// Monotonic version bumped whenever the published hold snapshot changes (any thread).
uint64_t version();

// The running exe's build record holds (config.h build_holds, docs/kiln/sigport.md "Holds", since 0.2.0-dev.32.6): they
// join what is held on this side as rows like the list's, with the text kBuildHoldText + reason + kBuildHoldTail, so
// every reader of the gate (kiln.caps, KilnApi.feature(), kiln_caps_held(), Capability.IsHeld) treats them alike. Each
// replaces the list's row of the same name; kiln.json "preview" never lifts them (they are added after it, in
// configure() too). Replaces the build holds of an earlier call; a name added by this call that the last one did not
// have is one kiln.log line ("hold: <kind> <name> is off on this game build: <reason>"), so a hold is named once
// however often boot hands the set again. A name that is no capability name (1 to 96 bytes of [A-Za-z0-9._/-]) is a
// warning and skipped. After it, kiln.caps must rebuild its gate rows (caps::holds_changed()).
struct BuildHeld {
    std::string name;
    std::string reason;
    const char* kind;  // "feature" or "capability", for the log line
};
void set_build_holds(const std::vector<BuildHeld>& holds);
inline constexpr std::string_view kBuildHoldText = "game test pending: ";  // KILN_CAP_GATE_TEXT: kiln_caps_held() is true
inline constexpr std::string_view kBuildHoldTail = " (held on this game build)";
std::string build_hold_text(std::string_view reason);  // the row's text of a build hold

// Host tests: another list than the compiled one (nullptr: the compiled one). Call before configure(). The release
// policy's rows (sfi_release_policy.h) join the compiled list only.
void use_list_for_tests(const Gate* list);
// Host tests: another list, with the release policy's rows as for the compiled list (nullptr: the compiled one).
void use_policy_list_for_tests(const Gate* list);

}  // namespace kiln::gates
