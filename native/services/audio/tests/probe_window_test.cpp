// SPDX-License-Identifier: MIT
// kiln.audio's SoundStart probe window (audio.h): the probe counts the game's calls for kProbeWindowMs from its first
// sound (the window the 30 s summary reports), then unsubscribes; KILN_AUDIO_PROBE=0 keeps it off, any other value keeps
// it all session; it never leaves before the sound system is known (it also learns it).
#include <cstdio>

#include "../audio.h"

namespace {
int failures = 0;
void check(bool ok, const char* why) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", why);
    failures += !ok;
}
}  // namespace

int main() {
    using kau::kProbeWindowMs;
    using kau::probe_env_keep;
    using kau::probe_env_off;
    using kau::probe_window_over;
    check(kProbeWindowMs == 30000, "the window is the summary's 30 s");
    check(!probe_window_over(false, true, 0, 99999), "no game sound yet: the probe stays");
    check(!probe_window_over(false, true, 1000, 1000 + kProbeWindowMs - 1), "inside the window: the probe stays");
    check(probe_window_over(false, true, 1000, 1000 + kProbeWindowMs), "window over: the probe leaves");
    check(!probe_window_over(false, false, 1000, 1000 + 10 * kProbeWindowMs), "sound system unknown: the probe stays");
    check(!probe_window_over(true, true, 1000, 1000 + 10 * kProbeWindowMs), "KILN_AUDIO_PROBE set: the probe stays");
    check(!probe_window_over(false, true, 5000, 4000), "a clock behind the first sound: the probe stays");

    check(!probe_env_off(nullptr) && !probe_env_keep(nullptr), "unset: the window");
    check(!probe_env_off("") && !probe_env_keep(""), "empty: the window");
    check(probe_env_off("0") && !probe_env_keep("0"), "0: off");
    check(probe_env_off("0x") && !probe_env_keep("0x"), "0...: off (as before)");
    check(!probe_env_off("1") && probe_env_keep("1"), "1: all session");
    check(!probe_env_off("yes") && probe_env_keep("yes"), "any other value: all session (as before: on)");

    std::printf("audio probe window: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
