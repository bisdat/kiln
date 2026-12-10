# Floating damage numbers (kiln.ui.damagenumbers)

Kiln.Ui, client only (namespace `Kiln`). `Ui.DamageNumbers` lets client mods change the text and colour of the game's
floating damage numbers and hit-modifier labels (`Critical`, `Effective`, `Backstab Damage`, `Skillshot`, `Resisted`)
before they draw, hide them globally or per hit, and read live floating damage numbers each frame (screen position,
canvas position, age, scale, alpha and hit metadata) so custom overlays can follow or replace them.

| Layer | Where |
|---|---|
| Managed | `managed/services/Kiln.Ui/DamageNumbers.cs` (`Ui.DamageNumbers`, `DamageNumberEvent`, `DamageNumberSnapshot`, `DamageLabel`) |
| Native | kiln-core's `kiln.ui.damagenumbers` v2 (`native/core/abi/services/kiln_ui_damagenumbers.h`, `native/core/src/services/ui_native_damagenumbers.cpp`) |
| sigdb | `sigdb/symbols/client.d/ui-damage-numbers.json`: `ui.damage_numbers` feature, hooks in `GameUiFrame`, `DoAllDamagePoints`, `DrawDamageNumber`, `DrawDamageNumberValue`, and `DrawDamageLabels` |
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
            ev.SetLabelText(DamageLabel.Critical, "CRIT!");
            ev.SetLabelColor(DamageLabel.Critical, Color.Yellow);
        }
        else if (ev.HasDamageType(DamageType.Fire))
        {
            ev.Color = new Color(255, 140, 40, 255);
        }
        if (ev.HasLabel(DamageLabel.Effective))
        {
            ev.HideLabel(DamageLabel.Effective);
        }
    });
}
```

- **Metadata on `DamageNumberEvent`:** `Id` (stable per-number key across frames), `GameInstanceId` (`0` when
  `IsResourceChange`), `Target`, `Part`, `Attacker`, `Source`, `ImpactId`, `Amount`, `HealthChange`, `Flags` (`HitFlags`),
  `DamageTypes` (`HasDamageType`), `WeaponCategory`, `AttackCategory`, `Reaction` (`HitReaction`), `WorldPosition`,
  `OriginalText`, `IsImmune`, `IsResourceChange`, plus convenience helpers (`IsCritical`, `IsWeakspot`, `IsBackstab`,
  `IsSkillShot`, `IsResisted`, `IsBlocked`, `IsParried`, `IsIneffective`, `IsHealing`, `IsKillingBlow`, `HasLabel`).
- **Editing numbers:** assign `Text` (1..128 UTF-8 bytes without NUL; longer values truncate at a whole UTF-8 character),
  `Color` (`null` keeps the game's colour; alpha < 255 scales the game's fade alpha), or `Hide = true` (suppresses the
  floating number itself while still passing to subsequent handlers, leaving target health-bar hit labels intact, and
  recording `Live` snapshots).
- **Editing hit labels (`DamageLabel`):** assign `HideLabels = true` to suppress all hit-modifier labels for that hit
  (`Critical`, `Effective`, `Backstab Damage`, `Skillshot`, `Resisted`), or control individual labels with
  `HideLabel(label, hide)`, `IsLabelHidden(label)`, `SetLabelText(label, text)`, `GetLabelText(label)`,
  `SetLabelColor(label, color)`, and `GetLabelColor(label)` across both damage numbers and enemy health bars.
- **Fault isolation & cleanup:** five consecutive exceptions isolate a handler. Dispose the returned `IDisposable` or
  unload your mod to unregister cleanly.

## Hide game damage numbers or labels globally

Set `Ui.DamageNumbers.Hidden = true` to suppress all game-drawn floating damage numbers while keeping `Subscribe` handlers
and `Live` snapshots running. Set `Ui.DamageNumbers.LabelsHidden = true` (`LabelsAvailable` true) to suppress all
floating hit-modifier labels (`Critical`, `Effective`, `Backstab Damage`, `Skillshot`, `Resisted`) globally on both damage
numbers and enemy health bars. Setting throws `KilnUnavailableException` when unavailable. Unloading the mod that enabled
hiding reverts it back to `false`.

```csharp
if (Ui.DamageNumbers.Available)
{
    Ui.DamageNumbers.Hidden = true;
}
if (Ui.DamageNumbers.LabelsAvailable)
{
    Ui.DamageNumbers.LabelsHidden = true;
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
        ev.SetLabelText(DamageLabel.Critical, "CRIT!");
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

Native plugins may consume `kiln.ui.damagenumbers` v2 (backwards-compatible with v1) directly
(`native/core/abi/services/kiln_ui_damagenumbers.h`):
- `prepare(status)`: verifies sigdb/layout support and installs hooks lazily (`status->ready = 1`, `status->hidden`,
  `status->labels_hidden`, or reason).
- `set_hidden(owner, hidden)` / `get_hidden(out)`: global number-hide switch attributed to `owner`.
- `set_labels_hidden(owner, hidden)` / `get_labels_hidden(out)`: global hit-label-hide switch attributed to `owner` (v2).
- `subscribe(owner, order, fn, user, handle)` / `unsubscribe(handle)`: per-number UI-thread callback guarded by SEH
  (supports v1 144-byte `KilnUiDamageNumberEdit` and v2 840-byte `KilnUiDamageNumberEdit` with per-label masks/text/color).
- `copy_live(out, capacity, count, frame)`: lock-free double-buffered copy of active snapshots (up to 128 per frame).

## Not checked in a game

Read and statically verified across Enshrouded client builds `27054636`, `27063612`, `27093864`, and `27234833`
(`ui_damagenumbers_sigdb_test.py` and `kiln-fptool` on all eight mid-hook sites); not yet verified in a live running client:

- live `ScreenPosition` and `AgeSeconds` values from `GameUiFrame` (`sys10`) in a live 2560x1440 / scaled client;
- visual text replacement, colour override, and label suppression/retexting on numbers and enemy spatial health bars in combat;
- pixel alignment of hit-modifier labels when retexted to longer custom strings.
