// SPDX-License-Identifier: MIT
// The teleport-blink lane of 0.2.0-dev.32.37 (More Spells' Blink, Word of Recall): onFail for at: aim effects, zones and summons, a teleport's
// refusals (Blink) and a sighted dig, the server side that runs onFail and posts EffectFailedEvent. The game's answers are the lab's.
using Xunit;

namespace Kiln.BlockTests;

[Collection("raw gates")]
public sealed class EffectFailTests
{
    private static BlockContext Ctx(string mod)
    {
        var m = new ModBlocks(mod, 1);
        return new BlockContext(m, "spell blink") { Low = new Lowered(m) };
    }

    private static readonly EffectRef Refund = new EffectBlock { On = EffectOn.Caster, Restores = new RestoreBlock { Mana = 20 } };

    private static string Point(IReadOnlyList<EffectRef> effects, string mod) =>
        EffectEmitter.PointProgram(Ctx(mod), "p", effects, "onImpact", false).Listing;

    private static List<EffectActions.Spec> Specs(string mod)
    {
        var list = new List<EffectActions.Spec>();
        for (uint low = 0; low <= 0xFFFF; low++)
            if (EffectActions.SpecOf(EffectActions.TagBit | low) is { } s && s.Mod == mod) list.Add(s);
        return list;
    }

    [Fact]
    public void An_effect_at_the_aim_with_onFail_fails_instead_of_happening_here()
    {
        var ctx = Ctx("fail-aim");
        var listing = EffectEmitter.PointProgram(ctx, "p", [new EffectBlock { On = EffectOn.Caster, At = PlaceAt.Aim, Spawns = "Animal_Bunny", OnFail = [Refund] }],
            "onImpact", false).Listing;
        var lines = listing.Split('\n', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries);
        var aim = Array.FindIndex(lines, l => l.StartsWith("kiln.AimPoint(", StringComparison.Ordinal));
        var by = Array.IndexOf(lines, "kiln.Signal(caster, noAimBy1)");
        var fail = Array.IndexOf(lines, "kiln.Signal(caster, noAim1)");
        var spawn = Array.FindIndex(lines, l => l.StartsWith("spawnEntity(", StringComparison.Ordinal));
        Assert.True(aim >= 0 && by > aim && fail == by + 1 && spawn > fail, listing);
        var spec = Specs("fail-aim").Single(s => s.Kind == EffectActions.Kind.Fail);
        Assert.NotEqual(Guid.Empty, spec.FailProgram);
        Assert.Equal("spell blink", spec.Block);
        Assert.True(ctx.Mod.Programs.ContainsKey(spec.FailProgram));  // onFail is a program of the block
        Assert.Contains("changeAttributeValue", ctx.Mod.Programs[spec.FailProgram].Listing);

        // a dig or a teleport at the aim fail without an aim even with no onFail: never at the caster's feet
        Assert.Contains("noAim1", Point([new EffectBlock { At = PlaceAt.Aim, Dig = new DigBlock() }], "fail-aim-dig"));
        Assert.Contains("noAim1", Point([new EffectBlock { On = EffectOn.Caster, At = PlaceAt.Aim, Teleport = new TeleportBlock { To = TeleportTo.Place } }], "fail-aim-tp"));
        // a recall needs no aim: at: aim with no aim leaves its place where it happens and the recall goes on
        Assert.DoesNotContain("noAim", Point([new EffectBlock { On = EffectOn.Caster, At = PlaceAt.Aim, Spawns = "Animal_Bunny",
            Teleport = new TeleportBlock { To = TeleportTo.Respawn } }], "fail-aim-home"));
        // without onFail: as before, the place stays where it happens and nothing fails
        Assert.DoesNotContain("noAim", Point([new EffectBlock { At = PlaceAt.Aim, Spawns = "Animal_Bunny" }], "fail-aim-none"));
        // onFail: [] refuses with nothing to run
        Point([new EffectBlock { On = EffectOn.Caster, At = PlaceAt.Aim, Spawns = "Animal_Bunny", OnFail = [] }], "fail-aim-empty");
        Assert.Equal(Guid.Empty, Specs("fail-aim-empty").Single(s => s.Kind == EffectActions.Kind.Fail).FailProgram);
    }

    [Fact]
    public void A_teleport_to_the_aim_with_onFail_fails_when_there_is_no_aim()
    {
        var listing = Point([new EffectBlock { On = EffectOn.Caster, Teleport = new TeleportBlock(), OnFail = [Refund] }], "fail-tp");
        Assert.Contains("kiln.Signal(caster, noAim1)", listing);
        Assert.Contains("kiln.Signal(teleportAim1, teleportTo1)", listing);
        Assert.All(Specs("fail-tp"), s => Assert.NotEqual(Guid.Empty, s.FailProgram));
    }

    [Fact]
    public void A_zone_and_a_summon_at_the_aim_with_onFail_end_when_there_is_no_aim()
    {
        var zone = EffectEmitter.DeliveryProgram(Ctx("fail-zone"), "d", new ZoneBlock { Radius = 3, Seconds = 4, At = PlaceAt.Aim, Effects = [new EffectBlock { Heal = 1 }], OnFail = [Refund] },
            "delivery", null, "onCast", false).Listing;
        Assert.Contains("kiln.Signal(caster, noAimaimPlace)", zone);
        Assert.Single(Specs("fail-zone"), s => s.Kind == EffectActions.Kind.Fail);
        var summon = EffectEmitter.DeliveryProgram(Ctx("fail-summon"), "d", new SummonBlock { Template = "Animal_Bunny", At = PlaceAt.Aim, OnFail = [] },
            "delivery", null, "onCast", false).Listing;
        Assert.Contains("kiln.Signal(caster, noAimaimPlace)", summon);
        Assert.DoesNotContain("noAim", EffectEmitter.DeliveryProgram(Ctx("fail-zone-none"), "d",
            new ZoneBlock { Radius = 3, Seconds = 4, At = PlaceAt.Aim, Effects = [new EffectBlock { Heal = 1 }] }, "delivery", null, "onCast", false).Listing);
    }

    [Fact]
    public void A_teleport_and_a_dig_check_their_numbers()
    {
        Assert.Throws<BlockError>(() => Point([new EffectBlock { On = EffectOn.Caster, Teleport = new TeleportBlock { MaxGroundOffset = -1 } }], "tp-bad"));
        Assert.Throws<BlockError>(() => Point([new EffectBlock { On = EffectOn.Caster, Teleport = new TeleportBlock { MaxGroundOffset = 101 } }], "tp-bad"));
        Assert.Throws<BlockError>(() => Point([new EffectBlock { On = EffectOn.Caster, Teleport = new TeleportBlock { FindGround = (GroundSearch)9 } }], "tp-bad"));
        Assert.Throws<BlockError>(() => Point([new EffectBlock { On = EffectOn.Caster, Teleport = new TeleportBlock { Sight = (LineOfSight)7 } }], "tp-bad"));
        Assert.Throws<BlockError>(() => Point([new EffectBlock { Dig = new DigBlock { Sight = (LineOfSight)7 } }], "tp-bad"));
        var o = new TeleportBlock { Sight = LineOfSight.Doors, StopShort = false, MaxGroundOffset = 1 }.Options;
        Assert.Equal((LineOfSight.Doors, false, GroundSearch.Below, 1.0), (o.Sight!.Value, o.StopShort, o.FindGround, o.MaxGroundOffset));
        Assert.Equal(BlinkOptions.Default, new TeleportBlock().Options);  // the blocks' teleport is Blink's defaults
    }

    private static ImpactSignalEvent Signal(uint impact, uint tag, byte[] value, ulong step) =>
        new(new ImpactRef(impact, 1, new EntityId(100), EntityId.None), tag, 1, 0, value, step);

    private static byte[] Place(WorldPosition p)
    {
        var t = new byte[56];
        Assert.True(AimCache.WriteTransform(t, p, 0));
        return t;
    }

    [Fact]
    public void A_refused_teleport_runs_onFail_on_its_target_as_its_caster_and_says_why()
    {
        const string mod = "fail-server";
        var program = Guid.NewGuid();
        var tp = new TeleportBlock { Sight = LineOfSight.Doors, MaxGroundOffset = 1 };
        var by = EffectActions.Tag(new EffectActions.Spec(mod, EffectActions.Kind.By, 25, null, null) { Block = "spell blink", FailProgram = program });
        var to = EffectActions.Tag(new EffectActions.Spec(mod, EffectActions.Kind.TeleportPlace, 25, tp, null) { Block = "spell blink", FailProgram = program });
        var who = EffectActions.Tag(new EffectActions.Spec(mod, EffectActions.Kind.TeleportWho, 25, tp, null) { Block = "spell blink", FailProgram = program });
        var ran = new List<(Guid, EntityId, EntityId)>();
        var posted = new List<EffectFailedEvent>();
        BlinkOptions? asked = null;
        EffectActions.BlinkOverride = (e, p, o) =>
        {
            asked = o;
            return Task.FromResult(new BlinkResult(BlinkRefusal.Blocked, e, p, null, "a closed door (Door) is in the way, 2.0 m out"));
        };
        EffectActions.FailRunOverride = (g, root, target) => ran.Add((g, root, target));
        EffectActions.PostOverride = posted.Add;
        try
        {
            EffectActions.OnSignal(Signal(21, by, BitConverter.GetBytes(7u), 3));
            EffectActions.OnSignal(Signal(21, to, Place(new WorldPosition(5, 0, 0)), 3));
            EffectActions.OnSignal(Signal(21, who, BitConverter.GetBytes(8u), 3));
            Assert.Equal(tp.Options, asked);
            Assert.Equal([(program, new EntityId(7), new EntityId(8))], ran);
            var ev = Assert.Single(posted);
            Assert.Equal((mod, "spell blink", EffectFailure.Blocked, new EntityId(7), new EntityId(8)), (ev.Mod, ev.Block, ev.Failure, ev.Caster, ev.Target));
            Assert.Contains("closed door", ev.Reason);
            Assert.Equal(BlinkRefusal.Blocked, ev.Blink!.Refusal);

            // a teleport the game did not carry out (a destination that never loaded: TimedOut) fails as NotMoved
            ran.Clear();
            posted.Clear();
            var moved = new TeleportResult(TeleportStatus.Failed, new EntityId(8), default, default, 0, TeleportFlags.TimedOut, 600, "timed out");
            EffectActions.BlinkOverride = (e, p, _) => Task.FromResult(new BlinkResult(BlinkRefusal.NotMoved, e, p, p, "the game's teleport did not move it: timed out") { Teleport = moved });
            EffectActions.OnSignal(Signal(22, by, BitConverter.GetBytes(7u), 4));
            EffectActions.OnSignal(Signal(22, to, Place(new WorldPosition(5, 0, 0)), 4));
            EffectActions.OnSignal(Signal(22, who, BitConverter.GetBytes(8u), 4));
            Assert.Equal(EffectFailure.NotMoved, Assert.Single(posted).Failure);
            Assert.Single(ran);

            // a blink that went through: nothing
            ran.Clear();
            posted.Clear();
            EffectActions.BlinkOverride = (e, p, _) => Task.FromResult(new BlinkResult(BlinkRefusal.None, e, p, p, null));
            EffectActions.OnSignal(Signal(23, by, BitConverter.GetBytes(7u), 5));
            EffectActions.OnSignal(Signal(23, to, Place(new WorldPosition(5, 0, 0)), 5));
            EffectActions.OnSignal(Signal(23, who, BitConverter.GetBytes(8u), 5));
            Assert.Empty(ran);
            Assert.Empty(posted);

            // a teleport to the aim whose view met no surface looks for its footing from the view's end in the air (below), not the
            // ground far below; the game's search keeps the ground point
            var aimTp = new TeleportBlock();
            var aTo = EffectActions.Tag(new EffectActions.Spec(mod, EffectActions.Kind.TeleportPlace, 40, aimTp, null) { Block = "spell blink", FailProgram = program });
            var aWho = EffectActions.Tag(new EffectActions.Spec(mod, EffectActions.Kind.TeleportWho, 40, aimTp, null) { Block = "spell blink", FailProgram = program });
            var dest = new List<WorldPosition>();
            EffectActions.AimEndOverride = (c, range) => c == new EntityId(7) && range == 40 ? new WorldPosition(0, 50, 40) : null;
            EffectActions.BlinkOverride = (e, p, _) => { dest.Add(p); return Task.FromResult(new BlinkResult(BlinkRefusal.None, e, p, p, null)); };
            EffectActions.OnSignal(Signal(25, by, BitConverter.GetBytes(7u), 7));
            EffectActions.OnSignal(Signal(25, aTo, Place(new WorldPosition(0, 0, 40)), 7));
            EffectActions.OnSignal(Signal(25, aWho, BitConverter.GetBytes(7u), 7));
            Assert.Equal(50, Assert.Single(dest).Y, 6);
            var gameTp = new TeleportBlock { FindGround = GroundSearch.Game };
            var gTo = EffectActions.Tag(new EffectActions.Spec(mod, EffectActions.Kind.TeleportPlace, 40, gameTp, null) { Block = "spell blink" });
            var gWho = EffectActions.Tag(new EffectActions.Spec(mod, EffectActions.Kind.TeleportWho, 40, gameTp, null) { Block = "spell blink" });
            dest.Clear();
            EffectActions.OnSignal(Signal(26, by, BitConverter.GetBytes(7u), 8));
            EffectActions.OnSignal(Signal(26, gTo, Place(new WorldPosition(0, 0, 40)), 8));
            EffectActions.OnSignal(Signal(26, gWho, BitConverter.GetBytes(7u), 8));
            Assert.Equal(0, Assert.Single(dest).Y, 6);
            EffectActions.AimEndOverride = null;

            // no aim (the program's Fail): onFail on what it was for, with its caster
            var fail = EffectActions.Tag(new EffectActions.Spec(mod, EffectActions.Kind.Fail, 25, null, null) { Block = "spell blink", FailProgram = program });
            EffectActions.OnSignal(Signal(24, by, BitConverter.GetBytes(7u), 6));
            EffectActions.OnSignal(Signal(24, fail, BitConverter.GetBytes(7u), 6));
            Assert.Equal([(program, new EntityId(7), new EntityId(7))], ran);
            Assert.Equal(EffectFailure.NoAim, Assert.Single(posted).Failure);
        }
        finally
        {
            EffectActions.BlinkOverride = null;
            EffectActions.AimEndOverride = null;
            EffectActions.FailRunOverride = null;
            EffectActions.PostOverride = null;
        }
    }

    [Fact]
    public void A_natural_dig_leaves_out_blasts_that_reach_player_placed_voxels()
    {
        var at = new WorldPosition(0, 0, 0);
        WorldPosition Cell(double x) => new(x, 0, 0);
        IReadOnlyList<WorldPosition> Two(WorldPosition c, double r) => [c with { X = c.X - 0.5 }, c with { X = c.X + 0.5 }];
        Assert.Null(EffectActions.NaturalOnly(at, 2, Two, _ => BlockProvenance.Natural));
        Assert.Contains("player-placed", EffectActions.NaturalOnly(at, 2, Two, c => c.X > 0 ? BlockProvenance.PlayerPlaced : BlockProvenance.Natural));
        Assert.Contains("not known", EffectActions.NaturalOnly(at, 2, Two, c => c.X > 0 ? BlockProvenance.Unknown : BlockProvenance.Natural));
        Assert.Contains("not known", EffectActions.NaturalOnly(at, 2, Two, _ => null));      // fail closed
        Assert.Contains("not loaded", EffectActions.NaturalOnly(at, 2, (_, _) => null, _ => BlockProvenance.Natural));
        Assert.Null(EffectActions.NaturalOnly(at, 2, (_, _) => [], _ => null));               // all air: nothing to spare

        // the server: a blast that reaches a player's block is left out; none left fails (onFail, Blocked)
        const string mod = "dig-natural";
        var program = Guid.NewGuid();
        var dig = new DigBlock { Radius = 1, Natural = true };
        var by = EffectActions.Tag(new EffectActions.Spec(mod, EffectActions.Kind.By, 0, null, null) { FailProgram = program });
        var tag = EffectActions.Tag(new EffectActions.Spec(mod, EffectActions.Kind.Dig, 50, null, dig) { FailProgram = program });
        var dug = new List<List<WorldPosition>>();
        var ran = new List<(Guid, EntityId, EntityId)>();
        var posted = new List<EffectFailedEvent>();
        EffectActions.DigOverride = dug.Add;
        EffectActions.FailRunOverride = (g, r, t) => ran.Add((g, r, t));
        EffectActions.PostOverride = posted.Add;
        EffectActions.CellsOverride = (c, _) => [c];
        try
        {
            // natural ground: dug
            EffectActions.ProvenanceOverride = _ => BlockProvenance.Natural;
            EffectActions.OnSignal(Signal(31, by, BitConverter.GetBytes(7u), 3));
            EffectActions.OnSignal(Signal(31, tag, Place(new WorldPosition(0, 0, 0)), 3));
            Assert.Equal([new WorldPosition(0, 0, 0)], Assert.Single(dug).Select(p => new WorldPosition(Math.Round(p.X, 6), Math.Round(p.Y, 6), Math.Round(p.Z, 6))));
            Assert.Empty(ran);
            // all of it a player's: nothing dug, onFail on the caster
            dug.Clear();
            EffectActions.ProvenanceOverride = _ => BlockProvenance.PlayerPlaced;
            EffectActions.OnSignal(Signal(32, by, BitConverter.GetBytes(7u), 4));
            EffectActions.OnSignal(Signal(32, tag, Place(new WorldPosition(0, 0, 0)), 4));
            Assert.Empty(dug);
            Assert.Equal([(program, new EntityId(7), new EntityId(7))], ran);
            Assert.Equal(EffectFailure.Blocked, Assert.Single(posted).Failure);
        }
        finally
        {
            EffectActions.DigOverride = null;
            EffectActions.FailRunOverride = null;
            EffectActions.PostOverride = null;
            EffectActions.CellsOverride = null;
            EffectActions.ProvenanceOverride = null;
        }
        Assert.Throws<BlockError>(() => Point([new EffectBlock { Dig = new DigBlock { Natural = true, Radius = 5 } }], "dig-bad"));
        Assert.Throws<BlockError>(() => Point([new EffectBlock { Dig = new DigBlock { Depth = 40 } }], "dig-bad"));
    }

    [Fact]
    public void A_natural_bore_stops_at_the_first_blast_that_reaches_a_players_voxel_and_reads_each_cell_once()
    {
        // a bore of four blasts a metre apart, radius 1: the third reaches a player's wall at x = 2.5
        var centres = Enumerable.Range(0, 4).Select(i => new WorldPosition(i, 0, 0)).ToList();
        IReadOnlyList<WorldPosition> Cells(WorldPosition c, double r) =>
            Enumerable.Range(-2, 5).Select(k => new WorldPosition(c.X + k * 0.5, 0, 0)).Where(p => Math.Abs(p.X - c.X) <= r).ToList();
        var reads = new Dictionary<WorldPosition, int>();
        BlockProvenance? Origin(WorldPosition p)
        {
            reads[p] = reads.GetValueOrDefault(p) + 1;
            return p.X >= 2.5 ? BlockProvenance.PlayerPlaced : BlockProvenance.Natural;
        }
        var dug = EffectActions.NaturalBlasts(centres, 1, Cells, Origin, out var why);
        // not the fourth, natural on its own, behind the player's wall
        Assert.Equal([new WorldPosition(0, 0, 0), new WorldPosition(1, 0, 0)], dug);
        Assert.Contains("player-placed", why);
        Assert.All(reads.Values, n => Assert.Equal(1, n));   // overlapping blasts read a cell once
        // all natural: every blast, no reason
        Assert.Equal(4, EffectActions.NaturalBlasts(centres, 1, Cells, _ => BlockProvenance.Natural, out var none).Count);
        Assert.Null(none);
        // a cell Kiln cannot read stops it there too (fail closed)
        Assert.Empty(EffectActions.NaturalBlasts(centres, 1, Cells, _ => null, out var unknown));
        Assert.Contains("not known", unknown);
    }

    [Fact]
    public void A_dig_with_sight_is_refused_behind_a_wall_but_not_at_its_own_surface()
    {
        var chest = new WorldPosition(0, 1.5, 0);
        var place = new WorldPosition(10, 1.5, 0);
        VoxelSightResult Blocked(double at) => new(true, null, false, new VoxelRayHit(new WorldPosition(at, 1.5, 0), at, 1, 1)) { BlockedAt = at };
        Assert.Null(EffectActions.DigWay(chest, place, LineOfSight.Voxels, (_, _, _) => new VoxelSightResult(true, null, true, null)));
        Assert.Null(EffectActions.DigWay(chest, place, LineOfSight.Voxels, (_, _, _) => Blocked(9.8)));   // the place's own surface
        var wall = EffectActions.DigWay(chest, place, LineOfSight.Voxels, (_, _, _) => Blocked(4));
        Assert.Equal(EffectFailure.Blocked, wall!.Value.Failure);
        var unknown = EffectActions.DigWay(chest, place, LineOfSight.Doors, (_, _, _) => new VoxelSightResult(false, "OutOfGrid", false, null));
        Assert.Equal(EffectFailure.OutOfBounds, unknown!.Value.Failure);
        var kinds = new List<LineOfSight>();
        EffectActions.DigWay(chest, place, LineOfSight.Doors, (_, _, k) => { kinds.Add(k); return new VoxelSightResult(true, null, true, null); });
        Assert.Equal([LineOfSight.Doors], kinds);
    }
}
