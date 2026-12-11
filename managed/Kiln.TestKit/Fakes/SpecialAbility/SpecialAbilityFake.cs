// SPDX-License-Identifier: MIT
// Offline TestKit fake of kiln.special_ability (Abilities.SpecialAbility, since 0.2.0-dev.32.37, kiln#259). The kit does
// not reference Kiln.Abilities: the table mirrors native/core/abi/services/kiln_special_ability.h, and Kiln.Abilities'
// own code runs against it.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Kiln.TestKit;

internal static unsafe class SpecialAbilityAbi
{
    public const string Service = "kiln.special_ability";
    public const string Capability = "abilities.special_full";
    public const int Ring = 64;
    public const int ReasonMax = 128;
    public const int Revoked = 6;  // KILN_ERR_REVOKED

    [StructLayout(LayoutKind.Sequential)]
    public struct Record
    {
        public uint Size, Entity;
        public byte World, Flags;
        public ushort Reserved;
        public int Previous, Value, Max;
        public uint Reserved1;
        public ulong Seq;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct Status
    {
        public uint Size, Available, Installed, Pending;
        public ulong Notified, Fired, Faults;
        public fixed byte Reason[ReasonMax];
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct Table
    {
        public ServiceHeader Header;
        public delegate* unmanaged[Cdecl]<Status*, int> GetStatus;
        public delegate* unmanaged[Cdecl]<ulong, Record*, uint, uint*, ulong*, int> CopyRecent;
        public delegate* unmanaged[Cdecl]<ulong, uint, uint, int> Fire;
    }
}

internal sealed class SpecialAbilityFakeState
{
    public readonly object Gate = new();
    public readonly List<SpecialAbilityAbi.Record> Ring = [];
    public readonly List<(ulong Owner, uint Entity, uint World)> Fires = [];
    public ulong Last;
}

internal sealed unsafe class SpecialAbilityFake : IKitFake
{
    public string Service => SpecialAbilityAbi.Service;
    private static SpecialAbilityAbi.Table* _table;

    public void Register()
    {
        if (_table == null)
        {
            _table = (SpecialAbilityAbi.Table*)NativeMemory.AllocZeroed((nuint)sizeof(SpecialAbilityAbi.Table));
            _table->Header = new() { Size = (uint)sizeof(SpecialAbilityAbi.Table), Version = 1 };
            _table->GetStatus = &Status;
            _table->CopyRecent = &CopyRecent;
            _table->Fire = &Fire;
        }
        KitBackend.Instance.RegisterTable(Service, (nint)_table);
        FakeTables.Features([SpecialAbilityAbi.Capability]);
    }

    public void Start(KilnHarness h) { }
    public void BeforeStep(KilnHarness h, ulong step) { }
    public void End(KilnHarness h) { }

    public void AddCoverage(List<CoverageRow> rows) => rows.Add(new(
        "Special ability full notification (since 0.2.0-dev.32.37)",
        CoverageKind.RecordingFake,
        [Service, SpecialAbilityAbi.Capability],
        "Scripted focus steps run the game's test (start below max, value at or above it) and its forcing by fire " +
        "requests (per world and entity, entity 0 = the first, only when the step started below the max); notifications " +
        "go to the ring (CopyRecent) and, at the next step, SpecialAbilityFullEvent. Not modelled: the game's job threads, " +
        "request expiry, the NotifyEvent's glow or sound."));

    private static bool TryState(out KilnHarness harness, out SpecialAbilityFakeState state)
    {
        if (FakeTables.Active(SpecialAbilityAbi.Service) is { } h)
        {
            harness = h;
            state = KitFakes.State<SpecialAbilityFakeState>(h);
            return true;
        }
        harness = null!;
        state = null!;
        return false;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Status(SpecialAbilityAbi.Status* s)
    {
        if (s == null || s->Size < (uint)sizeof(SpecialAbilityAbi.Status)) return FakeTables.InvalidArgument;
        var on = TryState(out _, out var st) && !FakeTables.Off(SpecialAbilityAbi.Capability);
        *s = new() { Size = (uint)sizeof(SpecialAbilityAbi.Status), Available = on ? 1u : 0u, Installed = on ? 1u : 0u };
        if (!on)
        {
            EnemyBarsNative.WriteUtf8("abilities.special_full is off", new Span<byte>(s->Reason, SpecialAbilityAbi.ReasonMax));
            return FakeTables.Ok;
        }
        lock (st.Gate)
        {
            s->Pending = (uint)st.Fires.Count;
            s->Notified = st.Last;
            s->Fired = (ulong)st.Ring.Count(r => (r.Flags & 1) != 0);
        }
        return FakeTables.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int CopyRecent(ulong after, SpecialAbilityAbi.Record* outRecs, uint capacity, uint* count, ulong* last)
    {
        if (count == null || (capacity > 0 && outRecs == null)) return FakeTables.InvalidArgument;
        *count = 0;
        if (!TryState(out _, out var st)) return FakeTables.Ok;
        lock (st.Gate)
        {
            uint n = 0;
            foreach (var r in st.Ring)
            {
                if (r.Seq <= after) continue;
                if (n >= capacity) break;
                outRecs[n++] = r;
            }
            *count = n;
            if (last != null) *last = st.Last;
        }
        return FakeTables.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Fire(ulong owner, uint entity, uint world)
    {
        if (world > 1) return FakeTables.InvalidArgument;
        if (!TryState(out var h, out var st) || FakeTables.Off(SpecialAbilityAbi.Capability)) return FakeTables.Unavailable;
        if (owner != 0 && h.EnemyBarsOwnerRevoked(owner)) return SpecialAbilityAbi.Revoked;
        lock (st.Gate) st.Fires.Add((owner, entity, world));
        return FakeTables.Ok;
    }
}

/// <summary>The world a scripted focus update runs in (<see cref="FakeFocusStep"/>). Since 0.2.0-dev.32.37.</summary>
public enum FakeFocusWorld
{
    /// <summary>The server world.</summary>
    Server = 0,

    /// <summary>A game client's prediction storage.</summary>
    Prediction = 1,
}

/// <summary>One run of the game's focus test in <see cref="HarnessSpecialAbility.Step"/>. Since 0.2.0-dev.32.37.</summary>
/// <param name="Entity">The entity.</param>
/// <param name="World">Where the update runs.</param>
/// <param name="Previous">Focus at the start of the step.</param>
/// <param name="Value">Focus after the step's gains.</param>
/// <param name="Max">The max.</param>
public sealed record FakeFocusStep(EntityId Entity, FakeFocusWorld World, int Previous, int Value, int Max);

/// <summary>One notification the scripted game sent in <see cref="HarnessSpecialAbility.Step"/>. Since 0.2.0-dev.32.37.</summary>
/// <param name="Entity">The entity.</param>
/// <param name="World">Where.</param>
/// <param name="Fired">True when a fire request made the test pass.</param>
/// <param name="Value">The game's value (unchanged by a fire).</param>
public sealed record FakeFocusFull(EntityId Entity, FakeFocusWorld World, bool Fired, int Value);

/// <summary>Scripted focus updates for <c>Abilities.SpecialAbility</c> on <see cref="KilnHarness.SpecialAbility"/>.
/// Notifications reach <c>CopyRecent</c> at once and <c>SpecialAbilityFullEvent</c> at the next step.
/// Since 0.2.0-dev.32.37.</summary>
public sealed class HarnessSpecialAbility(KilnHarness harness)
{
    /// <summary>Runs the game's test for each step (with the waiting fire requests) and returns the notifications sent.</summary>
    public IReadOnlyList<FakeFocusFull> Step(params FakeFocusStep[] steps)
    {
        ArgumentNullException.ThrowIfNull(steps);
        var st = KitFakes.State<SpecialAbilityFakeState>(harness);
        var sent = new List<FakeFocusFull>();
        lock (st.Gate)
        {
            foreach (var s in steps)
            {
                var world = (uint)s.World;
                var natural = s.Previous < s.Max && s.Value >= s.Max;
                var idx = st.Fires.FindIndex(f => f.World == world && (f.Entity == 0 || f.Entity == s.Entity.Value));
                var fired = !natural && s.Previous < s.Max && idx >= 0;
                if ((natural || fired) && idx >= 0) st.Fires.RemoveAt(idx);
                if (!natural && !fired) continue;
                st.Ring.Add(new SpecialAbilityAbi.Record
                {
                    Size = 40, Entity = s.Entity.Value, World = (byte)world, Flags = (byte)(fired ? 1 : 0),
                    Previous = s.Previous, Value = s.Value, Max = s.Max, Seq = ++st.Last,
                });
                if (st.Ring.Count > SpecialAbilityAbi.Ring) st.Ring.RemoveAt(0);
                sent.Add(new FakeFocusFull(s.Entity, s.World, fired, s.Value));
            }
        }
        return sent;
    }

    /// <summary>Fire requests waiting.</summary>
    public int PendingFires
    {
        get
        {
            var st = KitFakes.State<SpecialAbilityFakeState>(harness);
            lock (st.Gate) return st.Fires.Count;
        }
    }
}

public sealed partial class KilnHarness
{
    /// <summary>Drives scripted focus updates against <c>Abilities.SpecialAbility</c> offline. Since 0.2.0-dev.32.37.</summary>
    public HarnessSpecialAbility SpecialAbility => new(this);
}
