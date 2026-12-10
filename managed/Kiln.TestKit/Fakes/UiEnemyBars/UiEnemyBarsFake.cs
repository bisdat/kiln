// SPDX-License-Identifier: MIT
// Offline TestKit fake of kiln.ui.enemybars (Ui.EnemyBars, since 0.2.0-dev.32.34).
using System.Numerics;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Kiln.TestKit;

internal sealed unsafe class UiEnemyBarsFakeState
{
    public readonly object Gate = new();
    public readonly HashSet<ulong> GlobalOwners = [];
    public readonly Dictionary<ulong, HashSet<uint>> PerOwner = new();
    public readonly Dictionary<uint, int> Refcounts = new();
    public readonly List<LiveEntry> Live = [];
    public ulong Frame;

    public sealed class LiveEntry
    {
        public uint Entity;
        public EnemyBarKind Kind;
        public int Health;
        public int MaxHealth;
        public uint Level;
        public Vector2 ScreenPosition;
        public Vector2 CanvasPosition;
        public float Alpha;
        public float Scale;
        public uint Flags;
    }
}

internal sealed unsafe class UiEnemyBarsFake : IKitFake
{
    public string Service => EnemyBarsNative.Service;
    private static EnemyBarsNative.Table* _table;

    public void Register()
    {
        if (_table == null)
        {
            _table = (EnemyBarsNative.Table*)NativeMemory.AllocZeroed((nuint)sizeof(EnemyBarsNative.Table));
            _table->Header = new() { Size = (uint)sizeof(EnemyBarsNative.Table), Version = 1 };
            _table->Prepare = &Prepare;
            _table->SetHidden = &SetHidden;
            _table->GetHidden = &GetHidden;
            _table->HideEntity = &HideEntity;
            _table->ShowEntity = &ShowEntity;
            _table->ClearHidden = &ClearHidden;
            _table->IsEntityHidden = &IsEntityHidden;
            _table->CopyLive = &CopyLive;
        }
        KitBackend.Instance.RegisterTable(Service, (nint)_table);
        FakeTables.Features([Ui.EnemyBars.Capability]);
    }

    public void Start(KilnHarness h) { }

    public void BeforeStep(KilnHarness h, ulong step)
    {
        var st = KitFakes.State<UiEnemyBarsFakeState>(h);
        lock (st.Gate) PruneRevokedLocked(h, st);
    }

    public void End(KilnHarness h) { }

    public void AddCoverage(List<CoverageRow> rows) => rows.Add(new(
        "Enemy health bars (since 0.2.0-dev.32.34)",
        CoverageKind.RecordingFake,
        [Service, Ui.EnemyBars.Capability],
        "Global Hidden and per-entity Hide/Show/ClearHidden track mod ownership separately with refcounted per-entity " +
        "suppression across mods, Live/CopyLive/TryGetAnchor return frame snapshots captured before hide overrides, " +
        "and mod unload or ResetWorld clears owned holds. Not modelled: client binary hooks, DoCachedHealthWidgets " +
        "game fade curves, or real sys10 viewport/HUD-scale memory layout."));

    internal static void PruneRevokedLocked(KilnHarness harness, UiEnemyBarsFakeState st)
    {
        st.GlobalOwners.RemoveWhere(o => o != 0 && harness.EnemyBarsOwnerRevoked(o));
        if (st.PerOwner.Count == 0) return;

        List<ulong>? dead = null;
        foreach (var o in st.PerOwner.Keys)
        {
            if (o != 0 && harness.EnemyBarsOwnerRevoked(o))
                (dead ??= []).Add(o);
        }
        if (dead == null) return;
        foreach (var o in dead)
            ClearOwnerEntitiesLocked(st, o);
    }

    internal static void ClearOwnerEntitiesLocked(UiEnemyBarsFakeState st, ulong owner)
    {
        if (!st.PerOwner.Remove(owner, out var entities)) return;
        foreach (var e in entities)
        {
            if (!st.Refcounts.TryGetValue(e, out var count)) continue;
            if (count <= 1) st.Refcounts.Remove(e);
            else st.Refcounts[e] = count - 1;
        }
    }

    private static bool TryState(out KilnHarness harness, out UiEnemyBarsFakeState state)
    {
        if (FakeTables.Active(EnemyBarsNative.Service) is { } h)
        {
            harness = h;
            state = KitFakes.State<UiEnemyBarsFakeState>(h);
            return true;
        }
        harness = null!;
        state = null!;
        return false;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Prepare(EnemyBarsNative.NativeStatus* status)
    {
        if (status == null || status->Size < (uint)sizeof(EnemyBarsNative.NativeStatus))
            return FakeTables.InvalidArgument;
        if (!TryState(out var harness, out var st) || FakeTables.Off(Ui.EnemyBars.Capability))
        {
            *status = new() { Size = (uint)sizeof(EnemyBarsNative.NativeStatus), Ready = 0 };
            EnemyBarsNative.WriteUtf8("ui.enemy_bars is off",
                new Span<byte>(status->Reason, EnemyBarsNative.ReasonMax));
            return FakeTables.Unavailable;
        }
        lock (st.Gate)
        {
            PruneRevokedLocked(harness, st);
            *status = new()
            {
                Size = (uint)sizeof(EnemyBarsNative.NativeStatus),
                Ready = 1,
                Hidden = st.GlobalOwners.Count > 0 ? 1u : 0u,
                HiddenEntityCount = (uint)st.Refcounts.Count,
                LiveCount = (uint)st.Live.Count,
                Frame = st.Frame,
            };
        }
        return FakeTables.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SetHidden(ulong owner, uint hidden)
    {
        if (!TryState(out var harness, out var st))
            return FakeTables.Unavailable;
        if (hidden != 0 && FakeTables.Off(Ui.EnemyBars.Capability))
            return FakeTables.Unavailable;
        if (owner != 0 && harness.EnemyBarsOwnerRevoked(owner))
            return EnemyBarsNative.Revoked;
        lock (st.Gate)
        {
            PruneRevokedLocked(harness, st);
            if (hidden != 0) st.GlobalOwners.Add(owner);
            else st.GlobalOwners.Remove(owner);
        }
        return FakeTables.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int GetHidden(uint* hidden)
    {
        if (hidden == null) return FakeTables.InvalidArgument;
        if (!TryState(out var harness, out var st) || FakeTables.Off(Ui.EnemyBars.Capability))
        {
            *hidden = 0;
            return FakeTables.Unavailable;
        }
        lock (st.Gate)
        {
            PruneRevokedLocked(harness, st);
            *hidden = st.GlobalOwners.Count > 0 ? 1u : 0u;
        }
        return FakeTables.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int HideEntity(ulong owner, uint entity)
    {
        if (entity == 0) return FakeTables.InvalidArgument;
        if (!TryState(out var harness, out var st) || FakeTables.Off(Ui.EnemyBars.Capability))
            return FakeTables.Unavailable;
        if (owner != 0 && harness.EnemyBarsOwnerRevoked(owner))
            return EnemyBarsNative.Revoked;
        lock (st.Gate)
        {
            PruneRevokedLocked(harness, st);
            if (!st.PerOwner.TryGetValue(owner, out var set))
                st.PerOwner[owner] = set = [];
            if (set.Add(entity))
                st.Refcounts[entity] = st.Refcounts.GetValueOrDefault(entity) + 1;
        }
        return FakeTables.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int ShowEntity(ulong owner, uint entity)
    {
        if (entity == 0) return FakeTables.InvalidArgument;
        if (!TryState(out var harness, out var st))
            return FakeTables.Unavailable;
        if (owner != 0 && harness.EnemyBarsOwnerRevoked(owner))
            return EnemyBarsNative.Revoked;
        lock (st.Gate)
        {
            PruneRevokedLocked(harness, st);
            if (st.PerOwner.TryGetValue(owner, out var set) && set.Remove(entity))
            {
                if (set.Count == 0) st.PerOwner.Remove(owner);
                if (st.Refcounts.TryGetValue(entity, out var count))
                {
                    if (count <= 1) st.Refcounts.Remove(entity);
                    else st.Refcounts[entity] = count - 1;
                }
            }
        }
        return FakeTables.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int ClearHidden(ulong owner)
    {
        if (!TryState(out var harness, out var st))
            return FakeTables.Unavailable;
        if (owner != 0 && harness.EnemyBarsOwnerRevoked(owner))
            return EnemyBarsNative.Revoked;
        lock (st.Gate)
        {
            PruneRevokedLocked(harness, st);
            ClearOwnerEntitiesLocked(st, owner);
        }
        return FakeTables.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int IsEntityHidden(uint entity, uint* outHidden)
    {
        if (outHidden == null) return FakeTables.InvalidArgument;
        *outHidden = 0;
        if (entity == 0) return FakeTables.Ok;
        if (!TryState(out var harness, out var st) || FakeTables.Off(Ui.EnemyBars.Capability))
            return FakeTables.Unavailable;
        lock (st.Gate)
        {
            PruneRevokedLocked(harness, st);
            *outHidden = st.Refcounts.GetValueOrDefault(entity) > 0 ? 1u : 0u;
        }
        return FakeTables.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int CopyLive(EnemyBarsNative.NativeSnapshot* out_, uint capacity, uint* count, ulong* frame)
    {
        if (count == null || (out_ == null && capacity > 0)) return FakeTables.InvalidArgument;
        *count = 0;
        if (frame != null) *frame = 0;
        if (!TryState(out var harness, out var st) || FakeTables.Off(Ui.EnemyBars.Capability))
            return FakeTables.Unavailable;

        lock (st.Gate)
        {
            PruneRevokedLocked(harness, st);
            *count = (uint)st.Live.Count;
            if (frame != null) *frame = st.Frame;
            var n = (int)Math.Min((uint)st.Live.Count, capacity);
            for (var i = 0; i < n; i++)
            {
                var src = st.Live[i];
                out_[i] = new EnemyBarsNative.NativeSnapshot
                {
                    Size = (uint)sizeof(EnemyBarsNative.NativeSnapshot),
                    SnapshotFlags = src.Flags,
                    Entity = src.Entity,
                    Kind = (uint)src.Kind,
                    Health = src.Health,
                    MaxHealth = src.MaxHealth,
                    Level = src.Level,
                    Reserved0 = 0,
                    ScreenX = src.ScreenPosition.X,
                    ScreenY = src.ScreenPosition.Y,
                    CanvasX = src.CanvasPosition.X,
                    CanvasY = src.CanvasPosition.Y,
                    Alpha = src.Alpha,
                    Scale = src.Scale,
                };
            }
        }
        return FakeTables.Ok;
    }
}

public sealed partial class KilnHarness
{
    internal bool EnemyBarsOwnerRevoked(ulong owner)
    {
        lock (_host.Revoked) return _host.Revoked.Contains(owner);
    }

    /// <summary>Drives fake game overhead enemy health-bar frames against <see cref="Ui.EnemyBars"/> offline.
    /// Since 0.2.0-dev.32.34.</summary>
    public HarnessUiEnemyBars UiEnemyBars => new(this);
}

/// <summary>One simulated enemy overhead widget fed into <see cref="HarnessUiEnemyBars.Frame"/>.
/// Since 0.2.0-dev.32.34.</summary>
public sealed record FakeEnemyBar
{
    /// <summary>Entity id displayed by the overhead bar.</summary>
    public EntityId Entity { get; init; }

    /// <summary>Widget kind (<see cref="EnemyBarKind.Hostile"/> by default).</summary>
    public EnemyBarKind Kind { get; init; } = EnemyBarKind.Hostile;

    /// <summary>Current entity health.</summary>
    public int Health { get; init; } = 100;

    /// <summary>Maximum entity health.</summary>
    public int MaxHealth { get; init; } = 100;

    /// <summary>Entity level shown on the badge.</summary>
    public int Level { get; init; } = 1;

    /// <summary>Canvas position in UI units.</summary>
    public Vector2 CanvasPosition { get; init; }

    /// <summary>Screen position in swapchain pixels.</summary>
    public Vector2 ScreenPosition { get; init; }

    /// <summary>Widget alpha in <c>[0, 1]</c>.</summary>
    public float Alpha { get; init; } = 1f;

    /// <summary>Widget scale multiplier.</summary>
    public float Scale { get; init; } = 1f;

    /// <summary>True to simulate the player's own game setting hiding this bar.</summary>
    public bool IsHiddenByGame { get; init; }

    /// <summary>True when Enshrouded clamped the anchor to the viewport edge.</summary>
    public bool IsClamped { get; init; }
}

/// <summary>Outcome recorded for one overhead widget evaluated by <see cref="HarnessUiEnemyBars.Frame"/>.
/// Since 0.2.0-dev.32.34.</summary>
/// <param name="Entity">Entity id displayed by the overhead bar.</param>
/// <param name="Kind">Widget classification kind.</param>
/// <param name="Health">Current entity health captured for the frame.</param>
/// <param name="MaxHealth">Maximum entity health captured for the frame.</param>
/// <param name="Level">Level number shown on the widget badge.</param>
/// <param name="ScreenPosition">Screen-pixel anchor coordinates in the swapchain.</param>
/// <param name="CanvasPosition">Canvas anchor coordinates in game UI units.</param>
/// <param name="Alpha">Computed widget alpha in <c>[0, 1]</c>.</param>
/// <param name="Scale">Widget scale multiplier.</param>
/// <param name="Hidden">True when suppressed from drawing by either mod overrides or the game's own visibility logic.</param>
/// <param name="HiddenByMod">True when suppressed by global <see cref="Ui.EnemyBars.Hidden"/> or per-entity <see cref="Ui.EnemyBars.Hide"/>.</param>
/// <param name="HiddenByGame">True when hidden by the player's saved game setting or distance/LOS fade.</param>
/// <param name="IsHostile">True when <see cref="Kind"/> belongs to the hostile group (<see cref="EnemyBarKind.Hostile"/>, <see cref="EnemyBarKind.Neutral"/>, or <see cref="EnemyBarKind.Wildlife"/>).</param>
/// <param name="IsClamped">True when Enshrouded clamped the anchor to the viewport edge.</param>
public sealed record FakeDrawnEnemyBar(
    EntityId Entity,
    EnemyBarKind Kind,
    int Health,
    int MaxHealth,
    int Level,
    Vector2 ScreenPosition,
    Vector2 CanvasPosition,
    float Alpha,
    float Scale,
    bool Hidden,
    bool HiddenByMod,
    bool HiddenByGame,
    bool IsHostile,
    bool IsClamped);

/// <summary>Scripted client overhead enemy-bar controller for tests on <see cref="KilnHarness.UiEnemyBars"/>.
/// Since 0.2.0-dev.32.34.</summary>
public sealed class HarnessUiEnemyBars(KilnHarness harness)
{
    private static bool IsHostileKind(EnemyBarKind kind) =>
        kind is EnemyBarKind.Hostile or EnemyBarKind.Neutral or EnemyBarKind.Wildlife;

    private static bool IsGatedKind(EnemyBarKind kind) =>
        kind is EnemyBarKind.Friendly or EnemyBarKind.Hostile or EnemyBarKind.Neutral
            or EnemyBarKind.Pacified or EnemyBarKind.Tamed or EnemyBarKind.Wildlife;

    /// <summary>Simulates one UI frame over <paramref name="bars"/>, applying active global and per-entity hides while
    /// updating <see cref="Ui.EnemyBars.Live"/> / <see cref="Ui.EnemyBars.TryGetAnchor"/> even when hidden.</summary>
    public IReadOnlyList<FakeDrawnEnemyBar> Frame(params FakeEnemyBar[] bars)
    {
        ArgumentNullException.ThrowIfNull(bars);
        return harness.Run(() =>
        {
            var st = KitFakes.State<UiEnemyBarsFakeState>(harness);
            var capOff = FakeTables.Off(Ui.EnemyBars.Capability);
            var outList = new List<FakeDrawnEnemyBar>(bars.Length);
            var liveList = new List<UiEnemyBarsFakeState.LiveEntry>(bars.Length);

            lock (st.Gate)
            {
                UiEnemyBarsFake.PruneRevokedLocked(harness, st);
                bool globalHidden = !capOff && st.GlobalOwners.Count > 0;

                foreach (var b in bars)
                {
                    if (b.Entity == EntityId.None) continue;
                    bool gated = IsGatedKind(b.Kind);
                    bool hostile = IsHostileKind(b.Kind);
                    bool explicitHide = !capOff && gated && st.Refcounts.GetValueOrDefault(b.Entity.Value) > 0;
                    bool hiddenByMod = explicitHide || (globalHidden && hostile);
                    bool hiddenByGame = b.IsHiddenByGame;
                    bool visible = !hiddenByMod && !hiddenByGame;

                    outList.Add(new FakeDrawnEnemyBar(
                        b.Entity,
                        b.Kind,
                        b.Health,
                        b.MaxHealth,
                        b.Level,
                        b.ScreenPosition,
                        b.CanvasPosition,
                        b.Alpha,
                        b.Scale,
                        Hidden: !visible,
                        HiddenByMod: hiddenByMod,
                        HiddenByGame: hiddenByGame,
                        IsHostile: hostile,
                        IsClamped: b.IsClamped));

                    if (!capOff && gated && (hostile || explicitHide) && b.Alpha > 0f && liveList.Count < EnemyBarsNative.LiveMax)
                    {
                        uint flags = 0;
                        if (hiddenByMod) flags |= EnemyBarsNative.SnapHiddenByMod;
                        if (hiddenByGame) flags |= EnemyBarsNative.SnapHiddenByGame;
                        if (visible) flags |= EnemyBarsNative.SnapVisible;
                        if (hostile) flags |= EnemyBarsNative.SnapHostile;
                        if (b.IsClamped) flags |= EnemyBarsNative.SnapClamped;

                        liveList.Add(new UiEnemyBarsFakeState.LiveEntry
                        {
                            Entity = b.Entity.Value,
                            Kind = b.Kind,
                            Health = b.Health,
                            MaxHealth = b.MaxHealth,
                            Level = (uint)Math.Max(0, b.Level),
                            ScreenPosition = b.ScreenPosition,
                            CanvasPosition = b.CanvasPosition,
                            Alpha = b.Alpha,
                            Scale = b.Scale,
                            Flags = flags,
                        });
                    }
                }

                st.Live.Clear();
                if (!capOff)
                {
                    st.Live.AddRange(liveList);
                    st.Frame++;
                }
            }

            return outList;
        });
    }

    /// <summary>Simulates a client world unload or disconnect: clears all per-entity hides and live snapshots while
    /// preserving global <see cref="Ui.EnemyBars.Hidden"/> holds.</summary>
    public void ResetWorld()
    {
        var st = KitFakes.State<UiEnemyBarsFakeState>(harness);
        lock (st.Gate)
        {
            st.PerOwner.Clear();
            st.Refcounts.Clear();
            st.Live.Clear();
        }
    }

    /// <summary>Clears all fake global hides, per-entity hides, and live snapshots.</summary>
    public void Clear()
    {
        var st = KitFakes.State<UiEnemyBarsFakeState>(harness);
        lock (st.Gate)
        {
            st.GlobalOwners.Clear();
            st.PerOwner.Clear();
            st.Refcounts.Clear();
            st.Live.Clear();
            st.Frame = 0;
        }
    }
}
