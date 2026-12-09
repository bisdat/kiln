// SPDX-License-Identifier: MIT
// In-game Keys page clash highlight (PageKeys.cs, PageKeysModel.cs, KilnShell.cs, runtime/locales/*.json):
// inline "Shared with <mod>: <action>" (+N more) text, pulsing-orange ember treatment on clashing rows and key badges
// (respecting ReducedMotion), the Keys tab orange attention dot appearing/clearing as clashes arise and resolve, and
// localized formatting across shipped locales. No game: fake kiln.ui, theme and widgets tables.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using Kiln.FakeUi;
using Xunit;

#pragma warning disable KILNX033 // the redesign's experimental surface

namespace Kiln.KeysPageClashTests;

[Collection(UiSerial.Name)]
public sealed unsafe class KeysPageClashTests : IDisposable
{
    private const System.Reflection.BindingFlags Static =
        System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Static;

    private readonly record struct DrawnRect(uint Layer, float X0, float Y0, float X1, float Y1, Color Color, float Rounding, float Thickness);
    private readonly record struct DrawnText(uint Style, float X, float Y, string Text, UiToken ColorToken);

    private static readonly List<DrawnRect> Rects = [];
    private static readonly List<DrawnText> Texts = [];
    private static readonly Stack<UiToken?> PushedTextColor = new();
    private static bool _reducedMotion;

    private static readonly Color Ember = UiGameLook.Tokens[UiToken.Ember];
    private static readonly Color Keycap = UiGameLook.Tokens[UiToken.Keycap];

    private readonly IKilnBackend _previousBackend = Backend.Current;
    private readonly string _previousRoot = KilnPaths.Root;
    private readonly string _tempRoot = Path.Combine(Path.GetTempPath(), "kiln-keys-clash-" + Guid.NewGuid().ToString("N"));
    private readonly object? _savedBindings = typeof(KeyBindings).GetField("_saved", Static)!.GetValue(null);
    private readonly object? _loadedBindings = typeof(KeyBindings).GetField("_loaded", Static)!.GetValue(null);
    private readonly object? _loadedPath = typeof(KeyBindings).GetField("_loadedPath", Static)?.GetValue(null);
    private readonly Dictionary<KeyBinding, KeyChord> _existingKeys = KeyBindings.All.ToDictionary(b => b, b => b.Key);
    private readonly List<KeyBinding> _bindings = [];

    private readonly ThemeNative.Table* _themeTable;
    private readonly WidgetsNative.Table* _widgetsTable;

    public KeysPageClashTests()
    {
        Directory.CreateDirectory(Path.Combine(_tempRoot, "config"));
        KilnPaths.Root = _tempRoot;
        KilnPaths.Config = null!;
        ForgetSaved();

        FakeUiTable.Install();
        FakeUiTable.Table->Base.GetCursor = &BodyCursor;
        FakeUiTable.Table->Base.DrawRectIn = &DrawRectIn;

        _themeTable = (ThemeNative.Table*)NativeMemory.AllocZeroed((nuint)sizeof(ThemeNative.Table));
        _themeTable->Header = new ServiceHeader { Size = (uint)sizeof(ThemeNative.Table), Version = 1 };
        _themeTable->GetTokens = &GetTokens;
        _themeTable->PushTokens = &PushTokens;
        _themeTable->PushLook = &PushLook;
        _themeTable->Pop = &Pop;
        _themeTable->SetPlayer = &SetPlayer;
        _themeTable->GetScale = &GetScale;
        _themeTable->Text = &DrawStyledText;
        _themeTable->TextSize = &TextSize;
        _themeTable->GetArt = &GetArt;
        _themeTable->GetArtPath = &GetArtPath;
        _themeTable->DrawNineSlice = &DrawNineSlice;
        _themeTable->Preload = &Preload;
        _themeTable->PlaySound = &PlaySound;
        _themeTable->GetStatus = &GetThemeStatus;
        _themeTable->GetPadGlyph = &GetPadGlyph;
        FakeUiTable.Other[ThemeNative.Service] = (nint)_themeTable;

        _widgetsTable = (WidgetsNative.Table*)NativeMemory.AllocZeroed((nuint)sizeof(WidgetsNative.Table));
        _widgetsTable->Header = new ServiceHeader { Size = (uint)sizeof(WidgetsNative.Table), Version = 1 };
        _widgetsTable->Place = &WidgetPlace;
        _widgetsTable->GetState = &GetWidgetState;
        _widgetsTable->GetInput = &GetWidgetInput;
        _widgetsTable->SetGlyphs = &SetGlyphs;
        _widgetsTable->Button = &WidgetButton;
        _widgetsTable->Toggle = &WidgetToggle;
        _widgetsTable->Check = &WidgetCheck;
        _widgetsTable->Slider = &WidgetSlider;
        _widgetsTable->Dropdown = &WidgetDropdown;
        _widgetsTable->TextField = &WidgetTextField;
        _widgetsTable->Search = &WidgetSearch;
        _widgetsTable->Tabs = &WidgetTabs;
        _widgetsTable->Divider = &WidgetDivider;
        _widgetsTable->ValueRow = &WidgetValueRow;
        _widgetsTable->Badge = &WidgetBadge;
        _widgetsTable->Hint = &WidgetHint;
        _widgetsTable->InfoTip = &WidgetInfoTip;
        _widgetsTable->FocusRing = &WidgetFocusRing;
        _widgetsTable->PanelBegin = &PanelBegin;
        _widgetsTable->PanelEnd = &PanelEnd;
        _widgetsTable->ListBegin = &WidgetListBegin;
        _widgetsTable->ListEnd = &WidgetListEnd;
        _widgetsTable->ListRow = &WidgetListRow;
        _widgetsTable->CardFn = &WidgetCard;
        _widgetsTable->ItemSlot = &WidgetItemSlot;
        _widgetsTable->Meter = &WidgetMeter;
        _widgetsTable->HintBar = &WidgetHintBar;
        FakeUiTable.Other[WidgetsNative.Service] = (nint)_widgetsTable;

        Backend.Current = new FakeUiTable.Backend();
        UiNative.ResetForTests();
        ThemeNative.ResetForTests();
        WidgetsNative.ResetForTests();
        KilnText.ResetForTests();
        KilnShell.ResetForTests();

        Rects.Clear();
        Texts.Clear();
        PushedTextColor.Clear();
        _reducedMotion = false;
    }

    public void Dispose()
    {
        foreach (var b in _bindings) b.Dispose();
        foreach (var (b, key) in _existingKeys) b.Key = key;
        RestoreSaved();
        if (KilnShell.Provided(ShellSection.Keys) is PageKeys k)
        {
            k.SearchForTests("");
            k.RefreshForTests();
        }
        KilnShell.ResetForTests();
        KilnText.ResetForTests();
        KilnPaths.Root = _previousRoot;
        KilnPaths.Config = null!;
        Backend.Current = _previousBackend;
        UiNative.ResetForTests();
        ThemeNative.ResetForTests();
        WidgetsNative.ResetForTests();
        FakeUiTable.Free();
        NativeMemory.Free(_themeTable);
        NativeMemory.Free(_widgetsTable);
        Rects.Clear();
        Texts.Clear();
        PushedTextColor.Clear();
        _reducedMotion = false;
        try { Directory.Delete(_tempRoot, true); }
        catch (IOException) { }
    }

    private void RestoreSaved()
    {
        typeof(KeyBindings).GetField("_loaded", Static)!.SetValue(null, _loadedBindings);
        typeof(KeyBindings).GetField("_saved", Static)!.SetValue(null, _savedBindings);
        typeof(KeyBindings).GetField("_loadedPath", Static)?.SetValue(null, _loadedPath);
    }

    private static void ForgetSaved()
    {
        typeof(KeyBindings).GetField("_loaded", Static)!.SetValue(null, false);
        typeof(KeyBindings).GetField("_saved", Static)!.SetValue(null, new Dictionary<string, string>(StringComparer.Ordinal));
    }

    private KeyBinding Register(string id, string key, string description, string category)
    {
        var b = KeyBindings.Register(id, key, null, description, category);
        _bindings.Add(b);
        return b;
    }

    private static string Str(NativeStr s) => s.Len == 0 || s.Ptr == null ? "" : Encoding.UTF8.GetString(s.Ptr, (int)s.Len);

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void BodyCursor(UiNative.Cursor* c)
    {
        var size = c->Size;
        *c = default;
        c->Size = size;
        c->WindowX = 356;
        c->WindowY = 154;
        c->WindowWidth = 921;
        c->WindowHeight = 804;
        c->AvailWidth = 921;
        c->AvailHeight = 804;
        c->FontSize = 16;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void DrawRectIn(uint layer, float x0, float y0, float x1, float y1, uint c, float r, float t)
    {
        lock (Rects) Rects.Add(new DrawnRect(layer, x0, y0, x1, y1, Color.FromRgba(c), r, t));
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int GetTokens(ThemeNative.Tokens* t)
    {
        var d = UiGameLook.Defaults();
        if (_reducedMotion) d.Flags |= 1;
        *t = d;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int PushTokens(ThemeNative.Override* o)
    {
        UiToken? ink = null;
        if (o->TypeMask != 0)
        {
            var tt = (ThemeNative.TypeToken*)o->Type;
            for (var i = 0; i < ThemeNative.TypeStyles; i++)
            {
                if ((o->TypeMask & (1u << i)) != 0)
                {
                    ink = (UiToken)tt[i].Color;
                    break;
                }
            }
        }
        PushedTextColor.Push(ink);
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte PushLook(uint flags)
    {
        PushedTextColor.Push(null);
        return 1;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void Pop()
    {
        if (PushedTextColor.Count > 0) PushedTextColor.Pop();
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int GetScale(ThemeNative.Scale* s)
    {
        *s = new ThemeNative.Scale
        {
            Size = s->Size, Source = 1, Value = 1, PixelsPerUnit = 1, GameScale = 1, PlayerScale = 1,
            TextScale = 1, CanvasWidth = 1920, CanvasHeight = 1080, UiFrame = 1,
        };
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int DrawStyledText(uint style, float x, float y, NativeStr text, float size, uint flags, uint layer)
    {
        var ink = PushedTextColor.Count > 0 && PushedTextColor.Peek() is { } ov
            ? ov
            : UiGameLook.Tokens.TypeOf((GameTextStyle)style).Color;
        lock (Texts) Texts.Add(new DrawnText(style, x, y, Str(text), ink));
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void TextSize(uint style, NativeStr text, float size, float* w, float* h)
    {
        var s = size > 0 ? size : UiGameLook.Tokens.TypeOf((GameTextStyle)style).Size;
        if (s <= 0) s = 18;
        *w = text.Len * s * 0.45f;
        *h = s * 1.2f;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int GetArt(uint id, ThemeNative.Art* a)
    {
        a->State = 0;  // missing -> flat fallback DrawRect runs cleanly
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int GetArtPath(NativeStr path, ThemeNative.Art* a)
    {
        a->State = 0;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SetPlayer(ThemeNative.Player* p) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int DrawNineSlice(ulong image, ThemeNative.NineSlice* n) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void Preload() { }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int PlaySound(uint s) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int GetThemeStatus(ThemeNative.Status* s) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int GetPadGlyph(uint family, uint button, ThemeNative.Art* a)
    {
        a->State = 0;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void WidgetPlace(float x0, float y0, float x1, float y1) { }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int GetWidgetState(WidgetsNative.State* s)
    {
        *s = new WidgetsNative.State { Size = s->Size };
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int GetWidgetInput(WidgetsNative.Input* i)
    {
        *i = new WidgetsNative.Input { Size = i->Size };
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SetGlyphs(uint family) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint WidgetButton(NativeStr id, NativeStr label, uint kind, float width, uint flags, NativeStr error) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint WidgetToggle(NativeStr id, NativeStr label, byte* v, uint flags, NativeStr error) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint WidgetCheck(NativeStr id, NativeStr label, byte* v, uint flags, NativeStr error) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint WidgetSlider(NativeStr id, NativeStr label, float* v, float min, float max, float step, NativeStr fmt, uint flags, NativeStr error) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint WidgetDropdown(NativeStr id, NativeStr label, int* idx, NativeStr* items, uint count, uint flags, NativeStr error) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint WidgetTextField(NativeStr id, NativeStr label, byte* buf, nuint cap, NativeStr ph, uint flags, NativeStr error) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint WidgetSearch(NativeStr id, byte* buf, nuint cap, NativeStr placeholder, uint flags, NativeStr error) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint WidgetTabs(NativeStr id, NativeStr* labels, uint count, int* sel, uint flags, NativeStr error) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void WidgetDivider(NativeStr label, NativeStr error) { }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint WidgetValueRow(NativeStr label, NativeStr val, uint tone) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint WidgetBadge(NativeStr label, uint tone, uint flags) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint WidgetHint(uint action, NativeStr label) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint WidgetInfoTip(NativeStr text, uint flags, NativeStr error) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void WidgetFocusRing(float x0, float y0, float x1, float y1) { }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte PanelBegin(NativeStr id, uint style, float w, float h) => 1;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void PanelEnd() { }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte WidgetListBegin(NativeStr id, uint style, float h, WidgetsNative.ListState* state) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void WidgetListEnd(WidgetsNative.ListState* state) { }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint WidgetListRow(NativeStr id, WidgetsNative.Row* row, uint flags) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint WidgetCard(NativeStr id, WidgetsNative.Card* card, uint flags) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint WidgetItemSlot(NativeStr id, ulong img, uint rarity, uint flags, NativeStr corner) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint WidgetMeter(NativeStr label, float frac, NativeStr val, uint flags, NativeStr error) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int WidgetHintBar(WidgetsNative.Hint* hints, uint count) => 0;

    private static (List<DrawnRect> Rects, List<DrawnText> Texts) DrawPage(PageKeys page, double nowMs, bool reducedMotion = false)
    {
        _reducedMotion = reducedMotion;
        Rects.Clear();
        Texts.Clear();
        var ui = new UiDraw();
        ui.Frame.Width = 1920;
        ui.Frame.Height = 1080;
        ui.Frame.DpiScale = 1;
        ui.Frame.Number++;
        var nav = new ShellNav();
        nav.Open(ShellSection.Keys);
        var ctx = new ShellPageContext(nav)
        {
            Content = new PageRect(356, 154, 1492, 804),
            Scale = 1,
            NowMs = nowMs,
        };
        ctx.BeginFrame(nav.TakeEntry());
        page.Draw(ui, ctx);
        return ([.. Rects], [.. Texts]);
    }

    private static List<DrawnRect> DrawRail(ShellSection sec, double nowMs, bool reducedMotion = false)
    {
        _reducedMotion = reducedMotion;
        Rects.Clear();
        Texts.Clear();
        var ui = new UiDraw();
        ui.Frame.Width = 1920;
        ui.Frame.Height = 1080;
        ui.Frame.DpiScale = 1;
        ui.Frame.Number++;
        KilnShell.RailRowForTests(ui, sec, 72, 234, 254, 66, 1, nowMs);
        return [.. Rects];
    }

    private static bool IsEmberRgb(Color c) => c.R == Ember.R && c.G == Ember.G && c.B == Ember.B;

    private static bool IsEmberTintedKeycap(DrawnRect r) =>
        r.Rounding > 0 && MathF.Abs((r.Y1 - r.Y0) - 21f) < 0.05f &&
        r.Color.A == Keycap.A && r.Color.R > Keycap.R && r.Color.G < Keycap.G && r.Color.B < Keycap.B && r.Color.B >= Ember.B;

    private static string RepoRoot([CallerFilePath] string source = "")
    {
        var d = Path.GetDirectoryName(source);
        while (d is not null && !File.Exists(Path.Combine(d, "VERSION"))) d = Path.GetDirectoryName(d);
        return d ?? throw new InvalidOperationException("no repository above " + source);
    }

    [Fact]
    public void Single_clash_names_mod_and_action_inline_in_model_and_drawn_row()
    {
        var f6 = KeyChord.Parse("F6");
        var j = KeyChord.Parse("J");
        var groups = KeysModel.Build(
        [
            ("altars.ledger", "Open altar ledger", "Flame Altars", f6, f6, true),
            ("hearth.ledger", "Open settlement ledger", "Hearth & Home", f6, f6, true),
            ("hands.pause", "Pause workshop", "Busy Hands", j, j, true),
        ], KeyChord.Parse("Insert"), "Kiln", "Open Kiln menu");
        var clashes = KeysModel.Clashes(groups);
        var altars = groups.Single(g => g.Name == "Flame Altars").Actions.Single();
        var hearth = groups.Single(g => g.Name == "Hearth & Home").Actions.Single();
        var hands = groups.Single(g => g.Name == "Busy Hands").Actions.Single();

        Assert.Equal("Shared with Hearth & Home: Open settlement ledger", KeysModel.SharedLine(KeysModel.SharedWith(altars, clashes)));
        Assert.Equal("Shared with Flame Altars: Open altar ledger", KeysModel.SharedLine(KeysModel.SharedWith(hearth, clashes)));
        Assert.Equal("", KeysModel.SharedLine(KeysModel.SharedWith(hands, clashes)));

        // Drawn row on the real PageKeys
        Register("altars.ledger." + Guid.NewGuid().ToString("N"), "F6", "Open altar ledger", "Flame Altars");
        Register("hearth.ledger." + Guid.NewGuid().ToString("N"), "F6", "Open settlement ledger", "Hearth & Home");
        Register("hands.pause." + Guid.NewGuid().ToString("N"), "J", "Pause workshop", "Busy Hands");

        var page = new PageKeys();
        var (_, texts) = DrawPage(page, nowMs: 700);

        Assert.Contains(texts, t => t.Text == "Shared with Hearth & Home: Open settlement ledger" && t.ColorToken == UiToken.Ember);
        Assert.Contains(texts, t => t.Text == "Shared with Flame Altars: Open altar ledger" && t.ColorToken == UiToken.Ember);
        Assert.DoesNotContain(texts, t => t.X < 1280 && t.Text.Contains("Shared binding", StringComparison.Ordinal));
    }

    [Fact]
    public void Multi_clash_formats_first_other_action_and_remaining_count()
    {
        var f6 = KeyChord.Parse("F6");
        var groups = KeysModel.Build(
        [
            ("busy.orders", "Open workshop orders", "Busy Hands", f6, f6, true),
            ("altars.ledger", "Open altar ledger", "Flame Altars", f6, f6, true),
            ("hearth.ledger", "Open settlement ledger", "Hearth & Home", f6, f6, true),
            ("craft.open", "Open crafting book", "Craft Bench", f6, f6, true),
        ], KeyChord.Parse("Insert"), "Kiln", "Open Kiln menu");
        var clashes = KeysModel.Clashes(groups);

        var busy = groups.Single(g => g.Name == "Busy Hands").Actions.Single();
        Assert.Equal("Shared with Craft Bench: Open crafting book (+2 more)", KeysModel.SharedLine(KeysModel.SharedWith(busy, clashes)));

        // Three-way clash (+1 more) on real PageKeys.Draw
        Register("busy.orders." + Guid.NewGuid().ToString("N"), "F6", "Open workshop orders", "Busy Hands");
        Register("altars.ledger." + Guid.NewGuid().ToString("N"), "F6", "Open altar ledger", "Flame Altars");
        Register("hearth.ledger." + Guid.NewGuid().ToString("N"), "F6", "Open settlement ledger", "Hearth & Home");

        var page = new PageKeys();
        var (_, texts) = DrawPage(page, nowMs: 350);

        Assert.Contains(texts, t => t.Text == "Shared with Flame Altars: Open altar ledger (+1 more)" && t.ColorToken == UiToken.Ember);
        Assert.Contains(texts, t => t.Text == "Shared with Busy Hands: Open workshop orders (+1 more)" && t.ColorToken == UiToken.Ember);
    }

    [Fact]
    public void Disabled_and_unbound_bindings_do_not_clash_or_show_attention()
    {
        var a = Register("test.disabled.a." + Guid.NewGuid().ToString("N"), "F6", "Active action", "Alpha Mod");
        var b = Register("test.disabled.b." + Guid.NewGuid().ToString("N"), "F6", "Disabled action", "Beta Mod");
        b.Enabled = false;
        Register("test.none.c." + Guid.NewGuid().ToString("N"), "None", "Unbound action A", "Alpha Mod");
        Register("test.none.d." + Guid.NewGuid().ToString("N"), "None", "Unbound action B", "Beta Mod");

        var page = new PageKeys();
        Assert.False(page.AttentionDot);
        var (rects, texts) = DrawPage(page, nowMs: 700);
        Assert.DoesNotContain(texts, t => t.Text.Contains("Shared with", StringComparison.Ordinal));
        Assert.DoesNotContain(rects, r => IsEmberRgb(r.Color));
        Assert.True(a.Enabled);
    }

    [Fact]
    public void Clashing_rows_and_key_badges_pulse_warm_ember_and_respect_reduced_motion()
    {
        Assert.Equal(0f, PageKeys.EmberPulse(0, reducedMotion: false), 3);
        Assert.Equal(1f, PageKeys.EmberPulse(PageKeys.PulsePeriodMs / 2, reducedMotion: false), 3);
        Assert.Equal(0f, PageKeys.EmberPulse(PageKeys.PulsePeriodMs, reducedMotion: false), 3);
        Assert.Equal(0.75f, PageKeys.EmberPulse(0, reducedMotion: true), 3);
        Assert.Equal(0.75f, PageKeys.EmberPulse(700, reducedMotion: true), 3);

        Register("altars.ledger." + Guid.NewGuid().ToString("N"), "F6", "Open altar ledger", "Flame Altars");
        Register("hearth.ledger." + Guid.NewGuid().ToString("N"), "F6", "Open settlement ledger", "Hearth & Home");
        Register("hands.pause." + Guid.NewGuid().ToString("N"), "J", "Pause workshop", "Busy Hands");

        var page = new PageKeys();
        var (troughRects, _) = DrawPage(page, nowMs: 0, reducedMotion: false);
        var (peakRects, _) = DrawPage(page, nowMs: 700, reducedMotion: false);

        // Two clashing rows -> 2 left ember bars (width 3), 2 clashing keyboard cell borders (thickness >= 1.5), and keycaps
        var troughBars = troughRects.Where(r => IsEmberRgb(r.Color) && MathF.Abs((r.X1 - r.X0) - 3f) < 0.05f && r.Thickness == 0).ToArray();
        var peakBars = peakRects.Where(r => IsEmberRgb(r.Color) && MathF.Abs((r.X1 - r.X0) - 3f) < 0.05f && r.Thickness == 0).ToArray();
        Assert.Equal(2, troughBars.Length);
        Assert.Equal(2, peakBars.Length);
        Assert.True(peakBars[0].Color.A > troughBars[0].Color.A);

        var troughCellBorders = troughRects.Where(r => IsEmberRgb(r.Color) && r.Thickness >= 1.4f).ToArray();
        var peakCellBorders = peakRects.Where(r => IsEmberRgb(r.Color) && r.Thickness >= 1.4f).ToArray();
        Assert.Equal(2, troughCellBorders.Length);
        Assert.Equal(2, peakCellBorders.Length);
        Assert.True(peakCellBorders[0].Color.A > troughCellBorders[0].Color.A);

        // Clashing keycaps (plus inspector keycaps) mix toward Ember more strongly at peak than trough; non-clashing J keeps standard Keycap
        var troughEmberCaps = troughRects.Where(IsEmberTintedKeycap).ToArray();
        var peakEmberCaps = peakRects.Where(IsEmberTintedKeycap).ToArray();
        Assert.Equal(4, troughEmberCaps.Length);
        Assert.Equal(4, peakEmberCaps.Length);
        Assert.True(peakEmberCaps[0].Color.R > troughEmberCaps[0].Color.R);
        Assert.True(peakEmberCaps[0].Color.B < troughEmberCaps[0].Color.B);

        // Non-clashing J key and Kiln's Insert menu key still draw standard Keycap color (no ember mixing)
        Assert.Contains(peakRects, r => r.Rounding > 0 && r.Color == Keycap);

        // Reduced motion: ember treatment stays clearly visible, and frame times produce identical colors
        var (rmA, _) = DrawPage(page, nowMs: 0, reducedMotion: true);
        var (rmB, _) = DrawPage(page, nowMs: 700, reducedMotion: true);
        Assert.Equal(rmA.Where(r => IsEmberRgb(r.Color) || IsEmberTintedKeycap(r)).ToArray(),
            rmB.Where(r => IsEmberRgb(r.Color) || IsEmberTintedKeycap(r)).ToArray());
    }

    [Fact]
    public void Controller_clash_pulses_controller_cell_and_badge()
    {
        Register("altars.pin." + Guid.NewGuid().ToString("N"), "Pad:X", "Pin nearest altar", "Flame Altars");
        Register("hearth.pin." + Guid.NewGuid().ToString("N"), "Pad:X", "Mark hearth", "Hearth & Home");
        Register("busy.combo." + Guid.NewGuid().ToString("N"), "Pad:LB+A", "Quick order", "Busy Hands");
        Register("craft.combo." + Guid.NewGuid().ToString("N"), "Pad:LB+A", "Quick craft", "Craft Bench");

        var page = new PageKeys();
        var (troughRects, troughTexts) = DrawPage(page, nowMs: 0, reducedMotion: false);
        var (peakRects, _) = DrawPage(page, nowMs: 700, reducedMotion: false);

        Assert.Contains(troughTexts, t => t.Text == "Shared with Hearth & Home: Mark hearth" && t.ColorToken == UiToken.Ember);
        Assert.Contains(troughTexts, t => t.Text == "Shared with Craft Bench: Quick craft" && t.ColorToken == UiToken.Ember);
        Assert.Contains(troughTexts, t => t.Text == "LB + A" && t.ColorToken == UiToken.Ember);
        // Each clashing Pad:X cell has a rounded ember halo behind the glyph, and all 4 clashing controller cells have ember borders
        var troughHalos = troughRects.Where(r => IsEmberRgb(r.Color) && r.Rounding > 10f && r.Thickness == 0).ToArray();
        var peakHalos = peakRects.Where(r => IsEmberRgb(r.Color) && r.Rounding > 10f && r.Thickness == 0).ToArray();
        Assert.Equal(2, troughHalos.Length);
        Assert.Equal(2, peakHalos.Length);
        Assert.True(peakHalos[0].Color.A > troughHalos[0].Color.A);
        Assert.Equal(4, peakRects.Count(r => IsEmberRgb(r.Color) && r.Thickness >= 1.4f));
    }

    [Fact]
    public void Keys_tab_shows_orange_attention_dot_on_clash_and_clears_when_resolved()
    {
        var keysPage = Assert.IsType<PageKeys>(KilnShell.PageFor(ShellSection.Keys));
        Assert.False(keysPage.AttentionDot);
        Assert.DoesNotContain(DrawRail(ShellSection.Keys, nowMs: 700), r => IsEmberRgb(r.Color));

        var a = Register("rail.clash.a." + Guid.NewGuid().ToString("N"), "F6", "Open altar ledger", "Flame Altars");
        var b = Register("rail.clash.b." + Guid.NewGuid().ToString("N"), "F6", "Open settlement ledger", "Hearth & Home");

        // Even while the shell is on another section (Mods) and a search on Keys hides one group, the Keys tab shows the dot
        KilnShell.Nav.Open(ShellSection.Mods);
        keysPage.SearchForTests("no match");
        Assert.True(keysPage.AttentionDot);

        var troughDot = DrawRail(ShellSection.Keys, nowMs: 0).Where(r => IsEmberRgb(r.Color) && r.Rounding > 0).ToArray();
        var peakDot = DrawRail(ShellSection.Keys, nowMs: 700).Where(r => IsEmberRgb(r.Color) && r.Rounding > 0).ToArray();
        Assert.Equal(2, troughDot.Length);  // outer glow + inner circle dot
        Assert.Equal(2, peakDot.Length);
        Assert.True(peakDot[1].Color.A > troughDot[1].Color.A);

        // Other tabs have no attention dot
        Assert.DoesNotContain(DrawRail(ShellSection.Mods, nowMs: 700), r => IsEmberRgb(r.Color));
        Assert.DoesNotContain(DrawRail(ShellSection.Settings, nowMs: 700), r => IsEmberRgb(r.Color));

        // Rebinding one binding to a free key clears the dot immediately
        Assert.True(KeyBindings.Rebind(b.Id, "F8"));
        Assert.False(keysPage.AttentionDot);
        Assert.DoesNotContain(DrawRail(ShellSection.Keys, nowMs: 700), r => IsEmberRgb(r.Color));

        // Clashing with Kiln's own MenuKey also raises the attention dot and clearing it removes it
        Assert.True(KeyBindings.Rebind(a.Id, KeyBindings.MenuKey));
        Assert.True(keysPage.AttentionDot);
        Assert.Contains(DrawRail(ShellSection.Keys, nowMs: 700), r => IsEmberRgb(r.Color) && r.Rounding > 0);

        Assert.True(KeyBindings.Rebind(a.Id, KeyChord.None));
        Assert.False(keysPage.AttentionDot);
        Assert.DoesNotContain(DrawRail(ShellSection.Keys, nowMs: 700), r => IsEmberRgb(r.Color));
    }

    [Theory]
    [InlineData("en", "Shared with Hearth & Home: Open ledger", "Shared with Hearth & Home: Open ledger (+2 more)")]
    [InlineData("de", "Geteilt mit Hearth & Home: Open ledger", "Geteilt mit Hearth & Home: Open ledger (+2 weitere)")]
    [InlineData("es", "Compartida con Hearth & Home: Open ledger", "Compartida con Hearth & Home: Open ledger (+2 más)")]
    [InlineData("fr", "Partagée avec Hearth & Home : Open ledger", "Partagée avec Hearth & Home : Open ledger (+2 de plus)")]
    [InlineData("it", "Condivisa con Hearth & Home: Open ledger", "Condivisa con Hearth & Home: Open ledger (+altre 2)")]
    [InlineData("ja", "Hearth & Home と共有: Open ledger", "Hearth & Home と共有: Open ledger（+2 件）")]
    [InlineData("ko", "함께 사용 중: Hearth & Home: Open ledger", "함께 사용 중: Hearth & Home: Open ledger (+2개 더)")]
    [InlineData("pl", "Wspólne z Hearth & Home: Open ledger", "Wspólne z Hearth & Home: Open ledger (+jeszcze 2)")]
    [InlineData("pt-BR", "Compartilhado com Hearth & Home: Open ledger", "Compartilhado com Hearth & Home: Open ledger (+2 mais)")]
    [InlineData("ru", "Совпадает с Hearth & Home: Open ledger", "Совпадает с Hearth & Home: Open ledger (+ещё 2)")]
    [InlineData("zh-CN", "与 Hearth & Home 共用：Open ledger", "与 Hearth & Home 共用：Open ledger（+2 个）")]
    public void Shared_line_formats_across_shipped_locales(string language, string expectedSingle, string expectedMulti)
    {
        KilnText.Directory = Path.Combine(RepoRoot(), "runtime", "locales");
        KilnText.Configure(language);
        var f6 = KeyChord.Parse("F6");
        var first = new KeyAction("h.1", "Open ledger", "Hearth & Home", f6, f6, false, true);
        var second = new KeyAction("b.1", "Second", "Busy Hands", f6, f6, false, true);
        var third = new KeyAction("c.1", "Third", "Craft Bench", f6, f6, false, true);

        Assert.Equal(expectedSingle, KeysModel.SharedLine([first]));
        Assert.Equal(expectedMulti, KeysModel.SharedLine([first, second, third]));
    }
}
