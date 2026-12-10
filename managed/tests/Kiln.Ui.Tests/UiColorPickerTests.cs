// SPDX-License-Identifier: MIT
// UiDraw.ColorPicker's colour maths (UiColorMath): RGB to HSV and back for every channel step, hue wrapping and clamping,
// the pointer-to-colour mapping of the saturation/value square and the hue bar (clamped at and beyond their edges), and the
// remembered hue and saturation of a grey or black pick.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Xunit;

namespace Kiln.UiColorPickerTests;

public sealed class UiColorPickerTests
{
    [Fact]
    public void Every_rgb_colour_survives_a_round_trip_through_hsv()
    {
        for (var r = 0; r <= 255; r += 5)
        for (var g = 0; g <= 255; g += 5)
        for (var b = 0; b <= 255; b += 5)
        {
            var c = new Color((byte)r, (byte)g, (byte)b, 77);
            var (h, s, v) = UiColorMath.ToHsv(c);
            Assert.InRange(h, 0f, 1f);
            Assert.True(h < 1f);
            Assert.InRange(s, 0f, 1f);
            Assert.InRange(v, 0f, 1f);
            Assert.Equal(c, UiColorMath.FromHsv(h, s, v, 77));
        }
        // the channel extremes in between the steps
        foreach (var x in new byte[] { 1, 2, 127, 128, 253, 254 })
        {
            var c = new Color(x, (byte)(255 - x), (byte)(x / 2), 255);
            var (h, s, v) = UiColorMath.ToHsv(c);
            Assert.Equal(c, UiColorMath.FromHsv(h, s, v, 255));
        }
    }

    [Fact]
    public void Known_colours_have_their_hues()
    {
        Assert.Equal((0f, 1f, 1f), UiColorMath.ToHsv(new Color(255, 0, 0)));
        Assert.Equal(1f / 3, UiColorMath.ToHsv(new Color(0, 255, 0)).H, 5);
        Assert.Equal(2f / 3, UiColorMath.ToHsv(new Color(0, 0, 255)).H, 5);
        Assert.Equal(1f / 6, UiColorMath.ToHsv(new Color(255, 255, 0)).H, 5);
        Assert.Equal((0f, 0f, 0f), UiColorMath.ToHsv(new Color(0, 0, 0)));
        var grey = UiColorMath.ToHsv(new Color(128, 128, 128));
        Assert.Equal(0f, grey.S);
        Assert.Equal(128f / 255, grey.V, 5);

        Assert.Equal(new Color(255, 0, 0), UiColorMath.FromHsv(0, 1, 1));
        Assert.Equal(new Color(0, 255, 255), UiColorMath.FromHsv(0.5f, 1, 1));
        Assert.Equal(new Color(255, 255, 255), UiColorMath.FromHsv(0.7f, 0, 1));
        Assert.Equal(new Color(0, 0, 0), UiColorMath.FromHsv(0.7f, 1, 0));
    }

    [Fact]
    public void Out_of_range_inputs_are_clamped_and_hue_wraps()
    {
        Assert.Equal(UiColorMath.FromHsv(0.25f, 1, 1), UiColorMath.FromHsv(1.25f, 1, 1));
        Assert.Equal(UiColorMath.FromHsv(0.75f, 1, 1), UiColorMath.FromHsv(-0.25f, 1, 1));
        Assert.Equal(UiColorMath.FromHsv(0, 1, 1), UiColorMath.FromHsv(1f, 1, 1));
        Assert.Equal(UiColorMath.FromHsv(0.3f, 1, 1), UiColorMath.FromHsv(0.3f, 7, 1));
        Assert.Equal(UiColorMath.FromHsv(0.3f, 0, 0.5f), UiColorMath.FromHsv(0.3f, -2, 0.5f));
        Assert.Equal(new Color(0, 0, 0), UiColorMath.FromHsv(0.3f, 1, -1));
        Assert.Equal(UiColorMath.FromHsv(0.3f, 0.5f, 1), UiColorMath.FromHsv(0.3f, 0.5f, 9));
        Assert.Equal(new Color(0, 0, 0, 9), UiColorMath.FromHsv(float.NaN, float.NaN, float.NaN, 9));
        Assert.Equal(UiColorMath.FromHsv(0, 1, 1), UiColorMath.FromHsv(float.PositiveInfinity, 1, 1));
        Assert.Equal(0f, UiColorMath.Clamp01(float.NaN));
        Assert.Equal(1f, UiColorMath.Clamp01(float.PositiveInfinity));
        Assert.Equal(0f, UiColorMath.Clamp01(-3));
        Assert.Equal(0.5f, UiColorMath.Clamp01(0.5f));
    }

    [Fact]
    public void The_pointer_maps_to_saturation_value_and_hue_clamped_to_the_widget()
    {
        // the square: saturation left to right, value top (1) to bottom (0)
        Assert.Equal((0f, 1f), UiColorMath.PickSv(100, 50, 100, 50, 200, 150));
        Assert.Equal((1f, 0f), UiColorMath.PickSv(200, 150, 100, 50, 200, 150));
        Assert.Equal((0.25f, 0.75f), UiColorMath.PickSv(125, 75, 100, 50, 200, 150));
        Assert.Equal((0f, 1f), UiColorMath.PickSv(-500, -500, 100, 50, 200, 150));
        Assert.Equal((1f, 0f), UiColorMath.PickSv(900, 900, 100, 50, 200, 150));
        Assert.Equal((0f, 1f), UiColorMath.PickSv(150, 100, 100, 50, 100, 50));     // a zero-size widget picks nothing new
        // the bar: hue top (0) to bottom, the bottom edge is the top's red again
        Assert.Equal(0f, UiColorMath.PickHue(50, 50, 150));
        Assert.Equal(0.5f, UiColorMath.PickHue(100, 50, 150));
        Assert.Equal(0f, UiColorMath.PickHue(-5, 50, 150));
        Assert.True(UiColorMath.PickHue(150, 50, 150) < 1f);
        Assert.True(UiColorMath.PickHue(999, 50, 150) < 1f);
        Assert.Equal(0f, UiColorMath.PickHue(70, 50, 50));
    }

    [Fact]
    public void A_grey_or_black_pick_keeps_the_hue_and_saturation_it_had()
    {
        var state = new UiColorMath.PickerState();
        var red = new Color(200, 30, 30);
        state.Sync(red);
        var hueBefore = state.H;
        var satBefore = state.S;

        // drag the value to the bottom: black, but the hue and saturation stay where the player left them
        state.V = 0;
        var black = state.Current(255);
        Assert.Equal(new Color(0, 0, 0), black);
        state.Sync(black);
        Assert.Equal(hueBefore, state.H);
        Assert.Equal(satBefore, state.S);

        // to grey: saturation 0 keeps the hue
        state.V = 0.5f;
        state.S = 0;
        var grey = state.Current(255);
        state.Sync(grey);
        Assert.Equal(hueBefore, state.H);

        // a colour set from outside (another value than the picker made) is read again
        state.Sync(new Color(0, 0, 255));
        Assert.Equal(2f / 3, state.H, 5);
        Assert.Equal(1f, state.S);
        Assert.Equal(1f, state.V);
    }
}

/// <summary>The widget on the test kiln.ui table: a press and drag in the square or the bar picks, a swatch picks with one
/// click and keeps the alpha, nothing pressed changes nothing, and an older kiln.ui without the layout calls draws a note.</summary>
public sealed unsafe class UiColorPickerWidgetTests : IDisposable
{
    private readonly IKilnBackend _previous;
    private readonly UiDraw _ui = new();
    private UiNative.TableDrag* _drag;

    private static string _label = "";
    private static string _active = "";
    private static string _click = "";
    private static float _px, _py;
    private static int _rects;
    private static bool _quiet;   // the fake records no labels (its own allocations would hide the widget's)
    private static readonly List<string> Labels = [];

    public UiColorPickerWidgetTests()
    {
        _previous = Backend.Current;
        FakeUi.FakeUiTable.Install();
        Backend.Current = new FakeUi.FakeUiTable.Backend();
        UiNative.ResetForTests();
        ref var t = ref FakeUi.FakeUiTable.Table->Base.Base.Base;
        t.SameLine = &SameLine;
        ref var t3 = ref FakeUi.FakeUiTable.Table->Base;
        t3.SelectableEx = &SelectableEx;
        t3.GetItem = &GetItem;
        t3.DrawRectIn = &DrawRectIn;
        _drag = (UiNative.TableDrag*)NativeMemory.AllocZeroed((nuint)sizeof(UiNative.TableDrag));
        _drag->PointerFn = &PointerFn;
        UiNative.DragOverride = _drag;
        _label = _active = _click = "";
        _rects = 0;
        _quiet = false;
        Labels.Clear();
    }

    public void Dispose()
    {
        UiNative.DragOverride = null;
        NativeMemory.Free(_drag);
        UiNative.ResetForTests();
        Backend.Current = _previous;
        FakeUi.FakeUiTable.Free();
    }

    // the square is (100, 50) to (260, 210), the bar (270, 50) to (290, 210), a swatch 20 px
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void SameLine(float offset, float spacing) { }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte SelectableEx(NativeStr label, byte selected, uint flags, float w, float h)
    {
        if (_quiet) return 0;
        _label = label.ToString();
        Labels.Add(_label);
        return _label == _click ? (byte)1 : (byte)0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void GetItem(UiNative.Item* it)
    {
        var size = it->Size;
        *it = default;
        it->Size = size;
        (it->MinX, it->MinY, it->MaxX, it->MaxY) = _label switch
        {
            "##sv" => (100f, 50f, 260f, 210f),
            "##hue" => (270f, 50f, 290f, 210f),
            _ => (100f, 220f, 120f, 240f),
        };
        it->Active = _label == _active ? (byte)1 : (byte)0;
        it->Visible = 1;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void PushIdQuiet(NativeStr id) { }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void DrawRectIn(uint layer, float x0, float y0, float x1, float y1, uint c, float r, float t) => _rects++;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte PointerFn(UiNative.Pointer* p)
    {
        p->Flags = UiNative.PointerValid;
        p->X = _px;
        p->Y = _py;
        p->Held = _active.Length > 0 ? 1u : 0u;
        return 1;
    }

    [Fact]
    public void A_drag_in_the_square_and_the_bar_picks_the_colour_under_the_pointer()
    {
        var c = new Color(255, 0, 0, 200);   // hue 0
        Assert.False(_ui.ColorPicker("drag", ref c, size: 160));
        Assert.Equal(new Color(255, 0, 0, 200), c);
        Assert.Equal(["##sv", "##hue"], Labels);
        Assert.True(_rects > 64);             // the square's cells, the bar's stripes and the marks

        _active = "##sv";
        (_px, _py) = (180, 130);              // the middle: saturation and value one half
        Assert.True(_ui.ColorPicker("drag", ref c, size: 160));
        Assert.Equal(UiColorMath.FromHsv(0, 0.5f, 0.5f, 200), c);
        Assert.False(_ui.ColorPicker("drag", ref c, size: 160));   // held still: no change

        (_px, _py) = (-400, 9000);            // past the bottom left: no saturation, no value
        Assert.True(_ui.ColorPicker("drag", ref c, size: 160));
        Assert.Equal(new Color(0, 0, 0, 200), c);

        _active = "##hue";
        (_px, _py) = (280, 90);               // a quarter down the bar: hue 0.25 (on black the colour stays black ...)
        Assert.False(_ui.ColorPicker("drag", ref c, size: 160));
        _active = "##sv";
        (_px, _py) = (260, 50);               // ... until the square brings saturation and value back: the hue is kept
        Assert.True(_ui.ColorPicker("drag", ref c, size: 160));
        Assert.Equal(UiColorMath.FromHsv(0.25f, 1, 1, 200), c);
    }

    [Fact]
    public void A_swatch_picks_its_colour_with_one_click_and_keeps_the_alpha()
    {
        var c = new Color(10, 20, 30, 77);
        Color[] swatches = [new(176, 32, 32), new(32, 96, 176, 5)];
        Assert.False(_ui.ColorPicker("sw", ref c, swatches, 160));
        Assert.Equal(["##sv", "##hue", "##swatch0", "##swatch1"], Labels);

        _click = "##swatch1";
        Assert.True(_ui.ColorPicker("sw", ref c, swatches, 160));
        Assert.Equal(new Color(32, 96, 176, 77), c);
        Assert.False(_ui.ColorPicker("sw", ref c, swatches, 160));  // already that colour
    }

    [Fact]
    public void Drawing_a_picker_every_frame_allocates_nothing()
    {
        var c = new Color(30, 60, 90);
        Color[] swatches = [new(176, 32, 32), new(32, 96, 176), new(212, 175, 55)];
        for (var i = 0; i < 3; i++) _ui.ColorPicker("frames", ref c, swatches, 160);   // the first frames make the picker's state
        _quiet = true;
        FakeUi.FakeUiTable.Table->Base.Base.Base.PushId = &PushIdQuiet;   // the fake table records pushed ids as strings
        var before = GC.GetAllocatedBytesForCurrentThread();
        for (var i = 0; i < 20; i++) _ui.ColorPicker("frames", ref c, swatches, 160);
        var allocated = GC.GetAllocatedBytesForCurrentThread() - before;
        _quiet = false;
        Assert.Equal(0, allocated);
    }

    [Fact]
    public void No_id_throws_and_an_older_kiln_ui_draws_a_note()
    {
        var c = new Color(1, 2, 3);
        Assert.Throws<ArgumentException>(() => _ui.ColorPicker("", ref c));
        ref var header = ref FakeUi.FakeUiTable.Table->Base.Base.Base.Header;   // a v2 table: no layout calls
        header.Size = (uint)sizeof(UiNative.Table2);
        header.Version = 2;
        UiNative.ResetForTests();
        FakeUi.FakeUiTable.Texts.Clear();
        Assert.False(_ui.HasLayout);
        Assert.False(_ui.ColorPicker("old", ref c));
        Assert.Equal(new Color(1, 2, 3), c);
        Assert.Empty(Labels);
    }
}
