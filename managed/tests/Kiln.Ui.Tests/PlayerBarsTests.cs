// SPDX-License-Identifier: MIT
// Ui.PlayerBars without the game: the C ABI layouts (native/core/abi/services/kiln_ui_playerbars.h), the snapshot mapping
// and display names (kiln#259).
using System.Numerics;
using Xunit;

namespace Kiln.PlayerBarsTests;

public sealed unsafe class PlayerBarsTests
{
    [Fact]
    public void AbiStructLayoutsMatchC11()
    {
        Assert.Equal(72, sizeof(PlayerBarsNative.NativeSnapshot));
        Assert.Equal(24 + PlayerBarsNative.ReasonMax, sizeof(PlayerBarsNative.NativeStatus));
        Assert.Equal(8 + 6 * 8, sizeof(PlayerBarsNative.Table));
    }

    [Fact]
    public void SnapshotMapsFlagsRectanglesAndTicks()
    {
        var s = new PlayerBarsNative.NativeSnapshot
        {
            Bar = 3,
            Flags = PlayerBarsNative.SnapVisible | PlayerBarsNative.SnapSeen | PlayerBarsNative.SnapScreen | PlayerBarsNative.SnapTicksSet,
            Value = 40, Max = 100,
            CanvasX = 10, CanvasY = 20, CanvasW = 260, CanvasH = 6,
            ScreenX = 30, ScreenY = 50, ScreenW = 520, ScreenH = 12,
            TickSpacing = 25, GameTickSpacing = 0, Frame = 9,
        };
        var a = PlayerBarAnchor.FromNative(s);
        Assert.Equal(PlayerBar.Focus, a.Bar);
        Assert.True(a.IsVisible && a.WasSeen && a.HasScreenRect && a.TickSpacingSet);
        Assert.Equal(new Vector2(10, 20), a.CanvasPosition);
        Assert.Equal(new Vector2(520, 12), a.ScreenSize);
        Assert.Equal(25f, a.TickSpacing);
        Assert.Equal(9UL, a.Frame);
        Assert.Equal("Focus", a.DisplayName);
    }

    [Fact]
    public void DisplayNamesAreNeverNull()
    {
        foreach (var bar in Enum.GetValues<PlayerBar>())
            Assert.False(string.IsNullOrEmpty(new PlayerBarAnchor { Bar = bar }.DisplayName));
        Assert.False(string.IsNullOrEmpty(default(PlayerBarAnchor).DisplayName));
        Assert.False(string.IsNullOrEmpty(new PlayerBarAnchor { Bar = (PlayerBar)42 }.DisplayName));
    }
}
