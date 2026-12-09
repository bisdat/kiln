# gameFunctions (function registry)

<!-- Generated from schema/registry/gameFunctions.json by tools/registrygen/registrygen.py. Do not edit. -->

Canonical registry of game functions and mid-function taps exposed through kiln.gate.functions. Every cataloged function carries its sigdb symbol, process side, thread expectation, stability tier, allowed entry modes, Win64 parameter signature, and declared mid-function register taps.

- Version: 0.1.0, experimental (KILNX035)
- C ABI service: `kiln.gate.functions` (`native/core/abi/services/kiln_gate_functions.h`)
- C++20 typed bindings: per-area headers `native/core/abi/game_functions/<area>.g.h` or umbrella `native/core/abi/game_functions.g.h` (`namespace kiln::gate::functions`)

## Functions

| Id | Display name | Side | Thread | Stability | Modes | Capability | Symbol | Taps |
|---|---|---|---|---|---|---|---|---|
| `ui.gameUiFrame` | Game UI Frame | client | clientMain | service | observe, before, after | `ui.screens` | `ui/GameUiFrame` | slotLoaded, confirmInsert |
| `ui.recordFrame` | Render Frame Recording | client | render | internal | taps only | `ui.character_preview_backend` | `preview/RecordFrame` | entry, recordHook |
| `ui.dispatchCommand` | UI Command Dispatch | client | clientMain | service | call, observe, before, after | `items.client_moves` | `clientitems/UiDispatch` | - |
| `ui.commandLoop` | UI Command Loop | client | clientMain | internal | observe, before, after | `items.client_moves` | `clientitems/UiCommandLoop` | - |
| `items.equipItem` | Equip Item | both | jobWorker | advanced | call, observe, before, after, cancel | `items.equip` | `items/EquipItem` | - |
| `combat.applyDamage` | Apply Damage | both | jobWorker | service | taps only | `combat.damage_calc` | `combat/ApplyDamage` | damageRaw, damageHit, damageTarget, damageFinal, damageQueued, damageQueuedFallback |

## Signatures and taps

### `ui.gameUiFrame`

Client per-frame game UI update pass (native/services/ui/game.cpp). Runs on the client main UI thread once per frame.

- Stable id: `0x00360001`
- Symbol: `ui/GameUiFrame` (client, clientMain, win64)
- Stability: service; capability: `ui.screens`
- Parameters: uiSystem: opaquePtr (rcx), arg2: opaquePtr (rdx)
- Returns: `void`

| Tap | Symbol | Mode | Checked | Capability | Reads | Writes |
|---|---|---|---|---|---|---|
| `slotLoaded` | `preview/UiSlotHook` | observe | no | `ui.character_preview_backend` | uiSlot:opaquePtr (rcx) | - |
| `confirmInsert` | `ui/ConfirmFrameInsert` | observe | no | `ui.confirm` | - | - |

### `ui.recordFrame`

Client render-frame recording entry (native/services/ui/character_preview.cpp). Mid-hooked via taps at entry and +0x5ef so stack arguments are never disturbed.

- Stable id: `0x00360002`
- Symbol: `preview/RecordFrame` (client, render, win64)
- Stability: internal; capability: `ui.character_preview_backend`
- Parameters: application: opaquePtr (rcx)
- Returns: `void`

| Tap | Symbol | Mode | Checked | Capability | Reads | Writes |
|---|---|---|---|---|---|---|
| `entry` | `preview/RecordFrame` | observe | no | `ui.character_preview_backend` | application:opaquePtr (rcx) | - |
| `recordHook` | `preview/RecordHook` | observe | no | `ui.character_preview_backend` | optionsSlot:opaquePtr (r14), frameBase:opaquePtr (rbp) | - |

### `ui.dispatchCommand`

Dispatches a client UI inventory or equipment command packet to the game client (native/services/items/client_items.cpp).

- Stable id: `0x00360003`
- Symbol: `clientitems/UiDispatch` (client, clientMain, win64)
- Stability: service; capability: `items.client_moves`
- Parameters: client: opaquePtr (rcx), cmd: opaquePtr (rdx)
- Returns: `void`

### `ui.commandLoop`

Per-frame client UI command pump entered on the main thread (native/services/items/client_items.cpp).

- Stable id: `0x00360004`
- Symbol: `clientitems/UiCommandLoop` (client, clientMain, win64)
- Stability: internal; capability: `items.client_moves`
- Parameters: application: opaquePtr (rcx)
- Returns: `void`

### `items.equipItem`

Equips an item from an inventory slot into a keen::EquipmentSlot inside an inventory transaction (native/services/items/engine.h).

- Stable id: `0x00360005`
- Symbol: `items/EquipItem` (both, jobWorker, win64)
- Stability: advanced; capability: `items.equip`
- Parameters: resultOut: sretPtr (rcx), tx: opaquePtr (rdx), fromSlot: slotId (r8), equipSlot: enum:keen::EquipmentSlot (r9b)
- Returns: `opaquePtr`

### `combat.applyDamage`

Scope anchor for the game's damage computation (native/services/combat/damage.cpp). Observed through six checked read-only mid-function taps.

- Stable id: `0x00360006`
- Symbol: `combat/ApplyDamage` (both, jobWorker, win64)
- Stability: service; capability: `combat.damage_calc`
- Parameters: resultOut: sretPtr (rcx), args: opaquePtr (rdx), ctx: opaquePtr (r8)
- Returns: `opaquePtr`

| Tap | Symbol | Mode | Checked | Capability | Reads | Writes |
|---|---|---|---|---|---|---|
| `damageRaw` | `combat/DamageRaw` | observe | yes | `combat.damage_calc` | rawSum:s32 (eax), frameBase:opaquePtr (rbp) | - |
| `damageHit` | `combat/DamageHit` | observe | yes | `combat.damage_calc` | hitSum:s32 (eax), frameBase:opaquePtr (rbp), critChance:f32 (xmm11), critFactor:f32 (xmm13), weaponScale:f32 (xmm14), statScale:f32 (xmm15) | - |
| `damageTarget` | `combat/DamageTarget` | observe | yes | `combat.damage_calc` | frameBase:opaquePtr (rbp) | - |
| `damageFinal` | `combat/DamageFinal` | observe | yes | `combat.damage_calc` | finalSum:s32 (eax), frameBase:opaquePtr (rbp), stackPtr:opaquePtr (rsp), attacker:entityId (r12d), target:entityId (r15d), attackCategory:u8 (sil) | - |
| `damageQueued` | `combat/DamageQueued` | observe | yes | `combat.damage_calc` | hitRecord:opaquePtr (rax), frameBase:opaquePtr (rbp) | - |
| `damageQueuedFallback` | `combat/DamageQueuedFallback` | observe | yes | `combat.damage_calc` | hitRecord:opaquePtr (rax), frameBase:opaquePtr (rbp) | - |

