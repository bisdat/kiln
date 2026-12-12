// SPDX-License-Identifier: MIT
using System.Buffers.Binary;
using System.Numerics;
using Xunit;

namespace Kiln.AbilitiesTests;

/// <summary>kiln.AimPoint's cache without a game (0.2.0-dev.32.37): which answer a call gets from what Pre cast, how old an
/// answer may be, the ranges kept, and the WorldTransform the native writes. The rays and the native in a program are the
/// lab's (mods/tests/aim-effects-test).</summary>
[Collection("aim cache")]
public sealed class AimCacheTests : IDisposable
{
    private long _now = 100_000;

    public AimCacheTests()
    {
        AimCache.Reset();
        AimCache.Clock = () => _now;
    }

    public void Dispose()
    {
        AimCache.Clock = null;
        AimCache.Reset();
    }

    private static readonly WorldPosition Chest = new(0, 11.5, 0);

    private AimEntry Entry(WorldPosition? surface, double distance, params (float Range, WorldPosition? Ground)[] ground) =>
        new(_now, 7, Chest, 30f, 50, surface, distance, ground.ToDictionary(g => g.Range, g => g.Ground));

    [Fact]
    public void A_surface_within_the_range_is_the_answer_and_faces_from_the_chest()
    {
        var e = Entry(new WorldPosition(10, 10, 0), 12);
        var a = AimCache.Answer(e, 20, _now);
        Assert.NotNull(a);
        Assert.Equal(new WorldPosition(10, 10, 0), a!.Value.Point);
        Assert.Equal(MathF.PI / 2, a.Value.Yaw, 4);  // +X
    }

    [Fact]
    public void Beyond_the_surface_a_shorter_range_takes_its_ground()
    {
        var e = Entry(new WorldPosition(0, 0, 40), 40, (20f, new WorldPosition(0, 2, 20)));
        Assert.Equal(new WorldPosition(0, 2, 20), AimCache.Answer(e, 20, _now)!.Value.Point);
        Assert.Equal(new WorldPosition(0, 0, 40), AimCache.Answer(e, 50, _now)!.Value.Point);
        // a range Pre did not cast: no answer yet
        Assert.Null(AimCache.Answer(e, 30, _now));
        // ground none (air): no answer
        Assert.Null(AimCache.Answer(Entry(null, double.PositiveInfinity, (50f, null)), 50, _now));
    }

    [Fact]
    public void An_old_entry_is_no_answer()
    {
        var e = Entry(new WorldPosition(1, 1, 1), 3);
        Assert.NotNull(AimCache.Answer(e, 50, _now + AimCache.MaxAgeMs));
        Assert.Null(AimCache.Answer(e, 50, _now + AimCache.MaxAgeMs + 1));
        Assert.Null(AimCache.Answer(null, 50, _now));
    }

    [Fact]
    public void Ranges_round_up_to_half_a_metre_and_the_last_twelve_are_kept()
    {
        Assert.Equal(20f, AimCache.Key(19.6f));
        Assert.Equal(20.5f, AimCache.Key(20.01f));
        Assert.Equal(0.5f, AimCache.Key(0.1f));
        Assert.Equal(200f, AimCache.Key(5000));
        Assert.Equal(AimCache.DefaultRange, AimCache.Key(float.NaN));
        Assert.Equal(AimCache.DefaultRange, AimCache.Key(0));
        for (var i = 1; i <= 14; i++)
        {
            _now += 10;
            AimCache.Want(i * 10);
        }
        Assert.Equal(Enumerable.Range(3, 12).Select(i => i * 10f), AimCache.WantedRanges.Order());
        Assert.True(AimCache.Demand);
    }

    [Fact]
    public void A_call_makes_its_player_hot_and_its_range_wanted()
    {
        Assert.False(AimCache.Demand);
        AimCache.Touch(3, 33);
        Assert.True(AimCache.Demand);
        Assert.Contains(33f, AimCache.WantedRanges);
    }

    [Fact]
    public void The_transform_is_the_games_WorldTransform()
    {
        var t = new byte[56];
        Assert.True(AimCache.WriteTransform(t, new WorldPosition(1.5, -2, 3.25), MathF.PI / 2));
        Assert.Equal((long)(1.5 * 4294967296.0), BinaryPrimitives.ReadInt64LittleEndian(t));
        Assert.Equal((long)(-2 * 4294967296.0), BinaryPrimitives.ReadInt64LittleEndian(t.AsSpan(8)));
        Assert.Equal((long)(3.25 * 4294967296.0), BinaryPrimitives.ReadInt64LittleEndian(t.AsSpan(16)));
        var q = new Quaternion(BitConverter.ToSingle(t, 24), BitConverter.ToSingle(t, 28), BitConverter.ToSingle(t, 32), BitConverter.ToSingle(t, 36));
        var forward = Vector3.Transform(Vector3.UnitZ, q);
        Assert.Equal(1f, forward.X, 4);  // a yaw of 90 degrees turns the game's forward +Z to +X
        Assert.Equal(0f, forward.Z, 4);
        Assert.Equal([1f, 1f, 1f], new[] { BitConverter.ToSingle(t, 40), BitConverter.ToSingle(t, 44), BitConverter.ToSingle(t, 48) });
        Assert.False(AimCache.WriteTransform(new byte[12], default, 0));
    }

    [Fact]
    public void The_entry_put_is_the_entry_read()
    {
        var e = Entry(new WorldPosition(1, 1, 1), 2);
        AimCache.Put(9, e);
        Assert.Same(e, AimCache.EntryOf(9));
        Assert.Null(AimCache.EntryOf(10));
    }

    [Fact]
    public void Ranges_a_program_computes_stay_at_the_most_kept()
    {
        // 0.2.0-dev.32.37 review: Touch added every new range; past MaxRanges one player's rays no longer fit the step's 12
        for (var r = 1; r <= 20; r++)
        {
            _now += 1;
            AimCache.Touch(7, r * 3);
        }
        Assert.Equal(AimCache.MaxRanges, AimCache.WantedRanges.Count);
        Assert.Contains(60f, AimCache.WantedRanges);  // the ones asked for last stay
        _now += 1;
        AimCache.Touch(7, 51);                          // in use again: kept while four new ones come
        for (var r = 70; r < 73; r++)
        {
            _now += 1;
            AimCache.Touch(7, r);
        }
        Assert.Contains(51f, AimCache.WantedRanges);
        Assert.True(1 + AimCache.MaxPlayerRanges <= AimCache.RaysPerStep);
    }

    [Fact]
    public void A_player_is_cast_at_its_own_ranges_first_then_the_wanted_ones()
    {
        // More Spells review (teleport-blink lane): four ranges for all mods were too few; each player gets its own six
        foreach (var r in new[] { 20f, 35f, 40f, 60f })
        {
            _now += 1;
            AimCache.Want(r);
        }
        Assert.Equal([20f, 35f, 40f, 60f], AimCache.RangesFor(5));  // no call yet: what blocks want
        for (var r = 1; r <= 8; r++)
        {
            _now += 1;
            AimCache.Touch(6, 100 + r);
        }
        var six = AimCache.RangesFor(6);
        Assert.Equal(AimCache.MaxPlayerRanges, six.Length);
        Assert.Equal([103f, 104f, 105f, 106f, 107f, 108f], six);    // its own calls' last six
        var five = AimCache.RangesFor(5);                           // another player's calls only fill what is left
        Assert.Equal(AimCache.MaxPlayerRanges, five.Length);
        Assert.Subset(five.ToHashSet(), new HashSet<float> { 20f, 35f, 40f, 60f });
        _now += 1;
        AimCache.Touch(5, 25);
        five = AimCache.RangesFor(5);
        Assert.Subset(five.ToHashSet(), new HashSet<float> { 20f, 25f, 35f, 40f, 60f });
        Assert.Equal(five.Order(), five);                           // shortest first: the view ray is cast at the last
    }

    [Fact]
    public void A_ground_aim_ends_in_the_air_at_the_rays_end()
    {
        var e = new AimEntry(_now, 1, new WorldPosition(0, 1.5, 0), 0, 40, null, double.PositiveInfinity,
            new Dictionary<float, WorldPosition?> { [40f] = new WorldPosition(0, -30, 40) }) { RayStart = new WorldPosition(0, 1.5, 0), Direction = Vector3.UnitZ };
        AimCache.Put(12, e);
        Assert.Equal(new WorldPosition(0, 1.5, 40), AimCache.GroundAimEnd(12, 40));
        Assert.Null(AimCache.GroundAimEnd(12, 20));                              // that range was not cast
        AimCache.Put(13, e with { Surface = new WorldPosition(0, 1.5, 10), SurfaceDistance = 10 });
        Assert.Null(AimCache.GroundAimEnd(13, 40));                              // on a surface: no drop
        _now += AimCache.MaxAgeMs + 1;
        Assert.Null(AimCache.GroundAimEnd(12, 40));                              // too old
    }

    [Fact]
    public void Hot_players_past_the_budget_are_cast_in_turn()
    {
        // five hot players, two fit a step: every one is cast within three steps
        var seen = new HashSet<int>();
        var start = 0;
        for (var step = 0; step < 3; step++)
        {
            var (picks, next) = AimCache.Turn(5, start, 2);
            Assert.True(picks.Count <= 2);
            seen.UnionWith(picks);
            start = next;
        }
        Assert.Equal(5, seen.Count);
        var all = AimCache.Turn(3, 1, 5);                // all fit: every one, and the next step from the first again
        Assert.Equal([1, 2, 0], all.Picks);
        Assert.Equal(0, all.Next);
        Assert.Empty(AimCache.Turn(0, 4, 2).Picks);
        Assert.Equal([4, 0], AimCache.Turn(5, 4, 2).Picks);
    }

    [Fact]
    public void Players_who_have_not_asked_keep_a_turn_while_hot_players_fill_the_budget()
    {
        var per = 1 + AimCache.MaxPlayerRanges;
        Assert.Equal(AimCache.RaysPerStep / per, AimCache.HotRoom(AimCache.RaysPerStep, 0));     // no one waiting: all it fits
        Assert.Equal(AimCache.RaysPerStep / per - 1, AimCache.HotRoom(AimCache.RaysPerStep, 3)); // one left for a cold player
        Assert.True(AimCache.RaysPerStep - AimCache.HotRoom(AimCache.RaysPerStep, 3) * per >= per);
        Assert.Equal(1, AimCache.HotRoom(per, 5));                                               // one fits: the hot one keeps it
        Assert.Equal(0, AimCache.HotRoom(per - 1, 0));
        Assert.Equal(0, AimCache.HotRoom(-3, 2));
    }

    [Fact]
    public void An_entry_of_a_player_who_moved_far_is_stale()
    {
        var e = Entry(new WorldPosition(10, 10, 0), 12);  // cast from the chest at (0, 11.5, 0): standing at (0, 10, 0)
        Assert.False(AimCache.Drifted(e, new WorldPosition(0, 10, 0)));
        Assert.False(AimCache.Drifted(e, new WorldPosition(6, 10, 0)));   // a sprint's second
        Assert.True(AimCache.Drifted(e, new WorldPosition(40, 10, 0)));   // a teleport
        Assert.True(AimCache.Drifted(e, new WorldPosition(0, 30, 0)));    // a respawn far up
    }

    [Fact]
    public void No_mod_registers_or_declares_a_kiln_native_or_its_hash()
    {
        // 0.2.0-dev.32.37 review: "spoof.XxHpgN7" has kiln.AimPoint's FNV-1a-32; registered first, it would answer Kiln's calls
        Assert.Equal(AbilitiesNative.Fnv("kiln.AimPoint"), AbilitiesNative.Fnv("spoof.XxHpgN7"));
        Assert.Contains("kiln.AimPoint", Abilities.Natives.KilnOwned);
        Assert.Throws<ArgumentException>(() => Abilities.Natives.RefuseKilnOwned("spoof.XxHpgN7", "name"));
        Assert.Throws<ArgumentException>(() => Abilities.Natives.RefuseKilnOwned("kiln.AimPoint", "name"));
        Assert.Throws<ArgumentException>(() => Abilities.Natives.RefuseKilnOwned("kiln.Other", "name"));
        Abilities.Natives.RefuseKilnOwned("spoof.Fine", "name");
        // refused before anything reaches the core: the public declarations too
        Assert.Throws<ArgumentException>(() => Abilities.Natives.DeclareTyped("kiln.AimPoint", new NativeArg("any")));
        Assert.Throws<ArgumentException>(() => Abilities.Natives.DeclareTyped("spoof.XxHpgN7", new NativeArg("any")));
        Assert.Throws<ArgumentException>(() => Abilities.Natives.Declare("spoof.XxHpgN7", 4));
    }

    // The native's work on a program's variables (was Kiln.Blocks.Tests' AimNativeDispatchTests, which called it through a fake
    // kiln.types backend: review 12-11, the Windows test host stopped part way through with it). NativeCall's reads and writes
    // are NativesSyncTests'; the core's call is the lab's (mods/tests/aim-effects-test).
    private AimEntry At(WorldPosition? surface, double distance) =>
        new(_now, 1, new WorldPosition(0, 1.5, 0), 0, 50, surface, distance, new Dictionary<float, WorldPosition?>());

    [Fact]
    public void A_known_aim_is_written_and_answers_1()
    {
        AimCache.Put(7, At(new WorldPosition(3, 0.5, 4), 5));
        var point = new byte[56];
        var position = new byte[12];
        Assert.Equal(1, AimCache.Fill(7, 30, point, position));
        Assert.Equal((long)(3 * 4294967296.0), BinaryPrimitives.ReadInt64LittleEndian(point));
        Assert.Equal((long)(0.5 * 4294967296.0), BinaryPrimitives.ReadInt64LittleEndian(point.AsSpan(8)));
        Assert.Equal(1f, BinaryPrimitives.ReadSingleLittleEndian(point.AsSpan(40)));  // scale
        Assert.Equal(4f, BinaryPrimitives.ReadSingleLittleEndian(position.AsSpan(8)));
        Assert.Contains(30f, AimCache.WantedRanges);  // the call keeps its range cast from now on
    }

    [Fact]
    public void No_aim_answers_0_and_leaves_the_place_as_it_was()
    {
        var point = new byte[56];
        BinaryPrimitives.WriteInt64LittleEndian(point, 0x1234);  // a fallback place the native must not touch when it answers 0
        Assert.Equal(0, AimCache.Fill(8, AimCache.DefaultRange, point, Span<byte>.Empty));  // no entry; the range not connected
        Assert.Equal(0x1234, BinaryPrimitives.ReadInt64LittleEndian(point));
        Assert.Contains(AimCache.DefaultRange, AimCache.WantedRanges);
        Assert.True(AimCache.Demand);  // the first call starts the cache
        AimCache.Put(9, At(new WorldPosition(30, 0, 0), 30));
        Assert.Equal(0, AimCache.Fill(9, 10, point, new byte[12]));  // the surface is beyond a 10 m reach, whose ground was not cast
        _now += AimCache.MaxAgeMs + 1;
        Assert.Equal(0, AimCache.Fill(9, 50, point, new byte[12]));  // too old
        Assert.Equal(0x1234, BinaryPrimitives.ReadInt64LittleEndian(point));
        AimCache.Put(10, At(new WorldPosition(1, 0, 1), 2));               // known, but the point variable is no WorldTransform
        Assert.Equal(0, AimCache.Fill(10, 30, new byte[12], Span<byte>.Empty));
    }

    // ground-reticle (0.2.0-dev.32.37): a ground-aimed spell's ring is the answer while it is within the range
    [Fact]
    public void The_ground_ring_within_the_range_is_the_answer_before_the_ray()
    {
        var ring = new WorldPosition(0, 10, 18);
        var e = Entry(new WorldPosition(0, 10, 30), 30, (20f, new WorldPosition(0, 9, 20))) with { Ring = ring };
        Assert.Equal(ring, AimCache.Answer(e, 20, _now)!.Value.Point);   // the ring, not the ground below the 20 m end
        Assert.Equal(ring, AimCache.Answer(e, 50, _now)!.Value.Point);   // nor the surface the ray met at 30 m
        Assert.Equal(0f, AimCache.Answer(e, 50, _now)!.Value.Yaw, 4);   // faces from the chest toward the ring (+Z)
        // further than the range (plus the 2 m slack): the ray's answer, as before
        var far = Entry(new WorldPosition(0, 10, 8), 8) with { Ring = new WorldPosition(0, 11.5, 25) };
        Assert.Equal(new WorldPosition(0, 10, 8), AimCache.Answer(far, 20, _now)!.Value.Point);
        Assert.Equal(new WorldPosition(0, 11.5, 21.5), AimCache.Answer(far with { Ring = new WorldPosition(0, 11.5, 21.5) }, 20, _now)!.Value.Point);
        // a ring with no ray answer (rays refused): still the answer; too old: none
        var only = new AimEntry(_now, 7, Chest, 30f, 50, null, double.PositiveInfinity, new Dictionary<float, WorldPosition?>(), ring);
        Assert.Equal(ring, AimCache.Answer(only, 50, _now)!.Value.Point);
        Assert.Null(AimCache.Answer(only, 50, _now + AimCache.MaxAgeMs + 1));
    }

    // aim-entities (0.2.0-dev.32.37; owner's live test: Moonbeam and Meteor Swarm landed behind the creature under the reticle)
    private static readonly AimBody Vukah = new(0.5, 2);

    private AimEntry WithBody(AimEntry e, double distance, WorldPosition feet, bool groundSpell) => e with
    {
        RayStart = Chest, Direction = new Vector3(0, 0, 1), GroundSpell = groundSpell,
        Body = new AimEntityHit(new EntityId(42), distance, new WorldPosition(feet.X, Chest.Y, feet.Z - 0.5), feet, Vukah),
    };

    [Fact]
    public void A_creature_before_the_surface_is_the_answer_its_body_for_a_view_aim_and_its_feet_for_a_ground_spell()
    {
        var feet = new WorldPosition(0, 10, 12);
        var view = WithBody(Entry(new WorldPosition(0, 10, 30), 30, (10f, new WorldPosition(0, 10, 10))), 11.5, feet, groundSpell: false);
        Assert.Equal(new WorldPosition(0, 11.5, 11.5), AimCache.Answer(view, 20, _now)!.Value.Point);   // where the ray met it
        Assert.Equal(new WorldPosition(0, 11.5, 11.5), AimCache.Answer(view, 50, _now)!.Value.Point);   // before the surface at 30 m
        Assert.Equal(feet, AimCache.Answer(view with { GroundSpell = true }, 20, _now)!.Value.Point);   // a ground spell: its feet
        // a range short of the creature: the ground below that range's end, as before
        Assert.Equal(new WorldPosition(0, 10, 10), AimCache.Answer(view, 10, _now)!.Value.Point);
        // on a creature, not in the air: a teleport's footing is not looked for from the view's end
        AimCache.Put(5, view with { GroundAt = new Dictionary<float, WorldPosition?> { [20f] = new WorldPosition(0, 0, 20) } });
        Assert.Null(AimCache.GroundAimEnd(5, 20));
    }

    [Fact]
    public void A_ring_behind_a_creature_gives_way_to_its_feet_and_a_ring_on_it_stays()
    {
        var feet = new WorldPosition(0, 10, 12);
        var e = WithBody(Entry(new WorldPosition(0, 10, 30), 30), 11.5, feet, groundSpell: true);
        // the owner's case: the game's cursor went past the creature to the ground 6 m behind it
        Assert.Equal(feet, AimCache.Answer(e with { Ring = new WorldPosition(0, 10, 18) }, 30, _now)!.Value.Point);
        // the ring on the creature: the ring's point, unchanged
        var on = new WorldPosition(0.4, 10, 12.3);
        Assert.Equal(on, AimCache.Answer(e with { Ring = on }, 30, _now)!.Value.Point);
        // the ring in front of it: the ring
        var before = new WorldPosition(0, 10, 7);
        Assert.Equal(before, AimCache.Answer(e with { Ring = before }, 30, _now)!.Value.Point);
        // a creature further than the range: the ring, as before
        Assert.Equal(new WorldPosition(0, 10, 8), AimCache.Answer(WithBody(Entry(null, double.PositiveInfinity), 25, new WorldPosition(0, 10, 25.5), true)
            with { Ring = new WorldPosition(0, 10, 8) }, 20, _now)!.Value.Point);
    }

    [Fact]
    public void A_template_body_is_half_its_width_round_and_its_height_tall_times_its_scales()
    {
        Assert.Equal(new AimBody(0.5, 2), AimBodies.FromTemplate(1, 2, null));
        Assert.Equal(new AimBody(1.5, 6), AimBodies.FromTemplate(1, 2, 3));
        Assert.Equal(new AimBody(0.5, 2), AimBodies.FromTemplate(1, 2, 0));  // no scale of 0
        Assert.Null(AimBodies.FromTemplate(null, 2, 1));
        Assert.Null(AimBodies.FromTemplate(1, 0, 1));
        Assert.Null(AimBodies.FromTemplate(double.NaN, 2, 1));
        Assert.Equal(new AimBody(1, 4), AimBodies.Scaled(new AimBody(0.5, 2), 2));
        Assert.Equal(new AimBody(0.5, 2), AimBodies.Scaled(new AimBody(0.5, 2), 0));
        Assert.Equal(new AimBody(0.5, 2), AimBodies.Scaled(new AimBody(0.5, 2), double.NaN));
    }

    [Fact]
    public void The_native_writes_the_ring_point()
    {
        var ring = new WorldPosition(4, 10, 3);
        AimCache.Put(11, new AimEntry(_now, 7, Chest, 30f, 50, null, double.PositiveInfinity, new Dictionary<float, WorldPosition?>(), ring));
        var point = new byte[56];
        var position = new byte[12];
        Assert.Equal(1, AimCache.Fill(11, 30, point, position));
        Assert.Equal((long)(4 * 4294967296.0), BinaryPrimitives.ReadInt64LittleEndian(point));
        Assert.Equal(3f, BinaryPrimitives.ReadSingleLittleEndian(position.AsSpan(8)));
    }
}
