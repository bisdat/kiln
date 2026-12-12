// SPDX-License-Identifier: MIT
// A teleport to a fixed point (aim-entities lane of 0.2.0-dev.32.37; More Spells' Dimension Door portal: two zones whose on-enter
// effect teleports to the other end): its JSON, what it compiles to, and the server moving the target there with a blink's checks.
using System.Text.Json;
using Xunit;

namespace Kiln.BlockTests;

[Collection("raw gates")]
public sealed class TeleportPointTests
{
    private static BlockContext Ctx(string mod)
    {
        var m = new ModBlocks(mod, 1);
        return new BlockContext(m, "spell portal") { Low = new Lowered(m) };
    }

    private static string Point(IReadOnlyList<EffectRef> effects, string mod) =>
        EffectEmitter.PointProgram(Ctx(mod), "p", effects, "onImpact", false).Listing;

    private static List<EffectActions.Spec> Specs(string mod)
    {
        var list = new List<EffectActions.Spec>();
        for (uint low = 0; low <= 0xFFFF; low++)
            if (EffectActions.SpecOf(EffectActions.TagBit | low) is { } s && s.Mod == mod) list.Add(s);
        return list;
    }

    private static TeleportBlock Tp(string json) => JsonSerializer.Deserialize<TeleportBlock>(json, BlockJson.SharedOptions)!;

    [Fact]
    public void The_json_to_takes_a_word_or_a_point()
    {
        var p = Tp("""{ "to": { "x": 120.5, "y": 42, "z": -310 }, "sight": "off" }""");
        Assert.Equal(TeleportTo.Point, p.To);
        Assert.Equal(new WorldPosition(120.5, 42, -310), p.Point);
        Assert.Null(p.Sight);
        // the words as before, and no point with them
        Assert.Equal((TeleportTo.Aim, (WorldPosition?)null), (Tp("{}").To, Tp("{}").Point));
        Assert.Equal(TeleportTo.Aim, Tp("""{ "to": "aim" }""").To);
        Assert.Equal(TeleportTo.Place, Tp("""{ "to": "place" }""").To);
        Assert.Equal(TeleportTo.Respawn, Tp("""{ "to": "respawn" }""").To);
        Assert.Null(Tp("""{ "to": "respawn" }""").Point);
        // a point needs x, y and z as numbers, nothing else
        Assert.ThrowsAny<JsonException>(() => Tp("""{ "to": { "x": 1, "y": 2 } }"""));
        Assert.ThrowsAny<JsonException>(() => Tp("""{ "to": { "x": 1, "y": 2, "z": "3" } }"""));
        Assert.ThrowsAny<JsonException>(() => Tp("""{ "to": { "x": 1, "y": 2, "z": 3, "w": 4 } }"""));
        Assert.ThrowsAny<JsonException>(() => Tp("""{ "to": "point" }"""));
        Assert.ThrowsAny<JsonException>(() => Tp("""{ "to": [1, 2, 3] }"""));
        // "point" is no JSON field of its own (the point is "to"): refused, not passed over unread
        Assert.ThrowsAny<JsonException>(() => Tp("""{ "point": { "x": 1, "y": 2, "z": 3 } }"""));
        // written back as it reads
        foreach (var t in new[] { new TeleportBlock { To = TeleportTo.Point, Point = new WorldPosition(1.25, -2, 3e3), Sight = null }, new TeleportBlock(),
                     new TeleportBlock { To = TeleportTo.Respawn } })
            Assert.Equal(t, Tp(JsonSerializer.Serialize(t, BlockJson.SharedOptions)));
        // inside an effect (a zone's on-enter effect)
        var e = JsonSerializer.Deserialize<EffectBlock>("""{ "teleport": { "to": { "x": 1, "y": 2, "z": 3 } }, "onFail": [] }""", BlockJson.SharedOptions)!;
        Assert.Equal(new TeleportBlock { To = TeleportTo.Point, Point = new WorldPosition(1, 2, 3) }, e.Teleport);
    }

    [Fact]
    public void A_teleport_to_a_point_signals_who_moves_and_the_spec_carries_the_point()
    {
        var at = new WorldPosition(500, 60, -20);
        var lines = Point([new EffectBlock { On = EffectOn.Caster, Teleport = new TeleportBlock { To = TeleportTo.Point, Point = at, Sight = null } }], "tp-point")
            .Split('\n', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries);
        // no aim and no place: who casts (for onFail), then who moves
        Assert.DoesNotContain(lines, l => l.StartsWith("kiln.AimPoint(", StringComparison.Ordinal));
        var by = Array.IndexOf(lines, "kiln.Signal(caster, teleportBy1)");
        Assert.True(by >= 0 && lines[by + 1] == "kiln.Signal(caster, teleportPoint1)", string.Join("\n", lines));
        var specs = Specs("tp-point");
        Assert.Equal([EffectActions.Kind.By, EffectActions.Kind.TeleportPoint], specs.Select(s => s.Kind).Order());
        Assert.Equal(at, specs.Single(s => s.Kind == EffectActions.Kind.TeleportPoint).Teleport!.Point);
    }

    [Fact]
    public void A_point_and_its_destination_go_together()
    {
        var none = Assert.Throws<BlockError>(() => Point([new EffectBlock { On = EffectOn.Caster, Teleport = new TeleportBlock { To = TeleportTo.Point } }], "tp-point-bad"));
        Assert.Contains("needs the point", none.Message);
        var stray = Assert.Throws<BlockError>(() => Point([new EffectBlock { On = EffectOn.Caster, Teleport = new TeleportBlock { Point = new WorldPosition(1, 2, 3) } }], "tp-point-bad"));
        Assert.Contains("only for To = TeleportTo.Point", stray.Message);
        Assert.Throws<BlockError>(() => Point([new EffectBlock { On = EffectOn.Caster, Teleport = new TeleportBlock { To = TeleportTo.Point, Point = new WorldPosition(double.NaN, 0, 0) } }], "tp-point-bad"));
        // the blink's own checks hold for it too
        Assert.Throws<BlockError>(() => Point([new EffectBlock { On = EffectOn.Caster, Teleport = new TeleportBlock { To = TeleportTo.Point, Point = new WorldPosition(1, 2, 3), MaxGroundOffset = 101 } }], "tp-point-bad"));
        // and it moves a target
        Assert.Throws<BlockError>(() => Point([new EffectBlock { Teleport = new TeleportBlock { To = TeleportTo.Point, Point = new WorldPosition(1, 2, 3) } }], "tp-point-bad"));
    }

    private static ImpactSignalEvent Signal(uint impact, uint tag, byte[] value, ulong step) =>
        new(new ImpactRef(impact, 1, new EntityId(100), EntityId.None), tag, 1, 0, value, step);

    [Fact]
    public void The_server_blinks_the_target_to_the_point_with_its_checks_and_runs_onFail_when_refused()
    {
        const string mod = "tp-point-server";
        var program = Guid.NewGuid();
        var at = new WorldPosition(500, 60, -20);
        var tp = new TeleportBlock { To = TeleportTo.Point, Point = at, Sight = null, MaxGroundOffset = 3 };
        var by = EffectActions.Tag(new EffectActions.Spec(mod, EffectActions.Kind.By, 50, null, null) { Block = "spell portal", FailProgram = program });
        var move = EffectActions.Tag(new EffectActions.Spec(mod, EffectActions.Kind.TeleportPoint, 50, tp, null) { Block = "spell portal", FailProgram = program });
        var asked = new List<(EntityId, WorldPosition, BlinkOptions)>();
        var ran = new List<(Guid, EntityId, EntityId)>();
        var posted = new List<EffectFailedEvent>();
        EffectActions.BlinkOverride = (e, p, o) =>
        {
            asked.Add((e, p, o));
            return Task.FromResult(new BlinkResult(BlinkRefusal.None, e, p, p, null));
        };
        EffectActions.AimEndOverride = (_, _) => new WorldPosition(0, 999, 0);  // never asked: no aim in a teleport to a point
        EffectActions.FailRunOverride = (g, root, target) => ran.Add((g, root, target));
        EffectActions.PostOverride = posted.Add;
        try
        {
            EffectActions.OnSignal(Signal(31, by, BitConverter.GetBytes(7u), 3));
            EffectActions.OnSignal(Signal(31, move, BitConverter.GetBytes(8u), 3));
            var (who, where, options) = Assert.Single(asked);
            Assert.Equal((new EntityId(8), at, tp.Options), (who, where, options));
            Assert.Empty(ran);
            Assert.Empty(posted);

            // no footing there (Blink refuses): onFail on the target, as its caster, and EffectFailedEvent
            asked.Clear();
            EffectActions.BlinkOverride = (e, p, o) =>
            {
                asked.Add((e, p, o));
                return Task.FromResult(new BlinkResult(BlinkRefusal.NoGround, e, p, null, "no ground within 3 m below"));
            };
            EffectActions.OnSignal(Signal(32, by, BitConverter.GetBytes(7u), 4));
            EffectActions.OnSignal(Signal(32, move, BitConverter.GetBytes(8u), 4));
            Assert.Single(asked);
            Assert.Equal([(program, new EntityId(7), new EntityId(8))], ran);
            var ev = Assert.Single(posted);
            Assert.Equal((EffectFailure.NoGround, new EntityId(7), new EntityId(8)), (ev.Failure, ev.Caster, ev.Target));
        }
        finally
        {
            EffectActions.BlinkOverride = null;
            EffectActions.AimEndOverride = null;
            EffectActions.FailRunOverride = null;
            EffectActions.PostOverride = null;
        }
    }
}
