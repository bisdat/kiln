// SPDX-License-Identifier: MIT
// Queries.LineOfSightBetween's answer from a ray and the doors on the line, and Blink's checks (0.2.0-dev.32.37, teleport-blink lane:
// More Spells' Blink). The game's answers are the lab's (mods/tests/aim-effects-test, teleport-blink part).
using Xunit;

using Kiln;

namespace QueriesTests;

public sealed class BlinkTests
{
    private static readonly EntityId Who = new(42);
    private static readonly EntityId Door = new(77);
    private static VoxelRayResult Clear => new(true, null, null);
    private static VoxelRayResult Wall(double d) => new(true, null, new VoxelRayHit(new WorldPosition(d, 0, 0), d, 1, 1));
    private static DoorSight.Found Closed(double t) => new(Door, DoorOpenState.Closed, null, t, true);

    [Fact]
    public void Line_of_sight_reports_the_nearest_thing_in_the_way()
    {
        var clear = Queries.SightAnswer(Clear, default, 10);
        Assert.True(clear.Ok && clear.Visible && clear.BlockedAt is null);

        var wall = Queries.SightAnswer(Wall(4), default, 10);
        Assert.True(wall.Ok && !wall.Visible);
        Assert.Equal(4, wall.BlockedAt);
        Assert.NotNull(wall.Obstruction);

        // a closed door before the wall decides it, with its distance (the older questions give a door no distance)
        var door = Queries.SightAnswer(Wall(8), new DoorSight.Answer(Closed(0.3), null), 10);
        Assert.True(door.Ok && !door.Visible);
        Assert.Equal(3, door.BlockedAt!.Value, 6);
        Assert.Equal(Door, door.Door!.Door);
        Assert.Null(door.Obstruction);

        // a wall before the door decides it
        var first = Queries.SightAnswer(Wall(2), new DoorSight.Answer(Closed(0.5), null), 10);
        Assert.Equal(2, first.BlockedAt);
        Assert.NotNull(first.Obstruction);
        Assert.Null(first.Door);

        // a closed door on a clear line
        Assert.Equal(6, Queries.SightAnswer(Clear, new DoorSight.Answer(Closed(0.6), null), 10).BlockedAt!.Value, 6);
    }

    [Fact]
    public void Line_of_sight_never_says_more_than_it_knows()
    {
        var unknown = new DoorSight.Found(Door, DoorOpenState.Unknown, "StateUnreadable", 0.2, true);
        Assert.False(Queries.SightAnswer(new VoxelRayResult(false, "NotLoaded", null), default, 10).Ok);
        // a door Kiln cannot judge before the wall: not known; after it: the wall
        var before = Queries.SightAnswer(Wall(5), new DoorSight.Answer(null, unknown), 10);
        Assert.False(before.Ok);
        Assert.Equal("DoorStateUnknown", before.Reason);
        Assert.Equal(1, Queries.SightAnswer(Wall(1), new DoorSight.Answer(null, unknown), 10).BlockedAt);
        Assert.Equal("DoorIndexUnavailable", Queries.SightAnswer(Clear, new DoorSight.Answer(null, null, Incomplete: true), 10).Reason);
    }

    // where the entity stands: its chest is at y 1.5, a blink to (10, 0, 0) looks from (0, 1.5, 0) to (10, 1, 0)
    private static readonly WorldPosition At = new(0, 0, 0);
    private static readonly WorldPosition To = new(10, 0, 0);

    private static BlinkResult Plan(BlinkOptions o, Func<WorldPosition, WorldPosition, LineOfSight, VoxelSightResult> sight) =>
        Blink.Plan(Who, At, To, o, sight);

    private static VoxelSightResult Sees(bool visible, double? at = null) => new(true, null, visible, null) { BlockedAt = at };

    // the way only: the game's footing (no ray of Kiln's)
    private static readonly BlinkOptions WayOnly = BlinkOptions.Default with { FindGround = GroundSearch.Game };

    [Fact]
    public void A_clear_way_lands_where_asked()
    {
        var r = Plan(WayOnly, (_, _, _) => Sees(true));
        Assert.True(r.Ok);
        Assert.Equal(To, r.Landing);
    }

    [Fact]
    public void A_wall_stops_it_short_or_refuses_it()
    {
        var length = Blink.Distance(new WorldPosition(0, 1.5, 0), new WorldPosition(10, 1, 0));
        var stopped = Plan(WayOnly, (_, _, _) => Sees(false, 5));
        Assert.True(stopped.Ok);
        var k = (5 - Blink.StopShortMetres) / length;
        Assert.Equal(10 * k, stopped.Landing!.Value.X, 6);
        Assert.Equal(1.5 - 0.5 * k - 1, stopped.Landing!.Value.Y, 6);  // the line point, less the lift

        var refused = Plan(WayOnly with { StopShort = false }, (_, _, _) => Sees(false, 5));
        Assert.Equal(BlinkRefusal.Blocked, refused.Refusal);
        Assert.Null(refused.Landing);
        Assert.False(refused.Ok);
        Assert.Contains("in the way", refused.Reason);

        // a wall right in front: no room to move
        Assert.Equal(BlinkRefusal.Blocked, Plan(WayOnly, (_, _, _) => Sees(false, 0.9)).Refusal);
    }

    [Fact]
    public void A_way_it_cannot_read_is_refused_not_taken()
    {
        Assert.Equal(BlinkRefusal.NotKnown, Plan(WayOnly, (_, _, _) => new VoxelSightResult(false, "BudgetExceeded", false, null)).Refusal);
        Assert.Equal(BlinkRefusal.OutOfBounds, Plan(WayOnly, (_, _, _) => new VoxelSightResult(false, "OutOfGrid", false, null)).Refusal);
        Assert.Equal(BlinkRefusal.NotKnown, Blink.Plan(Who, At, new WorldPosition(300, 0, 0), WayOnly, (_, _, _) => Sees(true)).Refusal);
    }

    [Fact]
    public void Sight_picks_what_is_in_the_way_and_off_does_not_look()
    {
        var kinds = new List<LineOfSight>();
        Plan(WayOnly with { Sight = LineOfSight.Doors }, (_, _, k) => { kinds.Add(k); return Sees(true); });
        Assert.Equal([LineOfSight.Doors], kinds);
        var asked = 0;
        var off = Plan(WayOnly with { Sight = null }, (_, _, _) => { asked++; return Sees(false, 1); });
        Assert.True(off.Ok);
        Assert.Equal(0, asked);
    }

    [Fact]
    public void Kiln_s_ground_search_looks_straight_down_through_the_same_sight_and_fails_closed()
    {
        var rays = new List<(WorldPosition From, WorldPosition To, LineOfSight Kind)>();
        var o = BlinkOptions.Default with { Sight = LineOfSight.Doors, MaxGroundOffset = 3 };
        // the way is clear; the ground is 2.5 m below the ray's start (1 m above the destination): 1.5 m down
        var r = Plan(o, (f, t, k) =>
        {
            rays.Add((f, t, k));
            return rays.Count == 1 ? Sees(true) : Sees(false, 2.5);
        });
        Assert.True(r.Ok);
        Assert.Equal(2, rays.Count);
        Assert.Equal((new WorldPosition(10, 1, 0), new WorldPosition(10, -3, 0), LineOfSight.Doors), rays[1]);
        Assert.Equal(-1.5 + Blink.AboveGround, r.Landing!.Value.Y, 6);

        // the default looks 10 m down, and refuses with nothing there (no blink into the air)
        Assert.Equal(GroundSearch.Below, BlinkOptions.Default.FindGround);
        Assert.Equal(10, BlinkOptions.Default.MaxGroundOffset);
        var fall = Plan(BlinkOptions.Default, (_, _, _) => Sees(true));
        Assert.Equal(BlinkRefusal.NoGround, fall.Refusal);
        Assert.Contains("within 10 m", fall.Reason);

        // over a cliff: nothing within 1 m
        var cliff = Plan(BlinkOptions.Default with { MaxGroundOffset = 1 }, (_, _, _) => Sees(true));
        Assert.Equal(BlinkRefusal.NoGround, cliff.Refusal);
        Assert.Contains("within 1 m", cliff.Reason);

        // the ground ray not known now: refused too
        var n = 0;
        Assert.Equal(BlinkRefusal.NotKnown, Plan(BlinkOptions.Default, (_, _, _) => ++n == 1 ? Sees(true) : new VoxelSightResult(false, "BudgetExceeded", false, null)).Refusal);

        // sight off: the ground is still looked for, through voxels
        var kinds = new List<LineOfSight>();
        Plan(BlinkOptions.Default with { Sight = null, MaxGroundOffset = 2 }, (_, _, k) => { kinds.Add(k); return Sees(false, 1); });
        Assert.Equal([LineOfSight.Voxels], kinds);

        // the game's search and none ask no ray of Kiln's
        foreach (var g in new[] { GroundSearch.Game, GroundSearch.Off })
        {
            var count = 0;
            var ok = Plan(BlinkOptions.Default with { FindGround = g }, (_, _, _) => { count++; return Sees(true); });
            Assert.True(ok.Ok);
            Assert.Equal(1, count);
        }
    }

    [Fact]
    public void Options_out_of_range_are_refused()
    {
        Assert.Throws<ArgumentException>(() => Blink.Validate(new BlinkOptions { MaxGroundOffset = -1 }, To, "t"));
        Assert.Throws<ArgumentException>(() => Blink.Validate(new BlinkOptions { MaxGroundOffset = 101 }, To, "t"));
        Assert.Throws<ArgumentException>(() => Blink.Validate(new BlinkOptions { FindGround = (GroundSearch)5 }, To, "t"));
        Assert.Throws<ArgumentException>(() => Blink.Validate(new BlinkOptions { MaxGroundOffset = double.NaN }, To, "t"));
        Assert.Throws<ArgumentException>(() => Blink.Validate(new BlinkOptions { Sight = (LineOfSight)9 }, To, "t"));
        Assert.Throws<ArgumentException>(() => Blink.Validate(null, new WorldPosition(double.NaN, 0, 0), "t"));
        Assert.Same(BlinkOptions.Default, Blink.Validate(null, To, "t"));
    }

    [Fact]
    public void A_result_reads_as_a_kiln_result()
    {
        IKilnResult ok = new BlinkResult(BlinkRefusal.None, Who, To, To, null);
        Assert.True(ok.Ok);
        Assert.Null(ok.Reason);
        var no = new BlinkResult(BlinkRefusal.NoGround, Who, To, null, "no ground within 1 m below");
        Assert.False(no.Ok);
        Assert.Contains("NoGround", no.ToString());
    }
}
