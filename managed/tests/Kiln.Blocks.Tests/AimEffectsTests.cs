// SPDX-License-Identifier: MIT
// 0.2.0-dev.32.37 (More Spells K3, K4, K10, K17): the programs an effect's at: aim, teleport, leech and dig compile to, their JSON, and
// the server side's pure parts (the way a teleport stops, a dig's centres). The game's answers are the lab's (mods/tests/aim-effects-test).
using System.Text.Json;
using Xunit;

namespace Kiln.BlockTests;

[Collection("raw gates")]
public sealed class AimEffectsTests
{
    private static BlockContext Ctx(string mod = "aim-test") => new(new ModBlocks(mod, 1), "spell blink");

    private static string Point(IReadOnlyList<EffectRef> effects, string mod = "aim-test") =>
        EffectEmitter.PointProgram(Ctx(mod), "p", effects, "onImpact", false).Listing;

    private static string Delivery(PlacedDelivery d) =>
        EffectEmitter.DeliveryProgram(Ctx(), "d", d, "delivery", null, "onCast", false).Listing;

    private static string[] Lines(string listing) => listing.Split('\n', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries);

    [Fact]
    public void The_native_hash_is_fnv_of_its_name()
    {
        Assert.Equal(RunNatives.Fnv("kiln.AimPoint"), EffectEmitter.AimPointNative);
        Assert.Equal(AimCache.NativeName, "kiln.AimPoint");
        // entity in, range in (optional), WorldTransform out, float3 out (optional)
        Assert.Equal(["ecs.EntityId", "float32", "WorldTransform", "float3"], AimCache.NativeArgs.Select(a => a.Type));
        Assert.True(AimCache.NativeArgs[1].Optional);
        Assert.True(AimCache.NativeArgs[3].Optional);
        Assert.Equal(NativeArgDirection.Out, AimCache.NativeArgs[2].Direction);
    }

    [Fact]
    public void An_effect_at_the_aim_asks_kiln_AimPoint_for_its_place_after_filling_it_with_where_it_happens()
    {
        var lines = Lines(Point([new EffectBlock { At = PlaceAt.Aim, AimRange = 30, Spawns = "Explosion_Player_Spell_Fireball_1" }]));
        var fill = Array.FindIndex(lines, l => l.StartsWith("getTransform(aimAt", StringComparison.Ordinal));
        var aim = Array.FindIndex(lines, l => l.StartsWith("kiln.AimPoint(", StringComparison.Ordinal));
        var spawn = Array.FindIndex(lines, l => l.StartsWith("spawnEntity(", StringComparison.Ordinal));
        Assert.True(fill >= 0 && aim > fill && spawn > aim, string.Join("\n", lines));
        Assert.Equal("kiln.AimPoint(caster, aimRange1, aimAt1, aimPos1)", lines[aim]);
        Assert.Contains("aimAt1", lines[spawn]);  // spawned at the aim's place, not the program's origin
        Assert.Contains(30f, AimCache.WantedRanges);
    }

    [Fact]
    public void An_effect_here_compiles_as_before()
    {
        var listing = Point([new EffectBlock { Spawns = "Explosion_Player_Spell_Fireball_1" }]);
        Assert.DoesNotContain("kiln.AimPoint", listing);
        Assert.Contains("spawnEntity(_, no, no, yes, yes, spawn1:Explosion_Player_Spell_Fireball_1, origin", listing);
    }

    [Fact]
    public void A_zone_and_a_summon_at_the_aim_are_put_there()
    {
        var zone = Lines(Delivery(new ZoneBlock { Radius = 3, Seconds = 4, At = PlaceAt.Aim, AimRange = 40, Effects = [new EffectBlock { Heal = 1 }] }));
        var aim = Array.FindIndex(zone, l => l.StartsWith("kiln.AimPoint(caster, aimRange, zonePlace", StringComparison.Ordinal));
        var set = Array.FindIndex(zone, l => l == "SetTransform(zonePlace)");
        Assert.True(aim >= 0 && set > aim, string.Join("\n", zone));
        var summon = Lines(Delivery(new SummonBlock { Template = "Animal_Bunny", Count = 2, At = PlaceAt.Aim }));
        var from = Array.FindIndex(summon, l => l.StartsWith("kiln.AimPoint(caster, aimRange, summonFrom", StringComparison.Ordinal));
        var first = Array.FindIndex(summon, l => l.StartsWith("applyOffset(summonAt0, summonFrom", StringComparison.Ordinal));
        Assert.True(from >= 0 && first > from, string.Join("\n", summon));
        // here (the default): no aim
        Assert.DoesNotContain("kiln.AimPoint", Delivery(new ZoneBlock { Radius = 3, Seconds = 4, Ahead = 5, Effects = [new EffectBlock { Heal = 1 }] }));
    }

    [Fact]
    public void An_aim_range_out_of_bounds_is_an_error()
    {
        Assert.Throws<BlockError>(() => Point([new EffectBlock { At = PlaceAt.Aim, AimRange = 0, Spawns = "Animal_Bunny" }]));
        Assert.Throws<BlockError>(() => Point([new EffectBlock { At = PlaceAt.Aim, AimRange = 201, Spawns = "Animal_Bunny" }]));
        Assert.Throws<BlockError>(() => Delivery(new ZoneBlock { Radius = 3, Seconds = 4, At = PlaceAt.Aim, AimRange = -1, Effects = [new EffectBlock { Heal = 1 }] }));
    }

    [Fact]
    public void A_teleport_to_the_aim_signals_who_moves()
    {
        var lines = Lines(Point([new EffectBlock { On = EffectOn.Caster, Teleport = new TeleportBlock(), AimRange = 25 }], "tp-aim"));
        // the aim in the program (a signal carries no root), then the place and who moves, as a teleport to a place
        var aim = Array.IndexOf(lines, "kiln.AimPoint(caster, teleportRange1, teleportAim1, _)");
        Assert.True(aim >= 0 && lines[aim + 1] == "kiln.Signal(caster, teleportBy1)" && lines[aim + 2] == "kiln.Signal(teleportAim1, teleportTo1)"
                    && lines[aim + 3] == "kiln.Signal(caster, teleportWho1)", string.Join("\n", lines));
        Assert.Equal([EffectActions.Kind.By, EffectActions.Kind.TeleportPlace, EffectActions.Kind.TeleportWho, EffectActions.Kind.Fail], Specs("tp-aim").Select(s => s.Kind).Order());
        Assert.All(Specs("tp-aim"), s => Assert.Equal("spell blink", s.Block));
        Assert.Contains("kiln.Signal(caster, noAim1)", lines);  // no aim: it fails (EffectFailedEvent), onFail or not
        Assert.Contains(25f, AimCache.WantedRanges);
    }

    [Fact]
    public void A_teleport_to_the_place_signals_the_place_then_who_moves()
    {
        var lines = Lines(Point([new EffectBlock { On = EffectOn.Caster, Teleport = new TeleportBlock { To = TeleportTo.Place, Sight = null } }], "tp-place"));
        var place = Array.FindIndex(lines, l => l == "kiln.Signal(origin, teleportTo1)");
        var who = Array.FindIndex(lines, l => l == "kiln.Signal(caster, teleportWho1)");
        Assert.True(place >= 0 && who == place + 1, string.Join("\n", lines));  // in that order, one after the other
        Assert.Equal([EffectActions.Kind.By, EffectActions.Kind.TeleportPlace, EffectActions.Kind.TeleportWho], Specs("tp-place").Select(s => s.Kind).Order());
        Assert.All(Specs("tp-place").Where(s => s.Kind != EffectActions.Kind.By), s => Assert.Null(s.Teleport!.Sight));
    }

    [Fact]
    public void A_teleport_home_signals_who_goes_home()
    {
        var listing = Point([new EffectBlock { On = EffectOn.Caster, Teleport = new TeleportBlock { To = TeleportTo.Respawn } }], "tp-home");
        Assert.Contains("kiln.Signal(caster, teleportHome1)", listing);
        Assert.Equal(EffectActions.Kind.TeleportRespawn, Specs("tp-home").Single(s => s.Kind != EffectActions.Kind.By).Kind);
    }

    [Fact]
    public void Gives_signals_who_receives_and_keeps_the_item_and_count()
    {
        var listing = EffectEmitter.WielderProgram(Ctx("gives-test"), "w", [new EffectBlock { On = EffectOn.Caster, Gives = new GiveBlock { Item = "Material_T1_Wood_Logs", Count = 3 } }],
            "onKill", null, null, null, null).Listing;
        Assert.Contains("kiln.Signal(caster, gives1)", listing);
        var spec = Specs("gives-test").Single();
        Assert.Equal((EffectActions.Kind.Give, "Material_T1_Wood_Logs", 3), (spec.Kind, spec.Item, spec.Count));
        Assert.Throws<BlockError>(() => Point([new EffectBlock { Gives = new GiveBlock { Item = "Material_T1_Wood_Logs" } }]));  // a place: nobody to give to
        Assert.Throws<BlockError>(() => Point([new EffectBlock { On = EffectOn.Caster, Gives = new GiveBlock { Item = "x", Count = 0 } }]));
        Assert.Throws<BlockError>(() => Point([new EffectBlock { On = EffectOn.Caster, Gives = new GiveBlock { Item = " " } }]));
    }

    [Fact]
    public void A_teleport_needs_someone_to_move()
    {
        var e = Assert.Throws<BlockError>(() => Point([new EffectBlock { Teleport = new TeleportBlock() }]));
        Assert.Contains("moves a target", e.Message);
    }

    [Fact]
    public void A_dig_signals_its_place_and_checks_its_numbers()
    {
        var listing = Point([new EffectBlock { Dig = new DigBlock { Radius = 3, Strength = DigStrength.Tnt } }], "dig-test");
        var lines = Lines(listing);  // the listing's lines end in Environment.NewLine (CRLF on Windows)
        var by = Array.IndexOf(lines, "kiln.Signal(caster, digBy1)");
        Assert.True(by >= 0 && lines[by + 1] == "kiln.Signal(origin, dig1)", listing);  // who digs, then where, one after the other
        var spec = Specs("dig-test").Single(s => s.Kind == EffectActions.Kind.Dig);
        Assert.Equal(EffectActions.Kind.Dig, spec.Kind);
        Assert.Equal(3f, spec.Dig!.Radius);
        Assert.Throws<BlockError>(() => Point([new EffectBlock { Dig = new DigBlock { Radius = 0.1f } }]));
        Assert.Throws<BlockError>(() => Point([new EffectBlock { Dig = new DigBlock { Radius = 9 } }]));
        // a dig on a target digs where the target stands
        var onTarget = EffectEmitter.WielderProgram(Ctx("dig-hit"), "w", [new EffectBlock { Dig = new DigBlock() }], "onHit", null, null, null, null).Listing;
        Assert.Contains("getTransform(digAt1, _, target)", onTarget);
        Assert.Contains("kiln.Signal(digAt1, dig1)", onTarget);
    }

    [Fact]
    public void A_leech_copies_the_games_perk_from_the_hits_health_change()
    {
        var w = EffectEmitter.WielderProgram(Ctx(), "w", [new EffectBlock { Leech = new LeechBlock { Health = 0.25f, Mana = 0.1f } }], "onHit", null, null, null, null).Listing;
        // forEachHitEventInStream's args[21] (healthChange) bound
        var each = Lines(w).Single(l => l.StartsWith("forEachHitEventInStream(", StringComparison.Ordinal));
        var args = each["forEachHitEventInStream(".Length..^1].Split(", ");
        Assert.Equal(25, args.Length);
        Assert.Equal("hitHealthChange", args[21]);
        Assert.Contains("mul(leechHealth1, opMul, hitHealthChange, leechShareHealth1)", w);
        Assert.Contains("changeAttributeValue(attrHealth, opSub, leechScratchHealth1, caster, _, leechHealth1)", w);
        Assert.Contains("changeAttributeValue(attrMana, opSub, leechScratchMana1, caster, _, leechMana1)", w);
        Assert.DoesNotContain("attrStamina", w);
    }

    [Fact]
    public void Without_a_leech_the_wielder_program_does_not_change()
    {
        var w = EffectEmitter.WielderProgram(Ctx(), "w", [new EffectBlock { Heal = 1 }], "onHit", null, null, null, null).Listing;
        Assert.DoesNotContain("hitHealthChange", w);
    }

    [Fact]
    public void A_leech_needs_a_hit()
    {
        var e = Assert.Throws<BlockError>(() => Point([new EffectBlock { On = EffectOn.Caster, Leech = new LeechBlock { Health = 0.5f } }]));
        Assert.Contains("onHit or onKill", e.Message);
        Assert.Throws<BlockError>(() => EffectEmitter.WielderProgram(Ctx(), "w", null, null, null, null,
            [new EffectBlock { Leech = new LeechBlock { Health = 0.5f } }], "onHitTaken"));
        Assert.Throws<BlockError>(() => EffectEmitter.WielderProgram(Ctx(), "w", [new EffectBlock { Leech = new LeechBlock() }], "onHit", null, null, null, null));
        Assert.Throws<BlockError>(() => EffectEmitter.WielderProgram(Ctx(), "w", [new EffectBlock { Leech = new LeechBlock { Mana = -1 } }], "onHit", null, null, null, null));
    }

    [Fact]
    public void The_json_shape_reads()
    {
        const string json = """
            { "at": "aim", "aimRange": 35, "teleport": { "to": "place", "sight": false }, "leech": { "health": 0.2 }, "onFail": [ { "on": "caster", "restores": { "mana": 5 } } ],
              "dig": { "radius": 2, "strength": "tntT3", "along": true, "keep": false }, "gives": { "item": "Material_T1_Wood_Logs", "count": 4 } }
            """;
        var e = JsonSerializer.Deserialize<EffectBlock>(json, BlockJson.SharedOptions)!;
        Assert.Equal(PlaceAt.Aim, e.At);
        Assert.Equal(35f, e.AimRange);
        Assert.Equal(new TeleportBlock { To = TeleportTo.Place, Sight = null }, e.Teleport);
        Assert.Equal(5, e.OnFail!.Single().Inline!.Restores!.Mana);
        Assert.Equal(0.2f, e.Leech!.Health);
        Assert.Equal(new DigBlock { Radius = 2, Strength = DigStrength.TntT3, Along = true, Keep = false }, e.Dig);
        Assert.Equal(new GiveBlock { Item = "Material_T1_Wood_Logs", Count = 4 }, e.Gives);
        Assert.Equal(TeleportTo.Respawn, JsonSerializer.Deserialize<TeleportBlock>("""{ "to": "respawn" }""", BlockJson.SharedOptions)!.To);
        var z = JsonSerializer.Deserialize<ZoneBlock>("""{ "radius": 2, "seconds": 3, "at": "aim", "aimRange": 20, "effects": [], "onFail": [] }""", BlockJson.SharedOptions)!;
        Assert.Equal(PlaceAt.Aim, z.At);
        Assert.Equal(20f, z.AimRange);
        Assert.Empty(z.OnFail!);
        // sight: a word or a boolean, and the teleport's new checks (the teleport-blink lane)
        TeleportBlock Tp(string j) => JsonSerializer.Deserialize<TeleportBlock>(j, BlockJson.SharedOptions)!;
        Assert.Equal(LineOfSight.Voxels, Tp("{}").Sight);
        Assert.Equal(LineOfSight.Voxels, Tp("""{ "sight": true }""").Sight);
        Assert.Equal(LineOfSight.Voxels, Tp("""{ "sight": "voxels" }""").Sight);
        Assert.Equal(LineOfSight.Doors, Tp("""{ "sight": "doors" }""").Sight);
        Assert.Null(Tp("""{ "sight": "off" }""").Sight);
        Assert.Null(Tp("""{ "sight": false }""").Sight);
        Assert.ThrowsAny<JsonException>(() => Tp("""{ "sight": "walls" }"""));
        Assert.Equal(new TeleportBlock { Sight = LineOfSight.Doors, StopShort = false, FindGround = GroundSearch.Below, MaxGroundOffset = 1.5f },
            Tp("""{ "sight": "doors", "stopShort": false, "findGround": true, "maxGroundOffset": 1.5 }"""));
        Assert.Equal(GroundSearch.Below, Tp("{}").FindGround);
        Assert.Equal(10f, Tp("{}").MaxGroundOffset);
        Assert.Equal(GroundSearch.Game, Tp("""{ "findGround": "game" }""").FindGround);
        Assert.Equal(GroundSearch.Off, Tp("""{ "findGround": false }""").FindGround);
        Assert.Equal(GroundSearch.Off, Tp("""{ "findGround": "off" }""").FindGround);
        Assert.ThrowsAny<JsonException>(() => Tp("""{ "findGround": "around" }"""));
        Assert.Null(JsonSerializer.Deserialize<DigBlock>("{}", BlockJson.SharedOptions)!.Sight);
        Assert.Equal(LineOfSight.Doors, JsonSerializer.Deserialize<DigBlock>("""{ "sight": "doors" }""", BlockJson.SharedOptions)!.Sight);
        // written back as it reads
        foreach (var t in new[] { new TeleportBlock(), new TeleportBlock { Sight = null }, new TeleportBlock { Sight = LineOfSight.Doors, MaxGroundOffset = 2 },
                     new TeleportBlock { FindGround = GroundSearch.Game }, new TeleportBlock { FindGround = GroundSearch.Off } })
            Assert.Equal(t, Tp(JsonSerializer.Serialize(t, BlockJson.SharedOptions)));
    }


    [Fact]
    public void A_dig_along_bores_from_the_place_into_the_surface()
    {
        // teleport-blink lane (More Spells): along dug the flown path from the caster (air); now it bores from the place on
        var chest = new WorldPosition(0, 0, 0);
        var place = new WorldPosition(0, 0, 10);
        Assert.Equal([place], EffectActions.Centres(new DigBlock(), chest, place));
        var bore = EffectActions.Centres(new DigBlock { Radius = 2, Along = true, Depth = 4 }, chest, place);
        Assert.Equal([10.0, 12, 14], bore.Select(p => p.Z));                      // the place, then 2 m apart down to 4 m past it
        Assert.All(bore, p => Assert.True(p.Z >= place.Z));                     // never the flown path
        var deep = EffectActions.Centres(new DigBlock { Radius = 0.25f, Along = true, Depth = 32 }, chest, place);
        Assert.Equal(DigBlock.MaxBlasts, deep.Count);                          // a mod starts 8 blasts a step
        Assert.Equal(10 + 7 * 0.25, deep[^1].Z, 3);                            // a radius apart: one tunnel, shorter than the depth
        Assert.All(deep.Zip(deep.Skip(1)), p => Assert.True(p.Second.Z - p.First.Z <= 0.25 + 1e-9));
        Assert.Equal([place], EffectActions.Centres(new DigBlock { Along = true }, null, place));
        Assert.Equal([place], EffectActions.Centres(new DigBlock { Along = true, Depth = 0 }, chest, place));
        Assert.Equal(TerrainStrength.TntT4, EffectActions.StrengthOf(DigStrength.TntT4));
        Assert.Equal(TerrainStrength.Meteor, EffectActions.StrengthOf(DigStrength.Meteor));
    }

    [Fact]
    public void A_signal_value_reads_as_a_position()
    {
        var t = new byte[56];
        Assert.True(AimCache.WriteTransform(t, new WorldPosition(12.5, -3.25, 4096.75), 0));
        var p = EffectActions.PositionOf(t)!.Value;
        Assert.Equal(12.5, p.X, 6);
        Assert.Equal(-3.25, p.Y, 6);
        Assert.Equal(4096.75, p.Z, 6);
        Assert.Null(EffectActions.PositionOf(new byte[12]));
    }

    [Fact]
    public void A_dig_runs_only_after_its_own_casters_signal_of_the_same_step()
    {
        // 0.2.0-dev.32.37 review: a dig whose caster signal is missing (the core drops signals when its queue is full) used to
        // run with no owner, so without the player's build rights; another impact's caster never stands in for it
        const string mod = "dig-order";
        var by = EffectActions.Tag(new EffectActions.Spec(mod, EffectActions.Kind.By, 0, null, null));
        var dig = EffectActions.Tag(new EffectActions.Spec(mod, EffectActions.Kind.Dig, 50, null, new DigBlock()));
        var place = new byte[56];
        Assert.True(AimCache.WriteTransform(place, new WorldPosition(1, 2, 3), 0));
        var caster = BitConverter.GetBytes(7u);
        ImpactSignalEvent Signal(uint impact, uint tag, byte[] value, ulong step) =>
            new(new ImpactRef(impact, 1, new EntityId(100), EntityId.None), tag, 1, 0, value, step);

        EffectActions.OnSignal(Signal(11, dig, place, 5));                 // no caster signal
        Assert.True(EffectActions.Noted(mod, "dig: its caster's signal did not arrive"));
        Assert.False(EffectActions.Noted(mod, "dig: the mod is not loaded"));

        EffectActions.OnSignal(Signal(12, by, caster, 6));                 // another impact's caster
        EffectActions.OnSignal(Signal(13, dig, place, 6));
        Assert.False(EffectActions.Noted(mod, "dig: the mod is not loaded"));

        EffectActions.OnSignal(Signal(14, by, caster, 7));                 // its own caster, a step earlier
        EffectActions.OnSignal(Signal(14, dig, place, 8));
        Assert.False(EffectActions.Noted(mod, "dig: the mod is not loaded"));

        EffectActions.OnSignal(Signal(15, by, caster, 9));                 // its own, in its step: on to the dig (no such mod here)
        EffectActions.OnSignal(Signal(15, dig, place, 9));
        Assert.True(EffectActions.Noted(mod, "dig: the mod is not loaded"));
    }

    private static List<EffectActions.Spec> Specs(string mod)
    {
        var list = new List<EffectActions.Spec>();
        for (uint low = 0; low <= 0xFFFF; low++)
            if (EffectActions.SpecOf(EffectActions.TagBit | low) is { } s && s.Mod == mod) list.Add(s);
        return list;
    }
}
