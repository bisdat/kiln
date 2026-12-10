# Enemy health bars and level badges (`Ui.EnemyBars`, client)

Kiln.Ui, client only (namespace `Kiln`). `Ui.EnemyBars` lets client mods hide Enshrouded's overhead hostile health bars
and level badges globally or per entity without touching the player's saved HUD settings, and read each enemy's live
projected screen and canvas anchor coordinates even while hidden so replacement bars can align directly over enemies.

| Layer | Where |
|---|---|
| C table | `native/core/abi/services/kiln_ui_enemybars.h` (`kiln.ui.enemybars` v1) |
| Core service | `native/core/src/services/ui_native_enemybars.cpp`, `ui_enemybars_core.h` |
| Managed | `managed/services/Kiln.Ui/EnemyBars.cs` (`Ui.EnemyBars`, `EnemyBarKind`, `EnemyBarSnapshot`) |
| TestKit | `managed/Kiln.TestKit/Fakes/UiEnemyBars/UiEnemyBarsFake.cs` (`KilnHarness.UiEnemyBars`) |
| Sigdb | `sigdb/symbols/client.d/ui-enemy-bars.json`, `sites-ui-core-client.json` (`ui/EnemyBarGate`) |
| Tests | `native/core/tests/test-ui-enemybars.sh`; `native/core/tests/test-ui-values.sh` (`ui_native_enemybars_test.inc`); `native/services/ui/tests/ui_enemybars_sigdb_test.py`; `managed/tests/Kiln.Ui.Tests/EnemyBarsTests.cs`; `managed/tests/Kiln.TestKit.Tests/UiEnemyBarsFakeTests.cs` |

Capability row: `ui.enemy_bars` (`Ui.EnemyBars.Available`, reason in `Ui.EnemyBars.UnavailableReason`). Read across
all pinned client builds (`26404966` through `27234833`) by static analysis and `kiln-fptool`; not yet seen in a
running game.

## Checking availability and hiding globally

Check `Ui.EnemyBars.Available` before enabling `Ui.EnemyBars.Hidden`. Global `Hidden` is tracked per mod: if Mod A
and Mod B both set `Hidden = true`, bars remain suppressed even if Mod B sets `Hidden = false`, until Mod A clears it
or unloads. Reverts automatically on mod unload without modifying `GameUiData` saved settings.

```csharp
if (!Ui.EnemyBars.Available)
{
    Log.Info($"EnemyBars unavailable: {Ui.EnemyBars.UnavailableReason}");
    return;
}

Ui.EnemyBars.Hidden = true;
```

Global `Hidden` suppresses Enshrouded's hostile health-bar group (`Hostile`, `Neutral`, `Wildlife`: matching the
game's `hideHostileHealthBars` HUD option) and leaves friendly player/ally/tamed widgets (`Friendly`, `Pacified`,
`Tamed`) visible. The top-of-screen boss health banner (`bossRoot`, `hideBossHealthBar`) and `Boss` widgets bypass
the overhead `ui/EnemyBarGate` check completely and are unaffected by `Hidden` or `Hide(entity)`.

## Hiding specific entities (`Hide`, `Show`, `ClearHidden`)

Call `Ui.EnemyBars.Hide(entity)` to hide a single entity's overhead bar and badge across any gated overhead widget
kind (`Hostile`, `Neutral`, `Wildlife`, `Friendly`, `Pacified`, `Tamed`), `Show(entity)` to release your mod's hold on
that entity, or `ClearHidden()` to drop all per-entity holds owned by your mod without changing `Hidden`. Boss
(`EnemyBarKind.Boss`) bars are not routed through `ui/EnemyBarGate` and are unaffected.

```csharp
if (Ui.EnemyBars.Available)
{
    Ui.EnemyBars.Hide(target);
    if (Ui.EnemyBars.IsHidden(target))
        Ui.EnemyBars.Show(target);
    Ui.EnemyBars.ClearHidden();
}
```

Per-entity holds are refcounted across mods and cleared automatically when your mod unloads or when the client world
stops or disconnects (`Hidden` stays intact across world changes until your mod clears it or unloads).

## Reading live anchors (`Live`, `CopyLive`, `TryGetAnchor`)

Enshrouded projects world-space anchor points into canvas units before testing `ui/EnemyBarGate`. `kiln.ui.enemybars`
records each visible or mod-hidden widget's `ScreenPosition`, `CanvasPosition`, `Health`, `MaxHealth`, `Level`,
`Alpha`, `Scale`, and flags BEFORE skipping the game's draw call, and reads the active UI frame's `sys10` viewport and
PPU from `GameUiFrame` so `ScreenPosition` converts accurately to swapchain pixels.

```csharp
var bars = new List<EnemyBarSnapshot>();
ulong frame = Ui.EnemyBars.CopyLive(bars);
if (Ui.EnemyBars.TryGetAnchor(target, out var snap))
{
    var pos = snap.ScreenPosition;
    Log.Info($"frame {frame}: {snap.DisplayName} at {pos.X},{pos.Y}");
}
```

Use `CopyLive(destination)` or `TryGetAnchor(entity, out snapshot)` inside per-frame overlay drawing to avoid list
allocations; `Ui.EnemyBars.Live` allocates a convenience copy per read.

## Offline unit tests (`Kiln.TestKit`)

Use `harness.UiEnemyBars.Frame(params FakeEnemyBar[])` to simulate overhead widget frames offline, and
`harness.UiEnemyBars.ResetWorld()` to test disconnect cleanup:

```csharp
using var h = new KilnHarness();
h.Step();
h.Run(() => Ui.EnemyBars.Hidden = true);
var drawn = h.UiEnemyBars.Frame(new FakeEnemyBar
{
    Entity = new EntityId(42),
    Kind = EnemyBarKind.Hostile,
    Health = 80,
    MaxHealth = 100,
    Level = 12,
    CanvasPosition = new System.Numerics.Vector2(400, 300),
    ScreenPosition = new System.Numerics.Vector2(600, 450),
});
Assert.True(drawn[0].Hidden);
var found = h.Run(() => Ui.EnemyBars.TryGetAnchor(new EntityId(42), out var s) ? s : null);
Assert.NotNull(found);
```
