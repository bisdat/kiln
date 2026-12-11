// SPDX-License-Identifier: MIT
// Combat.OnRelease (kiln.combat.release, 0.2.0-dev.32.37) on a fake native table: the event a handler reads (shooter,
// weapon, ammunition, the item shot, sequence and event, the game's count), what it may change (count, spread, consume)
// and how it reaches the native record, the clamps, a per-weapon "this bow fires two more arrows" rule, the chain of
// several mods, a throwing handler, the handle and the mod's unload, the joined client, the capability when the service
// or the build is off, and the mirror's layout.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Kiln;
using Xunit;

namespace Kiln.Contract.Tests;

[Collection("damage")]
public sealed unsafe class ReleaseTests : FakeTableTest
{
    private static readonly List<string> Calls = [];
    private static int _setRc;
    private static string _detail = "";
    private static uint _available = 1;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeSet(delegate* unmanaged[Cdecl]<ReleaseNative.Event*, void*, void> fn, void* user)
    {
        Calls.Add(fn == null ? "set null" : "set dispatcher");
        return fn == null ? 0 : _setRc;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeStatus(ReleaseNative.Status* s)
    {
        s->Available = _available;
        var text = System.Text.Encoding.UTF8.GetBytes(_detail);
        for (var i = 0; i < text.Length && i < ReleaseNative.DetailSize - 1; i++) s->Detail[i] = text[i];
        return 0;
    }

    private bool _joined;
    private readonly ModContext _other;

    // Attack_Player_Ranged_Bow_Shoot (ca6fdde3-8890-42d5-bf3f-1e216a87ceec): a bow and a copper arrow
    private static readonly Guid BowShot = new("ca6fdde3-8890-42d5-bf3f-1e216a87ceec");
    private const uint Bow = 0x6a4f1c2bu, OtherBow = 0x1234abcdu, Arrow = 0x9e01f00du;

    public ReleaseTests()
    {
        Calls.Clear();
        _setRc = 0;
        _detail = "";
        _available = 1;
        ReleaseDispatch.Reset();
        var t = Alloc<ReleaseNative.Table>();
        t->Header = new ServiceHeader { Size = (uint)sizeof(ReleaseNative.Table), Version = 1 };
        t->SetDispatcher = &FakeSet;
        t->GetStatus = &FakeStatus;
        Serve("kiln.combat.release", t, typeof(ReleaseNative), "_t");
        Swap(typeof(ActionSpeedState), nameof(ActionSpeedState.IsJoinedClient), (Func<bool>)(() => _joined));
        _other = HostAccess.CreateContext(new ModInfo("other", "Other", "1.0.0", "."), 79, ".");
    }

    public override void Dispose()
    {
        ReleaseDispatch.Reset();
        base.Dispose();
    }

    // A regular arrow's shot as kiln.combat.release hands it over: the arrow's own projectile, consumed, event #0.
    private static ReleaseNative.Event Shot(uint weapon = Bow, int index = 0, uint flags = ReleaseNative.FlagOwnProjectile |
        ReleaseNative.FlagEventConsumes | ReleaseNative.FlagProjectile | ReleaseNative.FlagIndexKnown, uint skill = 0, float chance = 1f)
    {
        return new ReleaseNative.Event
        {
            Size = (uint)sizeof(ReleaseNative.Event), Flags = flags, Shooter = 1, Weapon = weapon, Ammo = Arrow,
            Sequence = ReleaseEvent.SequenceIdOf(BowShot), RequiredSkill = skill, EventIndex = index, GameCount = 1, Count = 1,
            Spread = ReleaseNative.DefaultSpread, Chance = chance, Consume = 0, SpeedScale = 1f,
        };
    }

    private const uint MultiShot = 0xbd804792u;

    private static void Run(ref ReleaseNative.Event e)
    {
        fixed (ReleaseNative.Event* p = &e) ReleaseDispatch.Run(p);
    }

    [Fact]
    public void A_handler_reads_the_shot()
    {
        var seen = "";
        using var sub = Combat.OnRelease((ref ReleaseEvent e) =>
        {
            Assert.Equal(new EntityId(1), e.Shooter);
            Assert.Equal(new ItemId(Bow), e.Weapon);
            Assert.Equal(new ItemId(Arrow), e.Ammo);
            Assert.Equal(new ItemId(Arrow), e.ShotItem);
            Assert.True(e.IsSequence(BowShot));
            Assert.False(e.IsSequence(Guid.NewGuid()));
            Assert.Equal(0, e.EventIndex);
            Assert.Equal(0u, e.RequiredSkill);
            Assert.False(e.IsSkillGated);
            Assert.Equal(1f, e.Chance);
            Assert.True(e.IsOwnProjectile);
            Assert.True(e.IsProjectile);
            Assert.True(e.EventConsumes);
            Assert.Equal(1, e.GameCount);
            Assert.Equal(1, e.Count);
            Assert.Equal(ReleaseEvent.DefaultSpread, e.Spread);
            Assert.False(e.Consume);
            seen = e.ToString();
        });
        var s = Shot();
        Run(ref s);
        Assert.Contains("game 1, count 1", seen);
        Assert.Equal(1, s.Count);  // nothing changed
        Assert.Equal(["set dispatcher"], Calls);
    }

    [Fact]
    public void The_shot_item_is_the_weapon_without_ammunition()
    {
        var item = ItemId.None;
        using var sub = Combat.OnRelease((ref ReleaseEvent e) => item = e.ShotItem);
        var wand = Shot();
        wand.Ammo = 0;
        Run(ref wand);
        Assert.Equal(new ItemId(Bow), item);
    }

    [Fact]
    public void The_sequence_id_is_the_game_s_FNV_of_the_GUID()
    {
        // FNV-1a-32 over the GUID's 16 bytes in its own (Microsoft) order, as the game's ActionSequenceRegistry keys it
        Assert.Equal(ItemId.FromGuidBytes(BowShot.ToByteArray()).Value, ReleaseEvent.SequenceIdOf(BowShot));
    }

    [Fact]
    public void A_per_weapon_rule_adds_arrows_only_for_that_bow_s_own_arrow()
    {
        using var sub = Combat.OnRelease((ref ReleaseEvent e) =>
        {
            if (e.Weapon != new ItemId(Bow) || !e.IsOwnProjectile || e.IsSkillGated) return;
            e.Count += 2;
            e.Spread = 8f;
        });
        var mine = Shot();
        Run(ref mine);
        Assert.Equal((3, 8f, (byte)0), (mine.Count, mine.Spread, mine.Consume));
        var eternal = Shot(index: 2, flags: ReleaseNative.FlagOwnProjectile | ReleaseNative.FlagProjectile | ReleaseNative.FlagIndexKnown);
        Run(ref eternal);  // an eternal arrow's own event (#2): its shot too
        Assert.Equal(3, eternal.Count);
        var multiShot = Shot(index: 3, skill: MultiShot, chance: 0.2f);  // the Multi Shot skill's extra event: left alone
        Run(ref multiShot);
        Assert.Equal(1, multiShot.Count);
        var other = Shot(OtherBow);
        Run(ref other);
        Assert.Equal(1, other.Count);
        var skill = Shot(flags: ReleaseNative.FlagProjectile | ReleaseNative.FlagIndexKnown);  // a fixed template
        Run(ref skill);
        Assert.Equal(1, skill.Count);
    }

    [Fact]
    public void Count_spread_and_consume_reach_the_record_and_are_clamped()
    {
        var read = (0, 0f);
        using var sub = Combat.OnRelease((ref ReleaseEvent e) =>
        {
            e.Count = -4;
            read.Item1 = e.Count;
            e.Count = 10_000;
            e.Spread = float.NaN;
            read.Item2 = e.Spread;
            e.Spread = float.PositiveInfinity;
            e.Consume = true;
        });
        var s = Shot();
        Run(ref s);
        Assert.Equal(0, read.Item1);
        Assert.Equal(0f, read.Item2);
        Assert.Equal(ReleaseEvent.MaxCount, s.Count);
        Assert.Equal(0f, s.Spread);
        Assert.Equal(1, s.Consume);
        Assert.Equal(1, s.GameCount);  // the game's count stays
    }

    [Fact]
    public void Direction_speed_and_refund_reach_the_record_and_invalid_values_are_the_game_s()
    {
        var mode = 0;
        using var sub = Combat.OnRelease((ref ReleaseEvent e) =>
        {
            Assert.Null(e.Direction);  // the game's aim
            Assert.Equal(1f, e.SpeedScale);
            Assert.False(e.Refund);    // Combat.OnRelease's start: a refused shot stays paid
            switch (mode)
            {
                case 0:
                    e.Direction = new System.Numerics.Vector3(0, 2, 0);
                    e.SpeedScale = 2.5f;
                    e.Refund = true;
                    e.Count = 0;
                    Assert.Equal(new System.Numerics.Vector3(0, 2, 0), e.Direction);  // any length; native makes it a unit
                    Assert.Contains("speed x2.5", e.ToString());
                    break;
                case 1:
                    e.Direction = new System.Numerics.Vector3(float.NaN, 1, 0);
                    e.SpeedScale = float.PositiveInfinity;
                    break;
                case 2:
                    e.Direction = new System.Numerics.Vector3(1e-7f, 0, 0);
                    e.SpeedScale = -1f;  // backwards: a value, not a rule
                    break;
            }
        });
        var s = Shot();
        Run(ref s);
        Assert.Equal((0f, 2f, 0f, 2.5f, (byte)1, 0), (s.DirectionX, s.DirectionY, s.DirectionZ, s.SpeedScale, s.Refund, s.Count));
        mode = 1;
        s = Shot();
        Run(ref s);
        Assert.Equal((0f, 0f, 0f, 1f), (s.DirectionX, s.DirectionY, s.DirectionZ, s.SpeedScale));
        mode = 2;
        s = Shot();
        Run(ref s);
        Assert.Equal((0f, 0f, 0f, -1f), (s.DirectionX, s.DirectionY, s.DirectionZ, s.SpeedScale));
    }

    [Fact]
    public void A_throwing_handler_s_direction_speed_and_refund_are_undone()
    {
        using var good = Combat.OnRelease((ref ReleaseEvent e) => e.SpeedScale = 3f, priority: 10);
        using var bad = Combat.OnRelease((ref ReleaseEvent e) =>
        {
            e.Direction = System.Numerics.Vector3.UnitX;
            e.SpeedScale = 9f;
            e.Refund = true;
            throw new InvalidOperationException("boom");
        });
        var s = Shot();
        Run(ref s);
        Assert.Equal((0f, 0f, 0f, 3f, (byte)0), (s.DirectionX, s.DirectionY, s.DirectionZ, s.SpeedScale, s.Refund));
    }

    [Fact]
    public void Handlers_chain_by_priority_and_each_sees_what_the_one_before_left()
    {
        var order = new List<string>();
        using var low = Combat.OnRelease((ref ReleaseEvent e) =>
        {
            order.Add($"low {e.Count} game {e.GameCount} spread {e.Spread}");
            e.Count += 1;
        }, priority: -5);
        HostAccess.Current = _other;
        using var high = Combat.OnRelease((ref ReleaseEvent e) =>
        {
            order.Add($"high {e.Count}");
            e.Count = 4;
            e.Spread = 12f;
        }, priority: 10);
        using var mid = Combat.OnRelease((ref ReleaseEvent e) => order.Add($"mid {e.Count}"));
        var s = Shot();
        Run(ref s);
        Assert.Equal(["high 1", "mid 4", "low 4 game 1 spread 12"], order);
        Assert.Equal(5, s.Count);
        Assert.Equal(["set dispatcher"], Calls);  // one native dispatcher for every handler
    }

    [Fact]
    public void A_throwing_handler_is_skipped_and_the_chain_goes_on()
    {
        var after = (0, 0f, false);
        using var first = Combat.OnRelease((ref ReleaseEvent e) => e.Count = 2, priority: 2);
        using var bad = Combat.OnRelease((ref ReleaseEvent e) =>
        {
            e.Count = 50;
            e.Spread = 1f;
            e.Consume = true;
            throw new InvalidOperationException("boom");
        }, priority: 1);
        using var good = Combat.OnRelease((ref ReleaseEvent e) => after = (e.Count, e.Spread, e.Consume));
        for (var i = 0; i < 5; i++)
        {
            var s = Shot();
            Run(ref s);
            Assert.Equal(2, s.Count);
        }
        Assert.Equal((2, ReleaseEvent.DefaultSpread, false), after);  // the thrower's changes are undone
        Assert.Equal(3, Backend.Lines.Count(l => l.Contains("OnRelease handler threw", StringComparison.Ordinal)));
    }

    [Fact]
    public void Disposing_the_last_handler_lets_the_native_dispatcher_go()
    {
        var calls = 0;
        var a = Combat.OnRelease((ref ReleaseEvent _) => calls++);
        var b = Combat.OnRelease((ref ReleaseEvent _) => calls++);
        a.Dispose();
        var s = Shot();
        Run(ref s);
        Assert.Equal(1, calls);
        b.Dispose();
        b.Dispose();
        Run(ref s);
        Assert.Equal(1, calls);
        Assert.Equal(["set dispatcher", "set null"], Calls);
        using var c = Combat.OnRelease((ref ReleaseEvent _) => calls++);
        Assert.Equal(["set dispatcher", "set null", "set dispatcher"], Calls);
    }

    [Fact]
    public void A_mod_s_unload_removes_its_handlers()
    {
        var mine = 0;
        var theirs = 0;
        HostAccess.Current = _other;
        _ = Combat.OnRelease((ref ReleaseEvent _) => theirs++);
        HostAccess.Current = Mod;
        using var keep = Combat.OnRelease((ref ReleaseEvent _) => mine++);
        _other.Retire();
        var s = Shot();
        Run(ref s);
        Assert.Equal((1, 0), (mine, theirs));
    }

    [Fact]
    public void A_joined_client_keeps_the_handler_and_installs_nothing()
    {
        _joined = true;
        using var sub = Combat.OnRelease((ref ReleaseEvent _) => { });
        Assert.Empty(Calls);
        Assert.Equal(1, ReleaseDispatch.Count);
    }

    [Fact]
    public void Off_on_this_build_names_the_row_and_the_reason()
    {
        _setRc = ReleaseNative.ErrUnavailable;
        _available = 0;
        _detail = "sigdb combat.release did not resolve on this build (items/ActorSpawnUpdate's spawn sites or its frame slots)";
        var e = Assert.Throws<KilnUnavailableException>(() => Combat.OnRelease((ref ReleaseEvent _) => { }));
        Assert.Equal("combat.release", e.Capability);
        Assert.Contains("ActorSpawnUpdate", e.Message);
        Assert.Equal(0, ReleaseDispatch.Count);
    }

    [Fact]
    public void Without_the_service_the_call_names_the_row()
    {
        Swap(typeof(ReleaseNative), "_t", Box<ReleaseNative.Table>(null));
        Backend.Tables.Remove("kiln.combat.release");
        var e = Assert.Throws<KilnUnavailableException>(() => Combat.OnRelease((ref ReleaseEvent _) => { }));
        Assert.Equal("combat.release", e.Capability);
        Assert.Contains("not loaded", e.Message);
    }

    [Fact]
    public void The_mirrors_are_the_native_sizes()
    {
        Assert.Equal(72, sizeof(ReleaseNative.Event));
        Assert.Equal(248, sizeof(ReleaseNative.Status));
        Assert.Equal(49, (int)Marshal.OffsetOf<ReleaseNative.Event>(nameof(ReleaseNative.Event.Refund)));
        Assert.Equal(56, (int)Marshal.OffsetOf<ReleaseNative.Event>(nameof(ReleaseNative.Event.DirectionX)));
        Assert.Equal(68, (int)Marshal.OffsetOf<ReleaseNative.Event>(nameof(ReleaseNative.Event.SpeedScale)));
        Assert.Equal(64, (int)Marshal.OffsetOf<ReleaseNative.Status>(nameof(ReleaseNative.Status.Turned)));
        Assert.Equal(24, (int)Marshal.OffsetOf<ReleaseNative.Event>(nameof(ReleaseNative.Event.RequiredSkill)));
        Assert.Equal(28, (int)Marshal.OffsetOf<ReleaseNative.Event>(nameof(ReleaseNative.Event.EventIndex)));
        Assert.Equal(36, (int)Marshal.OffsetOf<ReleaseNative.Event>(nameof(ReleaseNative.Event.Count)));
        Assert.Equal(40, (int)Marshal.OffsetOf<ReleaseNative.Event>(nameof(ReleaseNative.Event.Spread)));
        Assert.Equal(44, (int)Marshal.OffsetOf<ReleaseNative.Event>(nameof(ReleaseNative.Event.Chance)));
        Assert.Equal(48, (int)Marshal.OffsetOf<ReleaseNative.Event>(nameof(ReleaseNative.Event.Consume)));
        Assert.Equal(80, (int)Marshal.OffsetOf<ReleaseNative.Status>(nameof(ReleaseNative.Status.Detail)));
        Assert.Equal(255, ReleaseEvent.MaxCount);
    }
}
