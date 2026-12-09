# Floating damage numbers (kiln.ui.damagenumbers)

Kiln.Ui, client only (namespace `Kiln`). `Ui.DamageNumbers` lets client mods change the text and colour of the game's
floating damage numbers before they draw, hide them globally or per hit, and read live floating damage numbers each frame
(screen position, canvas position, age, scale, alpha and hit metadata) so custom overlays can follow or replace them.

| Layer | Where |
|---|---|
| Managed | `managed/services/Kiln.Ui/DamageNumbers.cs` (`Ui.DamageNumbers`, `DamageNumberEvent`, `DamageNumberSnapshot`) |
| Native | kiln-core's `kiln.ui.damagenumbers` v1 (`native/core/abi/services/kiln_ui_damagenumbers.h`, `native/core/src/services/ui_native_damagenumbers.cpp`) |
| sigdb | `sigdb/symbols/client.d/ui-damage-numbers.json`: `ui.damage_numbers` feature, hooks in `DoAllDamagePoints` and `DrawDamageNumber` / `DrawDamageNumberValue` |
| Tests | `native/core/tests/test-ui-damagenumbers.sh`; `native/core/tests/test-ui-values.sh` (`ui_native_damagenumbers_test.inc`); `native/services/ui/tests/ui_damagenumbers_sigdb_test.py`; `managed/tests/Kiln.Ui.Tests/DamageNumbersTests.cs`; `managed/tests/Kiln.TestKit.Tests/UiDamageNumbersFakeTests.cs` |
| Capability | `ui.damage_numbers`; service `kiln.ui.damagenumbers` |

## Change text, colour, or hide per hit

`Ui.DamageNumbers.Subscribe` invokes your handler once on the game's UI thread when a floating damage number first draws
(before `NativeTextLine` lays out its text). Handlers run in ascending `order` (ties in registration order), so later
handlers see edits made by earlier ones.

```csharp
if (!Ui.DamageNumbers.Available)
{
    Log.Info($"DamageNumbers unavailable: {Ui.DamageNumbers.UnavailableReason}");
}
else
{
    using var sub = Ui.DamageNumbers.Subscribe(ev =>
    {
        if (ev.IsResourceChange)
        {
            ev.Hide = true;
            return;
        }
        if (ev.IsCritical)
        {
            ev.Text = $"{ev.OriginalText}!";
            ev.Color = Color.Yellow;
        }
        else if (ev.HasDamageType(DamageType.Fire))
        {
            ev.Color = new Color(255, 140, 40, 255);
        }
    });
}
```

- **Metadata on `DamageNumberEvent`:** `Id` (stable per-number key across frames), `GameInstanceId` (`0` when
  `IsResourceChange`), `Target`, `Part`, `Attacker`, `Source`, `ImpactId`, `Amount`, `HealthChange`, `Flags` (`HitFlags`),
  `DamageTypes` (`HasDamageType`), `WeaponCategory`, `AttackCategory`, `Reaction` (`HitReaction`), `WorldPosition`,
  `OriginalText`, `IsImmune`, `IsResourceChange`, plus convenience helpers (`IsCritical`, `IsWeakspot`, `IsBackstab`,
  `IsBlocked`, `IsParried`, `IsIneffective`, `IsHealing`, `IsKillingBlow`).
- **Editing:** assign `Text` (1..128 UTF-8 bytes without NUL; longer values truncate at a whole UTF-8 character), `Color`
  (`null` keeps the game's colour; alpha < 255 scales the game's fade alpha), or `Hide = true` (suppresses the game's frame,
  number text, and Crit!/Weakspot labels while still passing to subsequent handlers and recording `Live` snapshots).
- **Fault isolation & cleanup:** five consecutive exceptions isolate a handler. Dispose the returned `IDisposable` or
  unload your mod to unregister cleanly.

## Hide game damage numbers globally

Set `Ui.DamageNumbers.Hidden = true` to suppress all game-drawn floating damage numbers while keeping `Subscribe` handlers
and `Live` snapshots running. Setting `Hidden` throws `KilnUnavailableException` when `Available` is false. Unloading the
mod that enabled hiding reverts `Hidden` back to `false`.

```csharp
if (Ui.DamageNumbers.Available)
{
    Ui.DamageNumbers.Hidden = true;
}
```

## Read live damage numbers

`Ui.DamageNumbers.Live` (or allocation-free `Ui.DamageNumbers.CopyLive(destination)`) returns double-buffered snapshots
of all live numbers from the last completed UI frame (`DoAllDamagePoints`): `ScreenPosition` (swapchain pixels),
`CanvasPosition` (1920x1080 UI canvas units), `AgeSeconds`, `DurationSeconds` (1.1 s normal, 0.65 s Immune), `Alpha`,
`Scale`, `Text`, `Color`, `Hidden`, and hit metadata.

```csharp
foreach (var n in Ui.DamageNumbers.Live)
{
    // Draw custom overlay UI near n.ScreenPosition using n.AgeSeconds, n.Alpha, n.Scale, n.Text
    _ = (n.Id, n.ScreenPosition, n.AgeSeconds, n.DurationSeconds, n.Alpha, n.Text);
}
```

## Testing offline with Kiln.TestKit

Use `harness.UiDamageNumbers.Frame(params FakeDamageNumber[])` to drive simulated client damage-number frames offline
without launching the game client:

```csharp
using var h = new KilnHarness();
h.Step();

using var sub = h.Run(() => Ui.DamageNumbers.Subscribe(ev =>
{
    if (ev.IsCritical)
    {
        ev.Text = $"{ev.OriginalText}!";
        ev.Color = Color.Yellow;
    }
}));

var drawn = h.UiDamageNumbers.Frame(new FakeDamageNumber
{
    GameInstanceId = 1,
    HealthChange = -250,
    Flags = HitFlags.Crit,
});
```

## Native plugins

Native plugins may consume `kiln.ui.damagenumbers` v1 directly (`native/core/abi/services/kiln_ui_damagenumbers.h`):
- `prepare(status)`: verifies sigdb/layout support and installs hooks lazily (`status->ready = 1` or reason).
- `set_hidden(owner, hidden)` / `get_hidden(out)`: global hide switch attributed to `owner`.
- `subscribe(owner, order, fn, user, handle)` / `unsubscribe(handle)`: per-number UI-thread callback guarded by SEH.
- `copy_live(out, capacity, count, frame)`: lock-free double-buffered copy of active snapshots (up to 128 per frame).

## Not checked in a game

Read and statically verified against Enshrouded client build `27093864` (`ui_damagenumbers_sigdb_test.py` and `kiln-fptool`
on all five mid-hook sites); not yet verified in a live running client:

- visual text replacement and colour override alignment on Crit, Weakspot, Healing, ResourceChange, and Immune paths;
- global/per-hit hide behaviour cleanly suppressing Crit! / Weakspot tags and health-change ticks in combat;
- pixel accuracy of `ScreenPosition` vs dear ImGui / overlay coordinates across UI scale settings.
