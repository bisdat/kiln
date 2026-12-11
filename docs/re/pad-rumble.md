# Controller rumble on PC (kiln#251)

Client Steam build 27234833 (`enshrouded.exe` sha256 `598f0973…`, TimeDateStamp `0x6B181721`). RVAs are client RVAs
(image base `0x140000000`). Reported by zetsubou-io in kiln#251; checked here with llvm-objdump over the exe, the
game's reflection (`tools/kfc/kfc.py types`) and a survey of the client's sound containers (`tools/kfc`).

Evidence tags as in [audio.md](audio.md): **[refl]** reflection, **[data]** game files with counts, **[dis]**
disassembly, **[report]** zetsubou-io's findings in kiln#251 (not re-run here), **[hyp]** not verified.

## Short answers
- **The game's vibration is sound-driven.** A `SoundContainerResource` with `gamepadVibration` on also plays its sound
  (or the clip of its `extraRumble` entry) on a "gamepad vibration" output, at `gamepadVibrationIntensity`, for a pad
  that takes audio as haptics. **[refl] [dis]**
- **The PC build never creates that output.** The caller of `SoundSystem::create` (`0x107C0F0`) writes
  `mov word [rsp+0x69], 0` at `0x911A1B`: the option bytes for the gamepad speaker (+0x29) and the gamepad vibration
  (+0x2A) are 0, so the outputs' ids at `SoundSystem+0x3AC98` (speaker) and `+0x3AC9C` (vibration) stay 0. **[dis]**
- **Turning it on is not enough** (zetsubou-io's run): with +0x2A set the output exists and fills (the WASAPI back end
  never opens the pad's endpoint, nothing drains it; after 8 sounds `[sound] Failed to add new instance into bus ''`).
  Kiln does not turn it on. **[report]**
- **XInput's setter is in the exe but never called.** `0xFDEF60` (one device: two floats into `XINPUT_VIBRATION` at
  +0x38, then a flush) and `0xFDEF90` (find the device by id) end in `0xFDEFF0`, which calls `XInputSetState` (log
  `[rumble] XInputSetState returned result value 0x%08x.`); nothing calls the two setters. **[report] [dis]**
- **What Kiln does:** it observes the moment the game decides to send a sound to the vibration output (on PC too: the
  decision comes before the test of the output's id) and reports it (kiln.audio `subscribe_vibration`,
  `Audio.OnGamepadVibration`); it drives the motors itself through `XInputSetState` of the XInput library the game polls
  (kiln.ui.input `rumble_play`, `PadRumble`); and the player's "Controller rumble" setting (off by default) maps the
  first onto the second. No game byte is written.

## Where the game decides (SoundPlay `0x109BE60`) **[dis]**
`SoundPlay(SoundSystem* sys /*rcx*/, Request* request /*rdx -> rdi*/, ...)` starts one queued sound request on the
main thread (`SoundStart` queues it). With `rsi` the `SoundContainerResource` and `r13` the chosen entry:

| Where | What |
|---|---|
| `0x109C38C..0x109C3AE` | `[rbp+0x70]` = vibration wanted: the container's `gamepadVibration` (+0x48) and the request's flag bit 0x8 (`[rdi+0x19]`; a play for the local pad **[hyp]**) |
| `0x109C3AE..0x109C409` | the main output (skipped with `muteOnMain`, +0x40) |
| `0x109C412..0x109C4F9` | the speaker output: `gamepadSpeaker` (+0x41), id `[sys+0x3AC98]`, volume `gamepadSpeakerVolume` (+0x44) |
| `0x109C4FD` | `cmp [rbp+0x70], r14b; je` past the vibration block |
| **`0x109C507`** | `lea r12, [r15+0x3AC9C]`: **Kiln's tap** (`audio/SoundPlayVibration`), past the decision, before the id test |
| `0x109C50E` | `cmp [r12], r14d; je`: the output does not exist (PC): skip |
| `0x109C518` | `test al, 2; jne`: the request's flag 0x2 (`[rbp+0x60]` = `[rdi+0x19]`): no pad output |
| `0x109C541..0x109C56B` | the clip: the entry's sound GUID `[r13+4]`; when `extraRumble` (+0x68, `BlobOptional`: `i32` offset from the field) is set, the clip at `+0x68 + offset` instead; volume `gamepadVibrationIntensity` (+0x4C), pitch 1.0 |
| `0x109C58B` | the start on the vibration output (`0x1097A30(sys, flags, output id, &clip, &params)`); its failure logs `Failed to start gamepad vibration sound for '%s'` (`0x1E0E630`) |

The request's position is at `[rdi+0x60]` (x, y) and `[rdi+0x70]` (z), 32.32 fixed metres, the same that goes into the
main output's play parameters (`0x109C352`, `0x109C366`). The tap reads `rsi`, `r13`, `rdi` and `al`, all set on every
path into `0x109C4FD`.

What Kiln captures per build (sigdb `client.d/audio.json`, feature `audio.vibration`): `audio/SoundPlay` (prologue),
`audio/SoundPlayVibration` (the site, scoped to SoundPlay), constants `audio/vib.channel` (0x3AC9C), `vib.skip` (2),
`vib.entry_sound` (4), `vib.extra` (0x68), `vib.intensity` (0x4C) from the site's pattern, and `vib.position` (0x60),
`vib.position_z` (0x70) from the main output's parameter copy. The container's `hasPosition`, `minDistance`,
`maxDistance` and the clip's `duration` and `debugName` come from kiln.types by name. The tap is the gameFunctions
entry `audio.soundPlay`, tap `vibration` (observe).

## The containers (client 27234833) **[data]**
| | Count |
|---|---|
| `SoundContainerResource` | 7,019 |
| with `gamepadVibration` | 412 |
| with `gamepadSpeaker` | 432 |
| with an `extraRumble` clip | 3 (2 distinct clips: 1.8 s and 6.5 s, both streamed) |
| `gamepadVibrationIntensity` of the 412 | 1.0 in 248; 2.04 in 31; 1.8 in 11; up to 10 (4) |

So the vibration of almost every container is its own sound effect played into the pad's haptics (the DualSense way);
XInput has two motors, not a speaker, so Kiln's setting turns each such sound into a short fading pulse (Kiln.Audio's
mapping, [services/audio.md](../kiln/services/audio.md)).

## XInput and Steam Input **[dis] [hyp]**
- The game loads XInput at run time (`xinput1_4`, else `1_3`, else `9_1_0`) and polls `XInputGetStateEx` (ordinal 100)
  (`0x140fd47c9..0x140fd483f`, docs/kiln/ui.md). Kiln calls `XInputSetState` of the library the game's polls go through
  (input.cpp records it), at its export's entry: a hook there (Steam Input's overlay, which maps its virtual pads, or
  another loader's) gets Kiln's call as it gets the game's polls. Kiln never hooks `XInputSetState`.
- PlayStation pads without Steam Input are read through DirectInput (`0xFDF690`, product GUIDs `05c4054c-…`,
  `0ce6054c-…`), with no force feedback: no rumble reaches them.
- A pad through Steam Input rumbles only when Steam presents it to the game as an Xbox (XInput) controller; zetsubou-io's
  Steam log showed `mapping uses xinput : false` for the game's layout. **[hyp]** not checked on a DualSense here.

## Settings the game keeps **[report]**
`gamepad.rumbleIntensity` (user_settings.json, default 1.0) and the reflected names `gamepadVibration` /
`gamepadVibrationIntensity` of the settings. Kiln does not read them: on PC nothing applies them, and the player's
strength is Kiln's own setting.
