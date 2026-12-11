// SPDX-License-Identifier: MIT
// K5 and K6 (0.2.0-dev.32.37): a status's absorb shield and its controls. The status program signals its holder when it starts and ends; Kiln keeps a shield's pool
// per holder and takes each hit's damage from it first (EntityHurtEvent); a root is move-speed -1; a stun holds a creature still.
using Xunit;

namespace Kiln.BlockTests;

public sealed class StatusControlsTests
{
    private static ModBlocks NewMod() => ItemCompileGoldenTests.NewMod();

    private static ImpactSignalEvent Signal(uint tag, EntityId holder) =>
        new(new ImpactRef(1, 2, new EntityId(3000), holder), tag, 0, 0, BitConverter.GetBytes(holder.Value), 1);

    private static EntityHurtEvent Hit(EntityId target, int amount) => new(target, new EntityId(4000), EntityId.None, amount, 100, 100, false);

    [Fact]
    public void A_shield_takes_hits_until_its_pool_is_used_up_and_ends_with_its_status()
    {
        var tag = StatusControls.TagOf("controls-test", "shield-a");
        StatusControls.Add(tag, new StatusControls.Spec("controls-test", "shield-a", 30, null, null, false));
        var holder = new EntityId(2001);
        StatusControls.OnSignal(Signal(tag, holder));
        Assert.Equal(30, StatusControls.HeldOf(holder, tag)!.Pool);

        var first = Hit(holder, 20);
        StatusControls.OnHurt(first);
        Assert.Equal(0, first.Amount);
        Assert.Equal(10, StatusControls.HeldOf(holder, tag)!.Pool);

        var second = Hit(holder, 25);
        StatusControls.OnHurt(second);
        Assert.Equal(15, second.Amount);
        Assert.Equal(0, StatusControls.HeldOf(holder, tag)!.Pool);

        var other = Hit(new EntityId(2002), 9);   // someone without it
        StatusControls.OnHurt(other);
        Assert.Equal(9, other.Amount);

        StatusControls.OnSignal(Signal(tag | StatusControls.EndBit, holder));
        Assert.Null(StatusControls.HeldOf(holder, tag));
        var after = Hit(holder, 5);
        StatusControls.OnHurt(after);
        Assert.Equal(5, after.Amount);
        StatusControls.Forget("controls-test");
    }

    [Fact]
    public void A_new_start_fills_the_pool_again_and_forgetting_the_mod_lets_go()
    {
        var tag = StatusControls.TagOf("controls-test2", "shield-b");
        StatusControls.Add(tag, new StatusControls.Spec("controls-test2", "shield-b", 10, null, null, false));
        var holder = new EntityId(2003);
        StatusControls.OnSignal(Signal(tag, holder));
        StatusControls.OnHurt(Hit(holder, 8));
        Assert.Equal(2, StatusControls.HeldOf(holder, tag)!.Pool);
        StatusControls.OnSignal(Signal(tag, holder));
        Assert.Equal(10, StatusControls.HeldOf(holder, tag)!.Pool);
        StatusControls.Forget("controls-test2");
        Assert.Null(StatusControls.HeldOf(holder, tag));
        Assert.Null(StatusControls.SpecOf(tag));
    }

    // the seams of a stun, as a test sets them: holds counted, no game
    private sealed class FakeHolds : IDisposable
    {
        public readonly List<ulong> Taken = [], Let = [];
        public readonly HashSet<uint> Gone = [];
        private ulong _next = 100;
        private readonly Func<EntityId, StatusControls.Spec, ControlLeaseId?> _acquire = StatusControls.Acquire;
        private readonly Action<ControlLeaseId> _release = StatusControls.Release;
        private readonly Action<EntityId, StatusControls.Spec> _longStun = StatusControls.LongStun;
        private readonly Func<EntityId, bool> _inWorld = StatusControls.InWorld;

        public FakeHolds()
        {
            StatusControls.Acquire = (_, _) => { var l = new ControlLeaseId(++_next); Taken.Add(l.Value); return l; };
            StatusControls.Release = l => Let.Add(l.Value);
            StatusControls.LongStun = (_, _) => { };
            StatusControls.InWorld = e => !Gone.Contains(e.Value);
        }

        public void Dispose()
        {
            StatusControls.Acquire = _acquire;
            StatusControls.Release = _release;
            StatusControls.LongStun = _longStun;
            StatusControls.InWorld = _inWorld;
        }
    }

    [Fact]
    public void Two_stuns_share_one_hold_until_the_last_ends()
    {
        using var f = new FakeHolds();
        var a = StatusControls.TagOf("controls-stun", "daze");
        var b = StatusControls.TagOf("controls-stun", "freeze");
        StatusControls.Add(a, new StatusControls.Spec("controls-stun", "daze", null, null, null, true));
        StatusControls.Add(b, new StatusControls.Spec("controls-stun", "freeze", null, null, null, true));
        var vukah = new EntityId(5001);
        StatusControls.OnSignal(Signal(a, vukah));
        StatusControls.OnSignal(Signal(b, vukah));
        Assert.Single(f.Taken);
        StatusControls.OnSignal(Signal(a | StatusControls.EndBit, vukah));
        Assert.Empty(f.Let);                                   // the freeze still runs
        Assert.NotNull(StatusControls.HoldOf(vukah));
        StatusControls.OnSignal(Signal(b | StatusControls.EndBit, vukah));
        Assert.Equal(f.Taken, f.Let);                          // the last one lets go
        Assert.Null(StatusControls.HoldOf(vukah));
        // a player is never held: the status roots it
        StatusControls.OnSignal(Signal(a, new EntityId(3)));
        Assert.Single(f.Taken);
        StatusControls.Forget("controls-stun");
    }

    [Fact]
    public void A_holder_that_dies_or_is_gone_is_let_go_and_its_id_starts_clean()
    {
        using var f = new FakeHolds();
        var stun = StatusControls.TagOf("controls-gone", "daze");
        var ward = StatusControls.TagOf("controls-gone", "ward");
        StatusControls.Add(stun, new StatusControls.Spec("controls-gone", "daze", null, null, null, true));
        StatusControls.Add(ward, new StatusControls.Spec("controls-gone", "ward", 50, null, null, false));
        var dies = new EntityId(5002);
        StatusControls.OnSignal(Signal(stun, dies));
        StatusControls.OnSignal(Signal(ward, dies));
        StatusControls.Drop(dies);                             // EntityDeathEvent, PlayerLeftEvent: no end signal may come
        Assert.Equal(f.Taken, f.Let);
        Assert.Null(StatusControls.HeldOf(dies, ward));
        var reused = Hit(dies, 10);                            // the id of something new
        StatusControls.OnHurt(reused);
        Assert.Equal(10, reused.Amount);

        var unloads = new EntityId(5003);
        StatusControls.OnSignal(Signal(stun, unloads));
        f.Gone.Add(unloads.Value);
        StatusControls.Prune();
        Assert.Equal(f.Taken, f.Let);
        Assert.Null(StatusControls.HeldOf(unloads, stun));
        StatusControls.Forget("controls-gone");
    }

    // Micro-benchmark (0.2.0-dev.32.37, "kiln blocks statuses took 1510 ms in Pre" on the owner's hosted world ~10 s after False Life and
    // Faerie Fire casts). That stall ended within 1 ms of a 1.6 s state.json write on another thread (wineserver under Wine, not this
    // code), but the runtime walked every holder of every status for each hit, each death and each holder's check: 5000 holders
    // and a prune of all of them was 25M steps. Per holder now: a hit, a death and a check look at that holder's statuses only.
    [Fact]
    public void Many_holders_cost_a_hit_a_death_and_a_prune_little()
    {
        const int holders = 5000;
        var shield = StatusControls.TagOf("controls-bench", "shield");
        var debuff = StatusControls.TagOf("controls-bench", "debuff-stun");
        StatusControls.Add(shield, new StatusControls.Spec("controls-bench", "shield", 1_000_000, null, null, false));
        StatusControls.Add(debuff, new StatusControls.Spec("controls-bench", "debuff-stun", null, null, null, true));
        using var holds = new FakeHolds();
        try
        {
            for (uint i = 0; i < holders; i++)
            {
                StatusControls.OnSignal(Signal(shield, new EntityId(50_000 + i)));
                if (i % 2 == 0) StatusControls.OnSignal(Signal(debuff, new EntityId(50_000 + i)));
            }
            var sw = System.Diagnostics.Stopwatch.StartNew();
            for (var n = 0; n < 20_000; n++)
            {
                var hit = Hit(new EntityId(50_000 + (uint)(n * 7919 % holders)), 3);
                StatusControls.OnHurt(hit);
                Assert.Equal(0, hit.Amount);
            }
            var hits = sw.Elapsed.TotalMilliseconds;
            sw.Restart();
            for (uint i = 0; i < holders / 2; i++) StatusControls.Drop(new EntityId(50_000 + i));       // deaths
            for (uint i = holders / 2; i < holders; i++) holds.Gone.Add(50_000 + i);                     // the rest despawned
            StatusControls.Prune();
            var drops = sw.Elapsed.TotalMilliseconds;
            Assert.True(hits < 250, $"20000 hits on 5000 holders took {hits:F0} ms");
            Assert.True(drops < 250, $"2500 deaths and a prune of 2500 gone holders took {drops:F0} ms");
            for (uint i = 0; i < holders; i += 499) Assert.Null(StatusControls.HeldOf(new EntityId(50_000 + i), shield));
            Assert.Equal(holds.Taken.Count, holds.Let.Count);  // every stun's hold was let go with its holder
        }
        finally
        {
            StatusControls.Forget("controls-bench");
        }
    }

    [Fact]
    public void Shields_take_a_hit_in_the_order_they_started()
    {
        var first = StatusControls.TagOf("controls-order", "zz-first");
        var second = StatusControls.TagOf("controls-order", "aa-second");
        StatusControls.Add(first, new StatusControls.Spec("controls-order", "zz-first", 10, null, null, false));
        StatusControls.Add(second, new StatusControls.Spec("controls-order", "aa-second", 10, null, null, false));
        var holder = new EntityId(5004);
        StatusControls.OnSignal(Signal(first, holder));
        StatusControls.OnSignal(Signal(second, holder));
        var hit = Hit(holder, 15);
        StatusControls.OnHurt(hit);
        Assert.Equal(0, hit.Amount);
        Assert.Equal(0, StatusControls.HeldOf(holder, first)!.Pool);
        Assert.Equal(5, StatusControls.HeldOf(holder, second)!.Pool);
        StatusControls.Forget("controls-order");
    }

    [Fact]
    public void A_cancelled_hit_takes_nothing_from_a_shield()
    {
        var tag = StatusControls.TagOf("controls-cancel", "ward");
        StatusControls.Add(tag, new StatusControls.Spec("controls-cancel", "ward", 10, null, null, false));
        var holder = new EntityId(5005);
        StatusControls.OnSignal(Signal(tag, holder));
        var hit = Hit(holder, 4);
        hit.Cancel();                                           // a handler before it (the shield runs at EventPriority.Lowest) cancelled it
        StatusControls.OnHurt(hit);
        Assert.Equal(10, StatusControls.HeldOf(holder, tag)!.Pool);
        StatusControls.Forget("controls-cancel");
    }

    [Fact]
    public void A_shield_of_some_types_takes_only_their_share()
    {
        var parts = new DamageVector([0.5f, 0, 0, 0.5f]);   // half cut, half fire
        var byType = DamageAmounts.Scale(parts, 40);
        Assert.Equal(20, StatusControls.Takes(byType, 40, [DamageType.Fire]));
        Assert.Equal(40, StatusControls.Takes(byType, 40, [DamageType.Fire, DamageType.Cut]));
        Assert.Equal(0, StatusControls.Takes(byType, 40, [DamageType.Ice]));
        Assert.Equal(40, StatusControls.Takes(byType, 40, null));
    }

    [Fact]
    public void Tags_are_stable_and_never_shared()
    {
        var a = StatusControls.TagOf("controls-test3", "x");
        Assert.Equal(a, StatusControls.TagOf("controls-test3", "x"));
        Assert.NotEqual(a, StatusControls.TagOf("controls-test3", "y"));
        Assert.Equal(StatusControls.TagBit, a & 0xFFFF0000);
        Assert.Equal(0u, a & StatusControls.EndBit);
    }

    private static string Listing(ModBlocks mod, string key) => mod.Programs.Values.Single(p => p.Key == key).Listing;

    [Fact]
    public void A_shield_status_signals_its_start_and_end_and_has_an_onAbsorb_program()
    {
        var mod = NewMod();
        Compiler.Lower(mod, "ward", BlockJson.Parse<StatusBlock>(
            """{ "name": "Ward", "seconds": 10, "absorbs": { "amount": 50, "types": ["fire", "fog"], "onAbsorb": [ { "damage": { "fire": 5 } } ] } }"""));
        var status = Listing(mod, "ward.status");
        Assert.Contains("statusStarted", status);
        Assert.Contains("statusEnded", status);
        Assert.Contains("applyDamage", Listing(mod, "ward.absorb"));
    }

    [Fact]
    public void Root_and_stun_take_move_speed_and_a_stun_signals()
    {
        var mod = NewMod();
        Compiler.Lower(mod, "snare", new StatusBlock { Name = "Snare", Seconds = 3, Controls = StatusControl.Root });
        Assert.Contains("applyAttributeValue", Listing(mod, "snare.status"));
        Assert.DoesNotContain("statusStarted", Listing(mod, "snare.status"));
        Compiler.Lower(mod, "daze", BlockJson.Parse<StatusBlock>("""{ "name": "Daze", "seconds": 2, "controls": "stun" }"""));
        Assert.Contains("statusStarted", Listing(mod, "daze.status"));
        Assert.Contains("applyAttributeValue", Listing(mod, "daze.status"));
        var e = Assert.Throws<BlockError>(() => Compiler.Lower(mod, "both", new StatusBlock { Name = "B", Seconds = 1, Controls = StatusControl.Root, Modifies = { [Stat.MoveSpeed] = -0.5 } }));
        Assert.Contains("controls", e.Message);
    }

    [Theory]
    [InlineData("""{ "name": "W", "seconds": 1, "absorbs": { "amount": 0 } }""", "absorbs.amount")]
    [InlineData("""{ "name": "W", "seconds": 1, "absorbs": { "amount": 5, "types": [] } }""", "absorbs.types")]
    public void Shield_mistakes_are_refused_by_field(string json, string field)
    {
        var e = Assert.Throws<BlockError>(() => Compiler.Lower(NewMod(), "w", BlockJson.Parse<StatusBlock>(json)));
        Assert.Contains(field, e.Message);
    }

    [Fact]
    public void Long_stun_and_the_other_reactions_are_flinches()
    {
        Assert.Equal((int)HitReaction.LongStun, (int)Flinch.LongStun);
        Assert.Equal((int)HitReaction.TrapStun, (int)Flinch.TrapStun);
        Assert.Equal((int)HitReaction.ThrowIntoAir, (int)Flinch.ThrowIntoAir);
        Assert.Equal((int)HitReaction.Boss, (int)Flinch.Boss);
        Assert.Equal(Flinch.LongStun, BlockJson.Parse<EffectBlock>("""{ "flinch": "longStun" }""").Flinch);
    }
}
