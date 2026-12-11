// SPDX-License-Identifier: MIT
// Offline TestKit fake of kiln.ui.playerbars (Ui.PlayerBars, since 0.2.0-dev.32.37).
using System.Numerics;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Kiln.TestKit;

internal sealed class UiPlayerBarsFakeState
{
    public readonly object Gate = new();
    public readonly PlayerBarsNative.NativeSnapshot[] Rows = new PlayerBarsNative.NativeSnapshot[PlayerBarsNative.Bars];
    public readonly List<(ulong Owner, float Spacing)>[] Overrides = [[], [], [], []];
    public ulong Frame;
    public int CuesQueued;
    public int CuesPlayed;
    public (int Amount, uint Rgba) OwnShield;
    public readonly Dictionary<uint, (int Amount, uint Rgba)> Shields = new();
}

internal sealed unsafe class UiPlayerBarsFake : IKitFake
{
    public string Service => PlayerBarsNative.Service;
    private static PlayerBarsNative.Table* _table;

    public void Register()
    {
        if (_table == null)
        {
            _table = (PlayerBarsNative.Table*)NativeMemory.AllocZeroed((nuint)sizeof(PlayerBarsNative.Table));
            _table->Header = new() { Size = (uint)sizeof(PlayerBarsNative.Table), Version = 1 };
            _table->Prepare = &Prepare;
            _table->Copy = &Copy;
            _table->SetTickSpacing = &SetTick;
            _table->ClearTickSpacing = &ClearTick;
            _table->GetTickSpacing = &GetTick;
            _table->FocusFullCue = &Cue;
            _table->SetOwnShield = &SetOwnShield;
            _table->SetShield = &SetShield;
            _table->ClearShields = &ClearShields;
        }
        KitBackend.Instance.RegisterTable(Service, (nint)_table);
        FakeTables.Features([Ui.PlayerBars.Capability, Ui.PlayerBars.CueCapability]);
    }

    public void Start(KilnHarness h) { }
    public void BeforeStep(KilnHarness h, ulong step) { }
    public void End(KilnHarness h) { }

    public void AddCoverage(List<CoverageRow> rows) => rows.Add(new(
        "Player HUD bars (since 0.2.0-dev.32.37)",
        CoverageKind.RecordingFake,
        [Service, Ui.PlayerBars.Capability, Ui.PlayerBars.CueCapability],
        "Scripted UI frames publish the four bars' canvas/screen rectangles, value/max and visibility (a bar left out of a " +
        "frame keeps its last rectangle, not visible); per-mod tick spacing (most recent wins, cleared on unload) is " +
        "reported as drawn spacing (none when finer than max / 512); focus-full cues are counted when the next frame draws. Not modelled: the game's " +
        "widget, its tick drawing or the HUD event list."));

    private static bool TryState(out KilnHarness harness, out UiPlayerBarsFakeState state)
    {
        if (FakeTables.Active(PlayerBarsNative.Service) is { } h)
        {
            harness = h;
            state = KitFakes.State<UiPlayerBarsFakeState>(h);
            return true;
        }
        harness = null!;
        state = null!;
        return false;
    }

    // As the core draws a mod's spacing (ui_playerbars_core.h fraction_for): none without a max, and none when the bar
    // would get more than KILN_UI_PLAYERBARS_MAX_TICKS (512) ticks.
    internal const int MaxTicks = 512;

    internal static float Drawn(float spacing, int max) =>
        spacing > 0 && max > 0 && spacing / max >= 1f / MaxTicks ? spacing : 0f;

    internal static void PruneLocked(KilnHarness h, UiPlayerBarsFakeState st)
    {
        foreach (var list in st.Overrides) list.RemoveAll(e => e.Owner != 0 && h.EnemyBarsOwnerRevoked(e.Owner));
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Prepare(PlayerBarsNative.NativeStatus* status)
    {
        if (status == null || status->Size < (uint)sizeof(PlayerBarsNative.NativeStatus)) return FakeTables.InvalidArgument;
        if (!TryState(out var h, out var st) || FakeTables.Off(Ui.PlayerBars.Capability))
        {
            *status = new() { Size = (uint)sizeof(PlayerBarsNative.NativeStatus) };
            EnemyBarsNative.WriteUtf8("ui.player_bars is off", new Span<byte>(status->Reason, PlayerBarsNative.ReasonMax));
            return FakeTables.Unavailable;
        }
        lock (st.Gate)
        {
            PruneLocked(h, st);
            *status = new()
            {
                Size = (uint)sizeof(PlayerBarsNative.NativeStatus),
                Ready = 1,
                CueReady = FakeTables.Off(Ui.PlayerBars.CueCapability) ? 0u : 1u,
                Shields = PlayerBarsNative.ShieldOwn | PlayerBarsNative.ShieldOverhead,
                Overrides = (uint)st.Overrides.Count(l => l.Count > 0),
                Frame = st.Frame,
            };
        }
        return FakeTables.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Copy(PlayerBarsNative.NativeSnapshot* outRows, uint capacity, uint* count, ulong* frame)
    {
        if (count == null || (capacity > 0 && outRows == null)) return FakeTables.InvalidArgument;
        *count = 0;
        if (!TryState(out _, out var st)) return FakeTables.Unavailable;
        lock (st.Gate)
        {
            var n = Math.Min(capacity, (uint)PlayerBarsNative.Bars);
            for (var i = 0; i < n; i++)
            {
                var r = st.Rows[i];
                r.Size = (uint)sizeof(PlayerBarsNative.NativeSnapshot);
                r.Bar = (uint)i;
                outRows[i] = r;
            }
            *count = n;
            if (frame != null) *frame = st.Frame;
        }
        return FakeTables.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SetTick(ulong owner, uint bar, float spacing)
    {
        if (bar >= PlayerBarsNative.Bars || !float.IsFinite(spacing) || spacing < 0) return FakeTables.InvalidArgument;
        if (!TryState(out var h, out var st) || FakeTables.Off(Ui.PlayerBars.Capability)) return FakeTables.Unavailable;
        if (owner != 0 && h.EnemyBarsOwnerRevoked(owner)) return FakeTables.Revoked;
        lock (st.Gate)
        {
            st.Overrides[bar].RemoveAll(e => e.Owner == owner);
            st.Overrides[bar].Add((owner, spacing));
        }
        return FakeTables.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int ClearTick(ulong owner, uint bar)
    {
        if (bar >= PlayerBarsNative.Bars) return FakeTables.InvalidArgument;
        if (!TryState(out var h, out var st)) return FakeTables.Ok;
        if (owner != 0 && h.EnemyBarsOwnerRevoked(owner)) return FakeTables.Revoked;
        lock (st.Gate) st.Overrides[bar].RemoveAll(e => e.Owner == owner);
        return FakeTables.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int GetTick(uint bar, float* spacing, uint* set)
    {
        if (bar >= PlayerBarsNative.Bars || spacing == null || set == null) return FakeTables.InvalidArgument;
        *spacing = 0;
        *set = 0;
        if (!TryState(out var h, out var st)) return FakeTables.Ok;
        lock (st.Gate)
        {
            PruneLocked(h, st);
            if (st.Overrides[bar].Count > 0)
            {
                *spacing = st.Overrides[bar][^1].Spacing;
                *set = 1;
            }
        }
        return FakeTables.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SetOwnShield(int amount, uint rgba)
    {
        if (!TryState(out _, out var st)) return FakeTables.Unavailable;
        lock (st.Gate) st.OwnShield = amount > 0 ? (amount, rgba) : (0, 0);
        return FakeTables.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SetShield(uint entity, int amount, uint rgba)
    {
        if (entity == 0) return FakeTables.InvalidArgument;
        if (!TryState(out _, out var st)) return FakeTables.Unavailable;
        lock (st.Gate)
        {
            if (amount <= 0) st.Shields.Remove(entity);
            else st.Shields[entity] = (amount, rgba);
        }
        return FakeTables.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int ClearShields()
    {
        if (!TryState(out _, out var st)) return FakeTables.Ok;
        lock (st.Gate)
        {
            st.Shields.Clear();
            st.OwnShield = (0, 0);
        }
        return FakeTables.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Cue(ulong owner)
    {
        if (!TryState(out var h, out var st) || FakeTables.Off(Ui.PlayerBars.CueCapability)) return FakeTables.Unavailable;
        if (owner != 0 && h.EnemyBarsOwnerRevoked(owner)) return FakeTables.Revoked;
        lock (st.Gate) st.CuesQueued = 1;
        return FakeTables.Ok;
    }
}

/// <summary>One bar the scripted HUD draws in <see cref="HarnessUiPlayerBars.Frame"/>. Since 0.2.0-dev.32.37.</summary>
public sealed record FakePlayerBar
{
    /// <summary>Which bar.</summary>
    public PlayerBar Bar { get; init; }

    /// <summary>The bar's top-left corner in canvas units.</summary>
    public Vector2 CanvasPosition { get; init; }

    /// <summary>The bar's size in canvas units.</summary>
    public Vector2 CanvasSize { get; init; } = new(260, 6);

    /// <summary>Window pixels per canvas unit (the frame's scale); the viewport origin is (0, 0).</summary>
    public float PixelsPerUnit { get; init; } = 1f;

    /// <summary>The value drawn.</summary>
    public int Value { get; init; }

    /// <summary>The max drawn.</summary>
    public int Max { get; init; } = 100;

    /// <summary>The game's own tick spacing in value units (the mana bar's spell cost; 0 = none).</summary>
    public float GameTickSpacing { get; init; }
}

/// <summary>Scripted HUD frames for <see cref="Ui.PlayerBars"/> on <see cref="KilnHarness.UiPlayerBars"/>.
/// Since 0.2.0-dev.32.37.</summary>
public sealed class HarnessUiPlayerBars(KilnHarness harness)
{
    /// <summary>One UI frame in which the HUD draws <paramref name="bars"/> (bars not listed are not visible this frame).
    /// Mods' tick spacings apply; a queued focus-full cue is played. Returns the UI frame number.</summary>
    public ulong Frame(params FakePlayerBar[] bars)
    {
        ArgumentNullException.ThrowIfNull(bars);
        var st = KitFakes.State<UiPlayerBarsFakeState>(harness);
        lock (st.Gate)
        {
            UiPlayerBarsFake.PruneLocked(harness, st);
            st.Frame++;
            for (var i = 0; i < PlayerBarsNative.Bars; i++) st.Rows[i].Flags &= ~PlayerBarsNative.SnapVisible;
            foreach (var b in bars)
            {
                var i = (int)b.Bar;
                if ((uint)i >= PlayerBarsNative.Bars) continue;
                var set = st.Overrides[i].Count > 0;
                var ppu = b.PixelsPerUnit;
                st.Rows[i] = new PlayerBarsNative.NativeSnapshot
                {
                    Bar = (uint)i,
                    Flags = PlayerBarsNative.SnapVisible | PlayerBarsNative.SnapSeen | PlayerBarsNative.SnapScreen |
                            (set ? PlayerBarsNative.SnapTicksSet : 0),
                    Value = b.Value,
                    Max = b.Max,
                    CanvasX = b.CanvasPosition.X,
                    CanvasY = b.CanvasPosition.Y,
                    CanvasW = b.CanvasSize.X,
                    CanvasH = b.CanvasSize.Y,
                    ScreenX = b.CanvasPosition.X * ppu,
                    ScreenY = b.CanvasPosition.Y * ppu,
                    ScreenW = b.CanvasSize.X * ppu,
                    ScreenH = b.CanvasSize.Y * ppu,
                    TickSpacing = set ? UiPlayerBarsFake.Drawn(st.Overrides[i][^1].Spacing, b.Max) : b.GameTickSpacing,
                    GameTickSpacing = b.GameTickSpacing,
                    Frame = st.Frame,
                };
            }
            if (st.CuesQueued > 0 && bars.Length > 0)
            {
                st.CuesQueued = 0;
                st.CuesPlayed++;
            }
            return st.Frame;
        }
    }

    /// <summary>How many focus-full cues the scripted HUD played.</summary>
    public int CuesPlayed
    {
        get
        {
            var st = KitFakes.State<UiPlayerBarsFakeState>(harness);
            lock (st.Gate) return st.CuesPlayed;
        }
    }

    /// <summary>A client world change: the bars are forgotten (mods' tick spacings stay).</summary>
    public void ResetWorld()
    {
        var st = KitFakes.State<UiPlayerBarsFakeState>(harness);
        lock (st.Gate) Array.Clear(st.Rows);
    }
}

public sealed partial class KilnHarness
{
    /// <summary>Drives scripted HUD frames against <see cref="Ui.PlayerBars"/> offline. Since 0.2.0-dev.32.37.</summary>
    public HarnessUiPlayerBars UiPlayerBars => new(this);
}
