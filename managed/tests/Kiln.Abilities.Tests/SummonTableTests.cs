// SPDX-License-Identifier: MIT
using Xunit;

namespace Kiln.AbilitiesTests;

/// <summary>The summon table without a game (0.2.0-dev.32.37): a summon goes with its caster (dead, gone, left), its mod and the
/// world, at its lifetime's end; a cap replaces the oldest or refuses, with what programs reserved in the same step counted; an id the
/// game gave to another entity since is left alone; nothing stays in memory for a summon that is gone. The native in a program and
/// the game's answers are the lab's (mods/tests/summon-lifecycle-test).</summary>
public sealed class SummonTableTests
{
    private sealed class FakeWorld : ISummonWorld
    {
        public long NowMs { get; set; } = 10_000;
        public readonly Dictionary<uint, (bool Dead, Guid Template, long Spawn)> Live = new();
        public readonly List<uint> Destroyed = new();
        private long _spawns;

        public EntityId Add(uint id, bool dead = false)
        {
            Live[id] = (dead, Guid.NewGuid(), ++_spawns);
            return new EntityId(id);
        }

        public bool Exists(EntityId e) => Live.ContainsKey(e.Value);
        public bool Dead(EntityId e) => Live.TryGetValue(e.Value, out var x) && x.Dead;
        public (Guid Template, long? SpawnTime)? Stamp(EntityId e) => Live.TryGetValue(e.Value, out var x) ? (x.Template, x.Spawn) : null;

        public bool Destroy(EntityId e)
        {
            if (!Live.Remove(e.Value)) return false;
            Destroyed.Add(e.Value);
            return true;
        }
    }

    private readonly FakeWorld _w = new();
    private readonly SummonTable _t;
    private readonly EntityId _caster;

    public SummonTableTests()
    {
        _t = new SummonTable(_w);
        _caster = _w.Add(1);
    }

    private void Sweep()
    {
        _w.NowMs += SummonTable.SweepMs;
        _t.Tick();
    }

    private uint Rule(int? max = null, SummonOverflow onMax = SummonOverflow.ReplaceOldest, int count = 1, SummonDespawn with = SummonDespawn.Caster,
        double? lifetime = null, string group = "mod:imps") =>
        _t.AddRule(new SummonRule(group, count, max, onMax, with, lifetime, "mod"));

    // what a program does: asks for room (with a cap), spawns, hands each summon over; the tick thread adds them between steps
    private bool Cast(uint rule, uint impact, params uint[] spawned)
    {
        if (!_t.Room(impact, _caster, rule)) return false;
        foreach (var s in spawned) _t.Queue(_w.Add(s), _caster, rule, impact);
        return true;
    }

    [Fact]
    public void A_tracked_summon_is_counted_for_its_caster_oldest_first_and_can_be_let_go()
    {
        var a = _w.Add(5000);
        var b = _w.Add(5001);
        Assert.True(_t.Track(a, _caster, "g", SummonDespawn.Caster, null, null));
        Assert.True(_t.Track(b, _caster, "g", SummonDespawn.Caster, null, null));
        Assert.False(_t.Track(_caster, _caster, "g", SummonDespawn.Caster, null, null));  // not its own summon
        Assert.False(_t.Track(new EntityId(3), _caster, "g", SummonDespawn.Caster, null, null)); // never a player
        Assert.Equal(2, _t.Count(_caster, "g"));
        Assert.Equal(2, _t.Count(_caster, null));
        Assert.Equal([a, b], _t.Of(_caster, "g"));
        Assert.Equal(_caster, _t.OwnerOf(a));
        Assert.True(_t.Release(a));
        Assert.Equal([b], _t.Of(_caster, null));
        Assert.Equal(EntityId.None, _t.OwnerOf(a));
        Assert.True(_w.Exists(a));  // let go, not destroyed
    }

    [Fact]
    public void Summons_go_when_their_caster_leaves_and_never_ones_are_let_go()
    {
        var rule = Rule();
        var never = Rule(with: SummonDespawn.Never, group: "mod:pets");
        Cast(rule, 7, 5000, 5001);
        Cast(never, 8, 6000);
        _t.Tick();
        Assert.Equal(3, _t.Tracked);
        Assert.Equal(2, _t.OwnerLeft(_caster));
        Assert.Equal([5000u, 5001u], _w.Destroyed);
        Assert.True(_w.Exists(new EntityId(6000)));
        Assert.Equal(0, _t.Tracked);
    }

    [Fact]
    public void Summons_go_when_their_caster_dies_or_is_gone_at_the_next_sweep()
    {
        var rule = Rule();
        Cast(rule, 7, 5000);
        _t.Tick();
        Sweep();
        Assert.Empty(_w.Destroyed);
        _w.Live[1] = _w.Live[1] with { Dead = true };  // the game's dead state
        Sweep();
        Assert.Equal([5000u], _w.Destroyed);

        var other = _w.Add(2);
        _t.Track(_w.Add(5001), other, "g", SummonDespawn.Caster, null, null);
        _w.Live.Remove(2);                              // the caster entity is gone
        Sweep();
        Assert.Equal([5000u, 5001u], _w.Destroyed);
        Assert.Equal(0, _t.Tracked);
    }

    [Fact]
    public void A_cap_that_replaces_keeps_the_newest()
    {
        var rule = Rule(max: 2);
        Cast(rule, 7, 5000);
        Cast(rule, 8, 5001);
        Cast(rule, 9, 5002);  // replaceOldest always summons
        _t.Tick();
        Assert.Equal([5000u], _w.Destroyed);
        Assert.Equal([new EntityId(5001), new EntityId(5002)], _t.Of(_caster, "mod:imps"));
    }

    [Fact]
    public void A_cap_that_refuses_counts_what_programs_reserved_in_the_same_step()
    {
        var rule = Rule(max: 2, onMax: SummonOverflow.Refuse);
        Assert.True(_t.Room(7, _caster, rule));
        Assert.True(_t.Room(8, _caster, rule));
        Assert.False(_t.Room(9, _caster, rule));  // two reserved, none tracked yet: the third does not fit
        _t.Queue(_w.Add(5000), _caster, rule, 7);
        _t.Queue(_w.Add(5001), _caster, rule, 8);
        _t.Tick();
        Assert.Equal(2, _t.Count(_caster, "mod:imps"));
        Assert.False(Cast(rule, 10, 5002));
        Assert.Empty(_w.Destroyed);                // the ones there stay
        _w.Destroy(new EntityId(5000));             // one dies
        Sweep();
        Assert.True(Cast(rule, 11, 5003));          // room again
    }

    [Fact]
    public void A_reservation_that_is_never_tracked_lets_go_and_a_failed_spawn_frees_it_at_once()
    {
        var rule = Rule(max: 1, onMax: SummonOverflow.Refuse);
        Assert.True(_t.Room(7, _caster, rule));
        Assert.False(_t.Room(8, _caster, rule));
        _w.NowMs += SummonTable.ReservationMs + 1;  // the instance stopped between its check and its spawn
        Assert.True(_t.Room(9, _caster, rule));
        _t.Queue(EntityId.None, _caster, rule, 9);  // the spawn failed: none
        _t.Tick();
        Assert.Equal(0, _t.Count(_caster, null));
        Assert.True(_t.Room(10, _caster, rule));
    }

    [Fact]
    public void A_refusing_cap_counts_a_cast_s_whole_count()
    {
        var rule = Rule(max: 3, onMax: SummonOverflow.Refuse, count: 2);
        Assert.True(Cast(rule, 7, 5000, 5001));
        _t.Tick();
        Assert.False(Cast(rule, 8, 5002, 5003));  // 2 + 2 > 3
        Assert.Equal(2, _t.Count(_caster, null));
    }

    [Fact]
    public void A_lifetime_ends_at_a_sweep()
    {
        var rule = Rule(lifetime: 1.0);
        Cast(rule, 7, 5000);
        _t.Tick();
        Sweep();
        Assert.Empty(_w.Destroyed);
        _w.NowMs += 1000;
        Sweep();
        Assert.Equal([5000u], _w.Destroyed);
        Assert.Equal(0, _t.Tracked);
    }

    [Fact]
    public void A_summon_that_is_gone_is_forgotten_and_a_reused_id_is_left_alone()
    {
        var rule = Rule();
        Cast(rule, 7, 5000, 5001);
        _t.Tick();
        _w.Destroy(new EntityId(5000));
        _w.Destroyed.Clear();
        Sweep();
        Assert.Equal(1, _t.Tracked);                 // gone: no entry left
        _w.Live.Remove(5001);
        _w.Add(5001);                                 // the game gave 5001 to another entity before the sweep saw it
        Assert.Equal(0, _t.OwnerLeft(_caster));
        Assert.Empty(_w.Destroyed);
        Assert.True(_w.Exists(new EntityId(5001)));
    }

    [Fact]
    public void A_mod_s_unload_and_the_world_s_end_take_their_summons()
    {
        var rule = Rule();
        Cast(rule, 7, 5000);
        _t.Track(_w.Add(5001), _caster, "other", SummonDespawn.Caster, null, "other-mod");
        _t.Tick();
        Assert.Equal(1, _t.ModEnded("mod"));
        Assert.Null(_t.RuleOf(rule));                // its rules go with it
        Assert.Equal([5000u], _w.Destroyed);
        Assert.Equal(1, _t.WorldEnded());
        Assert.Equal([5000u, 5001u], _w.Destroyed);
        Assert.False(_t.HasWork);
    }

    [Fact]
    public void Despawn_by_name_takes_a_group_or_all_never_ones_too()
    {
        _t.Track(_w.Add(5000), _caster, "a", SummonDespawn.Never, null, null);
        _t.Track(_w.Add(5001), _caster, "b", SummonDespawn.Caster, null, null);
        Assert.Equal(1, _t.Despawn(_caster, "a"));
        Assert.Equal(1, _t.Despawn(_caster, null));
        Assert.Equal([5000u, 5001u], _w.Destroyed);
    }

    [Fact]
    public void MakeRoom_replaces_or_refuses_for_a_mod_s_own_summons()
    {
        _t.Track(_w.Add(5000), _caster, "g", SummonDespawn.Caster, null, null);
        _t.Track(_w.Add(5001), _caster, "g", SummonDespawn.Caster, null, null);
        Assert.False(_t.MakeRoom(_caster, "g", 2, 1, SummonOverflow.Refuse));
        Assert.True(_t.MakeRoom(_caster, "g", 3, 1, SummonOverflow.Refuse));
        Assert.True(_t.MakeRoom(_caster, "g", 2, 1, SummonOverflow.ReplaceOldest));
        Assert.Equal([5000u], _w.Destroyed);
        Assert.Equal([new EntityId(5001)], _t.Of(_caster, "g"));
    }

    [Fact]
    public void A_tracked_program_summon_goes_to_the_rule_s_hook_once()
    {
        var seen = new List<(EntityId, string)>();
        _t.OnTracked = (e, r) => seen.Add((e, r.Group));
        var rule = _t.AddRule(new SummonRule("mod:allies", 1, null, SummonOverflow.ReplaceOldest, SummonDespawn.Never, null, "mod", NoLoot: true));
        Cast(rule, 7, 5000);
        _t.Queue(EntityId.None, _caster, rule, 8);  // a failed spawn: no hook
        _t.Tick();
        Assert.Equal([(new EntityId(5000), "mod:allies")], seen);
        Assert.True(_t.RuleOf(rule)!.NoLoot);
    }

    [Fact]
    public void The_native_is_Kiln_s_own_and_typed()
    {
        Assert.Equal("kiln.Summon", SummonRuntime.NativeName);
        Assert.Contains("kiln.Summon", Abilities.Natives.KilnOwned);
        Assert.Equal(0xd7289858u, AbilitiesNative.Fnv(SummonRuntime.NativeName));
        Assert.Equal(["uint32", "ecs.EntityId", "ecs.EntityId", "uint32"], SummonRuntime.NativeArgs.Select(a => a.Type));
        Assert.True(SummonRuntime.NativeArgs[2].Optional);
    }
}
