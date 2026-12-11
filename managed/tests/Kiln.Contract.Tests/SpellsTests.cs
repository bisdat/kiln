// SPDX-License-Identifier: MIT
// SpellEvents (0.2.0-dev.32.37) on fake native tables: the start and ready records a handler reads and what its decisions write
// back (cancel, abort, the charge and fire times), a staff without a spell, the handlers' order and a throwing handler,
// SpawnImpact releases (cancel, count), a spell's projectile through Combat.OnRelease (after every OnRelease handler, the
// last word on the count), non-spell ammunition, the handle and the links going when the last handler leaves, and the
// mirror's layout.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Kiln;
using Xunit;

namespace Kiln.Contract.Tests;

[Collection("damage")]
public sealed unsafe class SpellsTests : FakeTableTest
{
    private static readonly List<string> Calls = [];

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeSetPhase(delegate* unmanaged[Cdecl]<SpellsNative.Phase*, void*, void> fn, void* user, uint mask)
    {
        Calls.Add(fn == null ? "phase null" : $"phase mask {mask}");
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeSetRelease(delegate* unmanaged[Cdecl]<SpellsNative.Release*, void*, void> fn, void* user)
    {
        Calls.Add(fn == null ? "release null" : "release set");
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeCastStatus(SpellsNative.Status* s)
    {
        s->PhasesAvailable = 1;
        s->ReleaseAvailable = 1;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeOnReleaseSet(delegate* unmanaged[Cdecl]<ReleaseNative.Event*, void*, void> fn, void* user)
    {
        Calls.Add(fn == null ? "onrelease null" : "onrelease set");
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeOnReleaseStatus(ReleaseNative.Status* s)
    {
        s->Available = 1;
        return 0;
    }

    // Ammo_T1_Spell_Fire_Ball_lvl10 and a level-1 staff (ids as the game's registry keys them); an arrow that is no spell
    private const uint Fireball = 0x5c0ffee1u, Staff = 0x57aff001u, Arrow = 0x9e01f00du;

    public SpellsTests()
    {
        Calls.Clear();
        SpellEvents.ResetForTest();
        ReleaseDispatch.Reset();
        var t = Alloc<SpellsNative.Table>();
        t->Header = new ServiceHeader { Size = (uint)sizeof(SpellsNative.Table), Version = 1 };
        t->SetPhaseDispatcher = &FakeSetPhase;
        t->SetReleaseDispatcher = &FakeSetRelease;
        t->GetStatus = &FakeCastStatus;
        Serve("kiln.combat.cast", t, typeof(SpellsNative), "_t");
        var r = Alloc<ReleaseNative.Table>();
        r->Header = new ServiceHeader { Size = (uint)sizeof(ReleaseNative.Table), Version = 1 };
        r->SetDispatcher = &FakeOnReleaseSet;
        r->GetStatus = &FakeOnReleaseStatus;
        Serve("kiln.combat.release", r, typeof(ReleaseNative), "_t");
        Swap(typeof(SpellEvents), nameof(SpellEvents.StaffMaskOf), (Func<uint?>)(() => 1u << 1));
        Swap(typeof(ActionSpeedState), nameof(ActionSpeedState.IsJoinedClient), (Func<bool>)(() => false));
        SpellEvents.SetCatalogForTest([Fireball], new Dictionary<uint, string>
        {
            [Fireball] = "Ammo_T1_Spell_Fire_Ball_lvl10", [Staff] = "Weapon_T1_2H_Staff_01", [Arrow] = "Ammo_T1_Arrow_Copper",
        });
    }

    public override void Dispose()
    {
        SpellEvents.ResetForTest();
        ReleaseDispatch.Reset();
        base.Dispose();
    }

    private static SpellsNative.Phase Phase(uint kind, uint ammo = Fireball, long charge = 2_500_000_000) => new()
    {
        Size = (uint)sizeof(SpellsNative.Phase), Kind = kind, Caster = 1, Weapon = Staff, Ammo = ammo, Channeling = 0,
        Input = SpellsNative.InputAim | SpellsNative.InputCharge, OldState = 1, NewState = 2,
        Decision = SpellsNative.DecisionGo, Now = 9_000_000_000, StateStart = 6_000_000_000, ChargeNs = charge, FireNs = 1_000_000_000,
    };

    private static void Run(ref SpellsNative.Phase p)
    {
        fixed (SpellsNative.Phase* q = &p) SpellEvents.RunPhase(q);
    }

    [Fact]
    public void A_start_handler_reads_the_cast_and_cancels_it()
    {
        var seen = "";
        using var sub = SpellEvents.OnCastStart((ref SpellCastStartEvent e) =>
        {
            Assert.Equal(new EntityId(1), e.Caster);
            Assert.Equal(new ItemId(Staff), e.Staff);
            Assert.Equal(new ItemId(Fireball), e.Spell);
            Assert.False(string.IsNullOrEmpty(e.SpellName));
            Assert.False(string.IsNullOrEmpty(e.StaffName));
            Assert.False(e.IsChanneling);
            Assert.Equal(TimeSpan.FromSeconds(2.5), e.ChargeTime);
            Assert.Equal(TimeSpan.FromSeconds(1), e.FireTime);
            Assert.False(e.IsCanceled);
            e.Cancel();
            Assert.True(e.IsCanceled);
            seen = e.ToString();
        });
        Assert.Equal(["phase mask 2"], Calls);
        var p = Phase(SpellsNative.PhaseStart);
        Run(ref p);
        Assert.Equal(SpellsNative.DecisionCancel, p.Decision);
        Assert.Contains("charge 2.5 s", seen);
    }

    [Fact]
    public void A_start_handler_sets_the_charge_and_fire_time()
    {
        using var sub = SpellEvents.OnCastStart((ref SpellCastStartEvent e) =>
        {
            e.ChargeTime = TimeSpan.FromMilliseconds(500);
            e.FireTime = TimeSpan.FromSeconds(-1);  // never negative: 0
        });
        var p = Phase(SpellsNative.PhaseStart);
        Run(ref p);
        Assert.Equal(500_000_000, p.ChargeNs);
        Assert.Equal(0, p.FireNs);
        Assert.Equal(SpellsNative.DecisionGo, p.Decision);
    }

    [Fact]
    public void A_staff_with_no_spell_or_another_ammunition_is_not_a_cast()
    {
        var calls = 0;
        using var sub = SpellEvents.OnCastStart((ref SpellCastStartEvent e) => calls++);
        var none = Phase(SpellsNative.PhaseStart, ammo: 0);
        Run(ref none);
        var arrow = Phase(SpellsNative.PhaseStart, ammo: Arrow);
        Run(ref arrow);
        Assert.Equal(0, calls);
        var spell = Phase(SpellsNative.PhaseStart);
        Run(ref spell);
        Assert.Equal(1, calls);
    }

    [Fact]
    public void A_ready_handler_holds_or_aborts()
    {
        var charged = TimeSpan.Zero;
        var mode = 0;
        using var sub = SpellEvents.OnCastReady((ref SpellCastReadyEvent e) =>
        {
            charged = e.Charged;
            if (mode == 1) e.Cancel();
            if (mode == 2) e.Abort();
        });
        var go = Phase(SpellsNative.PhaseReady);
        Run(ref go);
        Assert.Equal(SpellsNative.DecisionGo, go.Decision);
        Assert.Equal(TimeSpan.FromSeconds(3), charged);
        mode = 1;
        var hold = Phase(SpellsNative.PhaseReady);
        Run(ref hold);
        Assert.Equal(SpellsNative.DecisionCancel, hold.Decision);
        mode = 2;
        var abort = Phase(SpellsNative.PhaseReady);
        Run(ref abort);
        Assert.Equal(SpellsNative.DecisionAbort, abort.Decision);
    }

    [Fact]
    public void Handlers_run_by_priority_and_a_throwing_one_changes_nothing()
    {
        var order = new List<string>();
        using var low = SpellEvents.OnCastStart((ref SpellCastStartEvent e) => order.Add("low"), priority: -5);
        using var bad = SpellEvents.OnCastStart((ref SpellCastStartEvent e) =>
        {
            order.Add("bad");
            e.Cancel();
            e.ChargeTime = TimeSpan.Zero;
            throw new InvalidOperationException("boom");
        }, priority: 10);
        var p = Phase(SpellsNative.PhaseStart);
        Run(ref p);
        Assert.Equal(["bad", "low"], order);
        Assert.Equal(SpellsNative.DecisionGo, p.Decision);  // the throwing handler's writes were undone
        Assert.Equal(2_500_000_000, p.ChargeNs);
    }

    private static SpellsNative.Release Impact(uint ammo = Fireball)
    {
        var r = new SpellsNative.Release
        {
            Size = (uint)sizeof(SpellsNative.Release), Flags = SpellsNative.ReleaseIndexKnown | SpellsNative.ReleaseTargeting,
            Shooter = 1, Weapon = Staff, Ammo = ammo, Sequence = 0xfeedbeef, EventIndex = 0, GameCount = 1, Count = 1, SpawnTransform = 2,
        };
        var program = new Guid("e28f0d79-e2fe-46ba-8d82-9ba368cb30c7").ToByteArray();
        for (var i = 0; i < 16; i++) r.Program[i] = program[i];
        return r;
    }

    [Fact]
    public void A_SpawnImpact_release_is_read_and_cancelled()
    {
        var kind = (SpellReleaseKind)(-1);
        var program = Guid.Empty;
        using var sub = SpellEvents.OnCast((ref SpellCastEvent e) =>
        {
            kind = e.Kind;
            program = e.Program;
            Assert.Equal(new EntityId(1), e.Caster);
            Assert.False(e.IsNpc);
            Assert.Equal(new ItemId(Fireball), e.Spell);
            Assert.Equal(0xfeedbeefu, e.SequenceId);
            Assert.Equal(1, e.GameCount);
            Assert.Equal(0f, e.Spread);  // impacts have none
            e.Cancel();
            Assert.True(e.IsCanceled);
        });
        Assert.Contains("release set", Calls);
        Assert.Contains("onrelease set", Calls);
        var r = Impact();
        SpellEvents.RunCast(new SpellCastEvent(&r));
        Assert.Equal(SpellReleaseKind.Impact, kind);
        Assert.Equal(new Guid("e28f0d79-e2fe-46ba-8d82-9ba368cb30c7"), program);
        Assert.Equal(0, r.Count);
    }

    [Fact]
    public void A_release_count_is_kept_to_what_the_event_holds()
    {
        using var sub = SpellEvents.OnCast((ref SpellCastEvent e) => e.Count = 300);
        var r = Impact();
        SpellEvents.RunCast(new SpellCastEvent(&r));
        Assert.Equal(255, r.Count);
    }

    private static ReleaseNative.Event Shot(uint ammo) => new()
    {
        Size = (uint)sizeof(ReleaseNative.Event), Flags = ReleaseNative.FlagOwnProjectile | ReleaseNative.FlagIndexKnown, Shooter = 1,
        Weapon = Staff, Ammo = ammo, Sequence = 0x1234, EventIndex = 0, GameCount = 1, Count = 1, Spread = ReleaseNative.DefaultSpread,
        Chance = 1f,
    };

    [Fact]
    public void A_spell_projectile_comes_through_OnRelease_after_every_OnRelease_handler()
    {
        var seen = new List<string>();
        // a mod's multishot handler at a high priority: the spell handler runs after it and sees (and can undo) its count
        using var multi = Combat.OnRelease((ref ReleaseEvent e) => { seen.Add("onrelease"); e.Count = 3; }, priority: 100);
        using var spell = SpellEvents.OnCast((ref SpellCastEvent e) =>
        {
            seen.Add($"spell {e.Kind} x{e.Count}");
            e.Cancel();
        });
        var s = Shot(Fireball);
        ReleaseDispatch.Run(&s);
        Assert.Equal(["onrelease", "spell Projectile x3"], seen);
        Assert.Equal(0, s.Count);
    }

    [Fact]
    public void An_arrow_is_no_spell()
    {
        var calls = 0;
        using var spell = SpellEvents.OnCast((ref SpellCastEvent e) => calls++);
        var s = Shot(Arrow);
        ReleaseDispatch.Run(&s);
        Assert.Equal(0, calls);
        Assert.Equal(1, s.Count);
    }

    [Fact]
    public void The_links_go_when_the_last_handler_leaves()
    {
        var a = SpellEvents.OnCastStart((ref SpellCastStartEvent e) => { });
        var b = SpellEvents.OnCastReady((ref SpellCastReadyEvent e) => { });
        Assert.Equal(["phase mask 2"], Calls);  // one dispatcher for both phases
        a.Dispose();
        Assert.DoesNotContain("phase null", Calls);
        b.Dispose();
        Assert.Contains("phase null", Calls);
        var c = SpellEvents.OnCast((ref SpellCastEvent e) => { });
        c.Dispose();
        Assert.Contains("release null", Calls);
        Assert.Contains("onrelease null", Calls);
    }

    [Fact]
    public void A_disposed_handler_is_not_called()
    {
        var calls = 0;
        var sub = SpellEvents.OnCastStart((ref SpellCastStartEvent e) => calls++);
        using var keep = SpellEvents.OnCastReady((ref SpellCastReadyEvent e) => { });
        sub.Dispose();
        var p = Phase(SpellsNative.PhaseStart);
        Run(ref p);
        Assert.Equal(0, calls);
    }

    [Fact]
    public void The_mirror_matches_the_header()
    {
        Assert.Equal(64, sizeof(SpellsNative.Phase));
        Assert.Equal(28, (int)Marshal.OffsetOf<SpellsNative.Phase>(nameof(SpellsNative.Phase.Decision)));
        Assert.Equal(32, (int)Marshal.OffsetOf<SpellsNative.Phase>(nameof(SpellsNative.Phase.Now)));
        Assert.Equal(48, (int)Marshal.OffsetOf<SpellsNative.Phase>(nameof(SpellsNative.Phase.ChargeNs)));
        Assert.Equal(56, sizeof(SpellsNative.Release));
        Assert.Equal(32, (int)Marshal.OffsetOf<SpellsNative.Release>(nameof(SpellsNative.Release.Count)));
        Assert.Equal(36, (int)Marshal.OffsetOf<SpellsNative.Release>(nameof(SpellsNative.Release.SpawnTransform)));
        Assert.Equal(248, sizeof(SpellsNative.Status));
        Assert.Equal(80, (int)Marshal.OffsetOf<SpellsNative.Status>("Detail"));
    }

    [Fact]
    public void Helpers_read_the_game_s_vectors_and_masks()
    {
        var b = new byte[12];
        BitConverter.TryWriteBytes(b.AsSpan(0), 1f);
        BitConverter.TryWriteBytes(b.AsSpan(4), 2f);
        BitConverter.TryWriteBytes(b.AsSpan(8), 3f);
        Assert.Equal(new System.Numerics.Vector3(1, 2, 3), SpellEvents.Float3(b));
        Assert.Null(SpellEvents.Float3(new byte[8]));
        Assert.Equal(4u, SpellEvents.Mask([4]));
        Assert.Equal(0x0104u, SpellEvents.Mask([4, 1]));
        Assert.Equal(0x04030201u, SpellEvents.Mask([1, 2, 3, 4]));
        Assert.Equal(0u, SpellEvents.Mask([]));
    }
}
