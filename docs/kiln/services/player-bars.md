# The player's own HUD bars (`Ui.PlayerBars`, client)

Kiln.Ui, client only (namespace `Kiln`). `Ui.PlayerBars` tells a client mod where the game drew each of the local
player's own bars (health, mana, stamina and the focus bar) in the latest UI frame, at the current resolution, UI scale
and HUD layout, whether it drew it at all, and the bar's value and max. It also sets the game's own tick marks per bar,
and plays the HUD's own focus-full cue. Since 0.2.0-dev.32.37 (GitHub #259).

| Layer | Where |
|---|---|
| C table | `native/core/abi/services/kiln_ui_playerbars.h` (`kiln.ui.playerbars` v1) |
| Core service | `native/core/src/services/ui_native_playerbars.cpp`, `ui_playerbars_core.h` |
| Managed | `managed/services/Kiln.Ui/PlayerBars.cs` (`Ui.PlayerBars`, `PlayerBar`, `PlayerBarAnchor`) |
| TestKit | `managed/Kiln.TestKit/Fakes/UiPlayerBars/UiPlayerBarsFake.cs` (`KilnHarness.UiPlayerBars`) |
| Sigdb | `sigdb/symbols/client.d/ui-player-bars.json` (features `ui.player_bars`, `ui.focus_full_cue`) |
| gameFunctions | `ui.resourceBar` (before/after), `ui.hudEventPost` (call), both internal |
| Tests | `native/core/tests/test-ui-playerbars.sh`; `native/core/tests/test-ui-values.sh` (`ui_native_playerbars_test.inc`); `native/services/ui/tests/game_functions_pilot_test.cpp` (`test_playerbars_gf`); `native/services/ui/tests/ui_playerbars_sigdb_test.py`; `managed/tests/Kiln.Ui.Tests/PlayerBarsTests.cs`; `managed/tests/Kiln.TestKit.Tests/UiPlayerBarsFakeTests.cs` |

Capability rows: `ui.player_bars` (`Ui.PlayerBars.Available`, reason in `Ui.PlayerBars.UnavailableReason`) and
`ui.focus_full_cue` (`Ui.PlayerBars.PlayFocusFullCue`). Measured on clients 26430625, 27054636, 27063612, 27093864
and 27234833 by static analysis; not yet seen in a running game.

## How the game draws the bars

The game draws all four bars with one resource bar widget. The HUD status pass draws health, then mana and stamina
(each can be left out: the HUD hides a bar), and a separate pass draws the focus bar (only with a weapon that has a
special ability). Each bar has its own style in the UI bundle; the widget lays the bar out and returns its rectangle.
Kiln reads that rectangle when the widget returns, so it is exactly where the game drew the bar, wherever the layout
put it. The screen rectangle is the canvas rectangle through the UI frame's viewport and pixels per unit, as for
[enemy bars](enemy-bars.md).

## Reading the anchors (`TryGet`, `CopyAll`)

```csharp
if (Ui.PlayerBars.TryGet(PlayerBar.Focus, out var focus) && focus.IsVisible && focus.HasScreenRect)
{
    var topLeft = focus.ScreenPosition;
    var size = focus.ScreenSize;
    Log.Info($"{focus.DisplayName} {focus.Value}/{focus.Max} at {topLeft.X},{topLeft.Y} size {size.X}x{size.Y}");
}
```

`TryGet` and `CopyAll` copy value structs: no allocation, so they are fine inside a per-frame overlay. `IsVisible` is
false for a bar the game did not draw in the latest UI frame (a menu covers the HUD, the HUD leaves the bar out);
`WasSeen` stays true with the last rectangle drawn. `Frame` (on each anchor and `Ui.PlayerBars.Frame`) is the UI frame
counter. A client world change forgets the bars.

```csharp
Span<PlayerBarAnchor> bars = stackalloc PlayerBarAnchor[4];
ulong frame = Ui.PlayerBars.CopyAll(bars);
var mana = bars[(int)PlayerBar.Mana];
Log.Info($"frame {frame}: mana ticks every {mana.GameTickSpacing} (the selected spell's cost)");
```

## Tick marks (`SetTickSpacing`)

The widget draws tick marks across a bar at every multiple of a spacing. The game uses it on the mana bar only (one
tick per cast of the selected spell); health, stamina and focus have none. `SetTickSpacing(bar, spacing)` draws the
game's own ticks at every multiple of `spacing`, in the bar's value units; `0` draws none (it also hides the mana bar's).

```csharp
// one segment per special when a special costs 25 focus
if (Ui.PlayerBars.Available)
    Ui.PlayerBars.SetTickSpacing(PlayerBar.Focus, 25);
// back to the game's own
Ui.PlayerBars.ClearTickSpacing(PlayerBar.Focus);
```

Kiln writes the spacing into the bar only while the game draws it and puts the game's own value back as soon as the
widget returns: no game state changes. Spacings are kept per mod; the most recent mod's applies, and a mod's go when it
clears them or unloads. `GetTickSpacing(bar)` returns the one that applies (null: the game's), and each anchor reports
the spacing drawn (`TickSpacing`, `TickSpacingSet`) and the game's own (`GameTickSpacing`).

## The HUD's focus-full cue (`PlayFocusFullCue`)

When focus reaches its max the game's HUD posts a "focus full" HUD event; the focus bar takes it and plays its
focus-full sound. `PlayFocusFullCue()` posts the same event: the focus bar plays its own sound in the next UI frame. It
changes no value; the bar's full look follows its value. A cue the HUD does not take within about 120 UI frames (no
HUD) is dropped. The weapon glow and its sound are a different notification: [special-ability.md](special-ability.md).

```csharp
if (Capabilities.Is(Ui.PlayerBars.CueCapability))
    Ui.PlayerBars.PlayFocusFullCue();
```

## Only a client can prove

Static analysis and host tests prove the sites, the bar each style is, the tick fraction and the HUD event type on
every measured build, and the logic around them. Only a running game client shows that the rectangles match the bars
on screen at every resolution, UI scale and HUD layout, that the ticks look right on the focus bar, and that the cue
plays the sound.

## Offline unit tests (`Kiln.TestKit`)

```csharp
using var h = new KilnHarness();
h.Step();
h.Run(() => Ui.PlayerBars.SetTickSpacing(PlayerBar.Focus, 25));
h.UiPlayerBars.Frame(new FakePlayerBar
{
    Bar = PlayerBar.Focus,
    CanvasPosition = new System.Numerics.Vector2(40, 630),
    Value = 40,
    Max = 100,
});
var focus = h.Run(() => Ui.PlayerBars.TryGet(PlayerBar.Focus, out var a) ? a : default);
Assert.Equal(25f, focus.TickSpacing);
```
