// SPDX-License-Identifier: MIT
// An eternal twin's overrides (32.37): its damage as a factor or an amount, its cast's numbers, its delivery's numbers by field name, extra
// effects, and its volley. A twin that changes its delivery gets one of its own; one that does not shares the spell's; the spell never changes.
using System.Text.Json.Nodes;
using Xunit;

namespace Kiln.BlockTests;

[Collection("volleys")]
public sealed class EternalOverrideTests
{
    private static (BlockHandle Handle, JsonObject Json, ModBlocks Mod) Lower(string name, SpellBlock spell)
    {
        var mod = ItemCompileGoldenTests.NewMod();
        var (handle, low, _) = Compiler.Lower(mod, name, spell);
        return (handle, low.Json, mod);
    }
    private static JsonObject Item(JsonObject json, int i) => json["items"]!.AsArray()[i]!.AsObject();
    private static string? Text(JsonNode? n) => n?.GetValue<string>();
    private static List<string> ProgramKeys(JsonObject json) => json["programs"]?.AsArray().Select(p => Text(p!["key"])!).ToList() ?? [];
    private static string Listing(ModBlocks mod, string key) => mod.Programs.Values.Single(p => p.Key == key).Listing;
    private static double DmgMod(JsonObject item) => item["fields"]!["damageSetup.dmgMod"]!.GetValue<double>();
    private static string Placed(JsonObject item) => Text(item["refs"]!["equipment.placedEntity"])!;

    // a fireball: the impact's area deals the main hit
    private static readonly ProjectileBlock Fireball = new()
    {
        Look = ProjectileLook.Fireball,
        OnImpact = [new EffectBlock { Area = new AreaBlock { Radius = 3, Effects = [new EffectBlock { Damage = Damage.Fire(30) }] } }],
    };
    // a storm: its first blow is the main hit, what lingers is another
    private static readonly ZoneBlock Storm = new()
    {
        Radius = 3, Seconds = 4, OnStart = [new EffectBlock { Damage = Damage.Lightning(40) }], Effects = [new EffectBlock { Damage = Damage.Lightning(5) }],
    };

    private static SpellBlock Spell(IDeliveryBlock delivery, EternalSpell eternal, IReadOnlyList<EffectRef>? onCast = null) => new()
    {
        Name = "Ember", Level = 20, Cast = new CastBlock { ManaCost = 10, Animation = CastAnimation.Lob }, Delivery = delivery, OnCast = onCast, Eternal = eternal,
    };

    [Fact]
    public void A_twin_that_changes_nothing_of_its_delivery_shares_the_spells()
    {
        var (_, json, _) = Lower("ember", Spell(Fireball, new EternalSpell { Level = 45 }));
        Assert.Equal("shared", Text(json["eternalDelivery"]));
        Assert.Equal(Placed(Item(json, 0)), Placed(Item(json, 1)));
        Assert.DoesNotContain(ProgramKeys(json), k => k.Contains("eternal", StringComparison.Ordinal));
    }

    [Fact]
    public void A_damage_factor_on_the_main_hit_alone_is_the_twins_items_power_and_shares_the_delivery()
    {
        // the main hit is bound to the used item's power: 1.5 x the spell's damage is the twin's item, nothing more to build
        var (_, json, _) = Lower("ember", Spell(Fireball, new EternalSpell { Damage = EternalDamage.Times(1.5) }));
        Assert.Equal("shared", Text(json["eternalDelivery"]));
        var (_, own, _) = Lower("ember", Spell(Fireball, new EternalSpell { Damage = Damage.Fire(45) }));
        Assert.Equal(DmgMod(Item(own, 1)), DmgMod(Item(json, 1)));
        Assert.True(DmgMod(Item(json, 1)) > DmgMod(Item(json, 0)), "harder than the spell at the same level");
        // an amount: the same kinds at that total
        var (_, amount, _) = Lower("ember", Spell(Fireball, new EternalSpell { Damage = 45 }));
        Assert.Equal(DmgMod(Item(own, 1)), DmgMod(Item(amount, 1)));
        Assert.Equal(1, Item(amount, 1)["fields"]!["damageSetup.distribution.magicalFireDamage"]!.GetValue<double>());
    }

    [Fact]
    public void A_damage_factor_reaching_other_hits_gives_the_twin_its_own_delivery_with_the_factor_on_them()
    {
        var (_, json, mod) = Lower("storm", Spell(Storm, new EternalSpell { Damage = EternalDamage.Times(1.5) }));
        Assert.Equal("own", Text(json["eternalDelivery"]));
        Assert.NotEqual(Placed(Item(json, 0)), Placed(Item(json, 1)));
        Assert.Contains("storm-eternal.delivery", ProgramKeys(json));
        // the lingering hits take the factor; the main hit is the item's power (already times 1.5); the spell's own program has none
        Assert.Contains("hitShare", Listing(mod, "storm-eternal.delivery"));
        Assert.DoesNotContain("hitShare", Listing(mod, "storm.delivery"));
        Assert.True(DmgMod(Item(json, 1)) > DmgMod(Item(json, 0)));
    }

    [Fact]
    public void Delivery_numbers_by_field_name_own_or_times_a_factor_and_the_spells_block_is_untouched()
    {
        var ctx = new BlockContext(new ModBlocks("eternal-test", 1), "spell storm");
        var e = new EternalSpell
        {
            Delivery = new Dictionary<string, EternalValue> { ["radius"] = EternalValue.Times(1.5), ["seconds"] = 8, ["tickEvery"] = EternalValue.Times(0.5) },
        };
        var z = Assert.IsType<ZoneBlock>(Compiler.EternalDelivery(ctx, Storm, e));
        Assert.Equal(4.5f, z.Radius);
        Assert.Equal(8, z.Seconds);
        Assert.Equal(0.5, z.TickEvery);
        Assert.Equal(3f, Storm.Radius);
        Assert.Equal(4, Storm.Seconds);
        // nested numbers by path, whole numbers rounded under a factor, other kinds' numbers
        var moving = Storm with { Moves = new ZoneMotion { Speed = 2 } };
        Assert.Equal(6f, Assert.IsType<ZoneBlock>(Compiler.EternalDelivery(ctx, moving, new EternalSpell { Delivery = new Dictionary<string, EternalValue> { ["moves.speed"] = EternalValue.Times(3) } })).Moves!.Speed);
        var chain = new ChainBlock { Jumps = 2, Effects = [new EffectBlock { Damage = Damage.Lightning(10) }] };
        Assert.Equal(5, Assert.IsType<ChainBlock>(Compiler.EternalDelivery(ctx, chain, new EternalSpell { Delivery = new Dictionary<string, EternalValue> { ["jumps"] = EternalValue.Times(2.5) } })).Jumps);
        var summon = new SummonBlock { Template = "Vukah_Melee_01", Count = 1 };
        Assert.Equal(3, Assert.IsType<SummonBlock>(Compiler.EternalDelivery(ctx, summon, new EternalSpell { Delivery = new Dictionary<string, EternalValue> { ["count"] = 3 } })).Count);
        var beam = new BeamBlock { Effects = [new EffectBlock { Damage = Damage.Shroud(10) }] };
        Assert.Equal(30f, Assert.IsType<BeamBlock>(Compiler.EternalDelivery(ctx, beam, new EternalSpell { Delivery = new Dictionary<string, EternalValue> { ["Range"] = 30 } })).Range);
    }

    [Fact]
    public void A_twin_with_its_own_delivery_has_its_own_entries_and_the_spell_lowers_as_without_a_twin()
    {
        var bigger = new EternalSpell
        {
            Damage = EternalDamage.Times(1.5),
            Delivery = new Dictionary<string, EternalValue> { ["radius"] = EternalValue.Times(1.5) },
            OnCast = [new EffectBlock { On = EffectOn.Caster, Applies = "sweet" }],
        };
        var (_, json, mod) = Lower("storm", Spell(Storm, bigger));
        var (_, alone, aloneMod) = Lower("storm", Spell(Storm, null!) with { Eternal = null });
        Assert.Equal("own", Text(json["eternalDelivery"]));
        Assert.Equal(Item(alone, 0).ToJsonString(), Item(json, 0).ToJsonString());
        Assert.Equal(alone["itemRules"]!.ToJsonString(), json["itemRules"]!.ToJsonString());
        Assert.Equal(Listing(aloneMod, "storm.delivery"), Listing(mod, "storm.delivery"));
        Assert.Equal(aloneMod.Programs.Values.Single(p => p.Key == "storm.delivery").Blob, mod.Programs.Values.Single(p => p.Key == "storm.delivery").Blob);
        // the twin's own: a template and a program of its own, its onCast after the spell's (the status in its program, not in the spell's)
        Assert.Contains(json["templates"]!.AsArray(), t => Text(t!["name"])!.EndsWith(".storm-eternal.delivery", StringComparison.Ordinal));
        Assert.Contains("applyBuff", Listing(mod, "storm-eternal.delivery"));
        Assert.DoesNotContain("applyBuff", Listing(mod, "storm.delivery"));
    }

    [Fact]
    public void A_spell_of_more_charges_gives_the_twin_a_delivery_that_takes_none()
    {
        // the spell takes its other charges in its delivery's onCast, of the spell's item: a shared delivery would take them when the twin is cast
        var spell = Spell(Storm, new EternalSpell()) with { Cast = new CastBlock { ManaCost = 10, Animation = CastAnimation.Lob, Charges = 3 } };
        var (_, json, mod) = Lower("storm", spell);
        Assert.Equal("own", Text(json["eternalDelivery"]));
        Assert.Contains("kiln.Signal", Listing(mod, "storm.delivery"));
        Assert.DoesNotContain("kiln.Signal", Listing(mod, "storm-eternal.delivery"));
        var (_, one, _) = Lower("storm", spell with { Cast = spell.Cast with { Charges = 1 } });
        Assert.Equal("shared", Text(one["eternalDelivery"]));
    }

    [Fact]
    public void An_extra_damage_before_the_spells_main_hit_does_not_take_its_place()
    {
        // a zone whose main hit is in its effects: the twin's onStart runs first, and stays an extra hit at its own numbers
        var zone = new ZoneBlock { Radius = 3, Seconds = 4, Effects = [new EffectBlock { Damage = Damage.Lightning(30) }] };
        var (_, json, _) = Lower("storm", Spell(zone, new EternalSpell { OnStart = [new EffectBlock { Damage = Damage.Lightning(100) }] }));
        Assert.Equal("own", Text(json["eternalDelivery"]));
        Assert.Equal(DmgMod(Item(json, 0)), DmgMod(Item(json, 1)));
        // a projectile whose main hit is in its onHit: the twin's onImpact (another program, lowered first) neither
        var bolt = new ProjectileBlock { OnHit = [new EffectBlock { Damage = Damage.Ice(30) }] };
        var (_, b, _) = Lower("bolt", Spell(bolt, new EternalSpell { OnImpact = [new EffectBlock { Area = new AreaBlock { Radius = 2, Effects = [new EffectBlock { Damage = Damage.Ice(100) }] } }] }));
        Assert.Equal("own", Text(b["eternalDelivery"]));
        Assert.Equal(DmgMod(Item(b, 0)), DmgMod(Item(b, 1)));
        // with a factor: the spell's main hit times the factor, not the extra damage's
        var (_, f, _) = Lower("bolt", Spell(bolt, new EternalSpell
        {
            Damage = EternalDamage.Times(1.5),
            OnImpact = [new EffectBlock { Area = new AreaBlock { Radius = 2, Effects = [new EffectBlock { Damage = Damage.Ice(100) }] } }],
        }));
        var (_, plain, _) = Lower("bolt", Spell(bolt, new EternalSpell { Damage = Damage.Ice(45) }));
        Assert.Equal(DmgMod(Item(plain, 1)), DmgMod(Item(f, 1)));
        // a spell with no damage: the twin's extra damage is its main hit (the staff's power raises it)
        var mark = new ProjectileBlock { OnHit = [new EffectBlock { Applies = "sweet" }] };
        var (_, m, _) = Lower("mark", Spell(mark, new EternalSpell { OnHit = [new EffectBlock { Damage = Damage.Ice(45) }] }));
        Assert.Equal(DmgMod(Item(plain, 1)), DmgMod(Item(m, 1)));
    }

    [Fact]
    public void Extra_effects_append_to_the_spells_hooks()
    {
        var ctx = new BlockContext(new ModBlocks("eternal-test", 1), "spell fireball");
        var slow = new EffectBlock { Applies = "sweet" };
        var p = Assert.IsType<ProjectileBlock>(Compiler.EternalDelivery(ctx, Fireball, new EternalSpell { OnHit = [slow], OnImpact = [slow] }));
        Assert.Single(p.OnHit!);
        Assert.Equal(2, p.OnImpact!.Count);
        var z = Assert.IsType<ZoneBlock>(Compiler.EternalDelivery(ctx, Storm, new EternalSpell { OnHit = [slow], OnStart = [slow] }));
        Assert.Equal(2, z.Effects.Count);
        Assert.Equal(2, z.OnStart!.Count);
        Assert.Single(Storm.Effects);
    }

    [Fact]
    public void Cast_numbers_are_the_twins_item_and_tooltip()
    {
        var (_, json, _) = Lower("ember", Spell(Fireball, new EternalSpell { Cast = new EternalCast { ManaCost = EternalValue.Times(1.5), ChargeSeconds = 1.25, StaminaCost = 4 } }));
        var r = json["eternalItemRules"]!.AsObject();
        Assert.Equal(15, r["impactValues.ManaCost"]!.GetValue<int>());
        Assert.Equal(1.25, r["impactValues.0x579b2657"]!.GetValue<double>());
        Assert.Equal(4, r["impactValues.StaminaCost"]!.GetValue<int>());
        Assert.Equal("shared", Text(json["eternalDelivery"]));
        Assert.Equal(10, json["itemRules"]!["impactValues.ManaCost"]!.GetValue<int>());
        Assert.Equal(CastAnimation.Lob.ChargeSeconds, json["itemRules"]!["impactValues.0x579b2657"]!.GetValue<double>());
        var rows = r["uiValues"]!.AsArray();
        Assert.Equal(15, rows[0]!["value"]!.GetValue<int>());
        Assert.Equal(1250, rows[1]!["value"]!.GetValue<int>());
    }

    [Fact]
    public void The_twin_fires_the_spells_volley_and_its_own_count_replaces_it()
    {
        var fan = new ProjectileBlock { Count = 3, Spread = 8, OnHit = [new EffectBlock { Damage = Damage.Fire(4) }] };
        var (handle, json, _) = Lower("fan", Spell(fan, new EternalSpell()));
        var twin = Assert.IsType<SpellHandle>(handle).Eternal!;
        Assert.Equal(3, (int)json["volley"]!["count"]!);
        Assert.Equal($"0x{handle.Id:x8}", (string?)json["volley"]!["item"]);
        Assert.Equal(3, (int)json["eternalVolley"]!["count"]!);
        Assert.Equal(8f, (float)json["eternalVolley"]!["spread"]!);
        Assert.Equal($"0x{twin.Id:x8}", (string?)json["eternalVolley"]!["item"]);

        var (_, five, _) = Lower("fan", Spell(fan, new EternalSpell { Delivery = new Dictionary<string, EternalValue> { ["count"] = 5 } }));
        Assert.Equal(3, (int)five["volley"]!["count"]!);
        Assert.Equal(5, (int)five["eternalVolley"]!["count"]!);
        // a count of 1: the game's own shot, nothing registered for the twin
        var (_, one, _) = Lower("fan", Spell(fan, new EternalSpell { Delivery = new Dictionary<string, EternalValue> { ["count"] = 1 } }));
        Assert.Null(one["eternalVolley"]);
        // and in the table the release handler reads, once committed
        Volleys.Clear();
        var mod = ItemCompileGoldenTests.NewMod();
        var (h, low, _) = Compiler.Lower(mod, "fan", Spell(fan, new EternalSpell()));
        var previous = Lowered._sinkOverride;
        Lowered._sinkOverride = new NullSink();
        try { low.Commit(); }
        finally { Lowered._sinkOverride = previous; }
        Assert.Equal((3, 8f), Volleys.Find(((SpellHandle)h).Eternal!.Id, 0));
        Assert.Equal((3, 8f), Volleys.Find(h.Id, 0));
        Volleys.Clear();
    }

    [Fact]
    public void The_json_form_takes_numbers_and_factors()
    {
        var spell = BlockJson.Parse<SpellBlock>("""
            { "name": "Storm", "cast": { "manaCost": 10 },
              "delivery": { "type": "zone", "radius": 3, "seconds": 4, "onStart": [ { "damage": { "lightning": 40 } } ], "effects": [ { "damage": { "lightning": 5 } } ] },
              "eternal": { "damage": { "mul": 1.5 }, "cast": { "manaCost": { "mul": 2 }, "chargeSeconds": 0.5 },
                           "delivery": { "radius": { "mul": 1.5 }, "seconds": 8, "moves.speed": 3 },
                           "onCast": [ { "on": "caster", "heal": 5 } ], "onHit": [ { "applies": "sweet" } ] } }
            """);
        var e = spell.Eternal!;
        Assert.Equal(1.5, e.Damage!.Mul);
        Assert.Equal(2, e.Cast!.ManaCost!.Mul);
        Assert.Equal(0.5, e.Cast.ChargeSeconds!.Value);
        Assert.Equal(1.5, e.Delivery!["radius"].Mul);
        Assert.Equal(8, e.Delivery["seconds"].Value);
        Assert.Single(e.OnCast!);
        Assert.Equal(40, BlockJson.Parse<SpellBlock>("""{ "name": "S", "cast": {}, "delivery": { "type": "self", "effects": [] }, "eternal": { "damage": 40 } }""").Eternal!.Damage!.Amount);
        Assert.Equal(60, BlockJson.Parse<SpellBlock>("""{ "name": "S", "cast": {}, "delivery": { "type": "self", "effects": [] }, "eternal": { "damage": { "fire": 60 } } }""").Eternal!.Damage!.Kinds!.Fire);
        Assert.ThrowsAny<System.Text.Json.JsonException>(() => BlockJson.Parse<SpellBlock>("""{ "name": "S", "cast": {}, "delivery": { "type": "self", "effects": [] }, "eternal": { "damage": { "mul": 2, "fire": 1 } } }"""));
    }

    [Fact]
    public void The_twins_recipe_names_its_spell_by_block_name_and_takes_extra_on_top_of_the_default()
    {
        static JsonObject TwinRecipe(JsonObject json) => json["recipes"]!.AsArray()[^1]!.AsObject();
        static Dictionary<string, int> Inputs(JsonObject recipe) => recipe["inputs"]!.AsArray().ToDictionary(i => Text(i!["item"])!, i => i!["count"]!.GetValue<int>());
        var spell = Spell(Fireball, new EternalSpell()) with { Recipe = new RecipeBlock { Station = Stations.Hand, Needs = new Dictionary<ItemRef, int> { ["Material_T1_Twigs"] = 1 } } };
        // the spell's own block name inside the twin's recipe is the spell's item (it used to look the spell up while compiling it: "refers back to itself")
        var (_, own, _) = Lower("ember", spell with { Eternal = new EternalSpell { Recipe = new EternalRecipe { Needs = new Dictionary<ItemRef, int> { ["ember"] = 10, ["Material_T1_Twigs"] = 3 } } } });
        var inputs = Inputs(TwinRecipe(own));
        Assert.Equal(10, inputs.Single(i => i.Key.EndsWith(".ember", StringComparison.Ordinal)).Value);
        Assert.Equal(3, inputs["Material_T1_Twigs"]);
        // extra: the default 20 of the spell and more, at the spell's recipe's station; the spell's name with the mod's prefix too
        var (_, extra, _) = Lower("ember", spell with { Eternal = new EternalSpell { Recipe = new EternalRecipe { Extra = new Dictionary<ItemRef, int> { ["Material_T4_Shroud_Liquid"] = 5, ["golden-items:ember"] = 2 } } } });
        var x = Inputs(TwinRecipe(extra));
        Assert.Equal(EternalSpell.RecipeCount + 2, x.Single(i => i.Key.EndsWith(".ember", StringComparison.Ordinal)).Value);
        Assert.Equal(5, x["Material_T4_Shroud_Liquid"]);
        Assert.Equal(2, x.Count);
        // only the spell's name exactly, as a block name is looked up: another case is the game's item of that name
        var (_, cased, _) = Lower("ember", spell with { Eternal = new EternalSpell { Recipe = new EternalRecipe { Extra = new Dictionary<ItemRef, int> { ["Ember"] = 1 } } } });
        Assert.Equal(1, Inputs(TwinRecipe(cased))["Ember"]);
        // the JSON form; and a count below 1 names the twin's list
        var parsed = BlockJson.Parse<SpellBlock>("""
            { "name": "Ember", "cast": { "manaCost": 3 }, "delivery": { "type": "projectile", "onHit": [ { "damage": { "ice": 5 } } ] },
              "eternal": { "recipe": { "needs": { "ember": 20 }, "extra": { "Material_T1_Twigs": 4 }, "station": "hand" } } }
            """);
        Assert.Equal(4, parsed.Eternal!.Recipe!.Extra!["Material_T1_Twigs"]);
        var (_, fromJson, _) = Lower("ember", parsed);
        Assert.Equal(20, Inputs(TwinRecipe(fromJson)).Single(i => i.Key.EndsWith(".ember", StringComparison.Ordinal)).Value);
        Assert.Equal("eternal.recipe.extra[Material_T1_Twigs]",
            Assert.Throws<BlockError>(() => Lower("ember", spell with { Eternal = new EternalSpell { Recipe = new EternalRecipe { Extra = new Dictionary<ItemRef, int> { ["Material_T1_Twigs"] = 0 } } } })).Field);
    }

    [Fact]
    public void Errors_name_the_field()
    {
        string Field(SpellBlock s) => Assert.Throws<BlockError>(() => Lower("x", s)).Field!;
        Assert.Equal("eternal.delivery.radiuss", Field(Spell(Storm, new EternalSpell { Delivery = new Dictionary<string, EternalValue> { ["radiuss"] = 4 } })));
        Assert.Equal("eternal.delivery.Radius", Field(Spell(Storm, new EternalSpell { Delivery = new Dictionary<string, EternalValue> { ["radius"] = 4, ["Radius"] = EternalValue.Times(2) } })));
        Assert.Equal("eternal.damage.mul", Field(Spell(new ZoneBlock { Radius = 3, Seconds = 4, Effects = [new EffectBlock { Applies = "sweet" }] }, new EternalSpell { Damage = EternalDamage.Times(2) })));
        Assert.Equal("eternal.delivery.affects", Field(Spell(Storm, new EternalSpell { Delivery = new Dictionary<string, EternalValue> { ["affects"] = 1 } })));
        Assert.Equal("eternal.delivery.radius", Field(Spell(Storm, new EternalSpell { Delivery = new Dictionary<string, EternalValue> { ["radius"] = -1 } })));
        Assert.Equal("eternal.delivery.radius.mul", Field(Spell(Storm, new EternalSpell { Delivery = new Dictionary<string, EternalValue> { ["radius"] = EternalValue.Times(0) } })));
        Assert.Equal("eternal.delivery.moves.speed", Field(Spell(Storm, new EternalSpell { Delivery = new Dictionary<string, EternalValue> { ["moves.speed"] = 3 } })));
        Assert.Equal("eternal.delivery.count", Field(Spell(Fireball, new EternalSpell { Delivery = new Dictionary<string, EternalValue> { ["count"] = 2.5 } })));
        Assert.Equal("eternal.delivery.count", Field(Spell(Fireball, new EternalSpell { Delivery = new Dictionary<string, EternalValue> { ["count"] = 300 } })));
        Assert.Equal("eternal.damage.mul", Field(Spell(Storm, new EternalSpell { Damage = EternalDamage.Times(-1) })));
        Assert.Equal("eternal.damage", Field(Spell(Storm, new EternalSpell { Damage = new EternalDamage { Mul = 2, Amount = 3 } })));
        Assert.Equal("eternal.damage", Field(Spell(Storm, new EternalSpell { Damage = new EternalDamage() })));
        Assert.Equal("eternal.onImpact", Field(Spell(Storm, new EternalSpell { OnImpact = [new EffectBlock { Heal = 1 }] })));
        Assert.Equal("eternal.onStart", Field(Spell(Fireball, new EternalSpell { OnStart = [new EffectBlock { Heal = 1 }] })));
        Assert.Equal("eternal.cast.manaCost", Field(Spell(Storm, new EternalSpell { ManaCost = 3, Cast = new EternalCast { ManaCost = 4 } })));
        Assert.Equal("eternal.cast.chargeSeconds", Field(Spell(Storm, new EternalSpell { Cast = new EternalCast { ChargeSeconds = -1 } })));
        // an appended effect's error names the twin's own list at its own index
        Assert.Equal("eternal.onHit[0].applies", Field(Spell(Storm, new EternalSpell { OnHit = [new EffectBlock { Applies = "no-such-status" }] })));
        // a spell that keeps the game's delivery: Kiln builds none to change
        var lance = new SpellBlock
        {
            Name = "Lance", Like = "Ammo_T5_Spell_Fog_Beam_Channel_lvl30", Cast = new CastBlock { ManaCost = 8 }, Delivery = GameDelivery.Keep,
            Eternal = new EternalSpell { Like = "Ammo_T7_Spell_Fog_Beam_Channel_lvl45_Eternal", Delivery = new Dictionary<string, EternalValue> { ["range"] = 30 } },
        };
        Assert.Equal("eternal.delivery", Field(lance));
        Assert.Equal("eternal.damage.mul", Field(lance with { Eternal = lance.Eternal with { Delivery = null, Damage = EternalDamage.Times(2) } }));
        // with its damage kinds known, the factor is its item's
        var (_, json, _) = Lower("lance", lance with { Damage = Damage.Shroud(30), Eternal = lance.Eternal with { Delivery = null, Damage = EternalDamage.Times(2) } });
        Assert.Equal("game", Text(json["eternalDelivery"]));
        // the held cast's refusal stands
        var held = new SpellBlock
        {
            Name = "Held", Cast = new CastBlock { Channel = new ChannelBlock { ManaPerSecond = 10 } }, Delivery = new BeamBlock { Effects = [new EffectBlock { Heal = 2 }] },
            Eternal = new EternalSpell { Damage = EternalDamage.Times(2) },
        };
        Assert.Equal("eternal", Field(held));
    }
}
