// SPDX-License-Identifier: MIT
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Text.Json;
using System.Text.RegularExpressions;
using Kiln;
using Xunit;

namespace Kiln.Blocks.Tests;

/// <summary>Stat by any of the game's attributes (Stat.Of), the premades the attribute research asked for, and the two fixed
/// premades (SprintSpeed, Parry), since 0.2.0-dev.32.37.</summary>
public sealed class StatOfTests
{
    [Fact]
    public void Of_answers_the_premade_of_the_same_attribute_and_kind()
    {
        Assert.Same(Stat.Strength, Stat.Of(GameAttributes.Strength_Base));
        Assert.Same(Stat.ResistFire, Stat.Of(GameAttributes.DamageSusceptibility_Fire));
        Assert.Same(Stat.ManaRegenDelay, Stat.Of(GameAttributes.Mana_RechargeTimeout));
        Assert.Same(Stat.CritChanceMelee, Stat.Of(GameAttributes.CritChance_Adder_Melee));
        // never the obsolete ones
        Assert.Same(Stat.SprintSpeedMetersPerSecond, Stat.Of(GameAttributes.Movement_Sprint));
        Assert.Same(Stat.ParryBase, Stat.Of(GameAttributes.ParryProficiency_Base));
    }

    [Fact]
    public void Of_names_every_attribute_with_the_kind_its_value_type_asks_for()
    {
        foreach (var a in GameAttributes.All)
        {
            var s = Stat.Of(a.Id);
            Assert.Equal(a.Id, s.Id);
            Assert.Equal(a.Guid, s.Attribute);
            var want = a.Format == AttributeFormat.Susceptibility ? StatKind.Resist : a.IsWhole ? StatKind.Points : StatKind.Share;
            Assert.Equal(want, s.Kind);
            Assert.False(string.IsNullOrWhiteSpace(s.DisplayName));
            Assert.Equal(s, Stat.FromKey(s.Key));  // the key names it again
        }
    }

    [Fact]
    public void An_attribute_no_game_data_names_gets_its_stand_in_guid()
    {
        var walk = Stat.Of(GameAttributes.Movement_Walk);
        Assert.True(GameAttributes.Movement_Walk.Info!.GuidIsStandIn);
        Assert.Equal("Movement_Walk", walk.Key);
        Assert.Equal(StatKind.Share, walk.Kind);
        Assert.Equal(GameAttributes.Movement_Walk.Value, BlockIds.Fnv(walk.Attribute));
        Assert.Equal("Walk Speed", walk.DisplayName);

        var unknown = Stat.Of(new AttributeId(0x12345678u));
        Assert.Equal("0x12345678", unknown.Key);
        Assert.Equal(0x12345678u, BlockIds.Fnv(unknown.Attribute));
        Assert.Equal(unknown, Stat.FromKey("0x12345678"));
    }

    [Fact]
    public void A_kind_other_than_the_attributes_own_is_in_the_key()
    {
        var points = Stat.Of(GameAttributes.Movement_Walk, StatKind.Points);
        Assert.Equal("Movement_Walk:points", points.Key);
        Assert.True(points.Whole);
        Assert.Equal(points, Stat.FromKey("Movement_Walk:points"));
        var resist = Stat.Of(GameAttributes.MeleeDamageMod, StatKind.Resist);
        Assert.Equal("MeleeDamageMod:resist", resist.Key);
        Assert.True(resist.Subtract);
        Assert.Throws<ArgumentException>(() => Stat.Of(AttributeId.None));
        Assert.Throws<ArgumentException>(() => Stat.Of(GameAttributes.Movement_Walk, (StatKind)7));
    }

    [Fact]
    public void A_status_or_perk_carries_the_stand_in_guid_into_its_program()
    {
        var mod = new ModBlocks("stat-of-test", 1);
        var ctx = new BlockContext(mod, "walker");
        var stat = Stat.Of(GameAttributes.Movement_Walk);
        var (_, blob, _, listing) = EffectEmitter.FollowerProgram(ctx, "walker.perk", new Dictionary<Stat, double> { [stat] = 0.5 }, 1, null, "", null, "", [], [], []);
        Assert.True(blob.AsSpan().IndexOf(stat.Attribute.ToByteArray()) >= 0, "the program's attribute variable holds the stand-in GUID");
        Assert.Contains("applyAttributeValue(modifyAttr0", listing);
    }

    [Theory]
    [InlineData("\"CritChance_Adder_Melee\"", "crit-chance-melee")]
    [InlineData("\"crit-chance\"", "crit-chance")]
    [InlineData("\"Movement_SwimRun\"", "Movement_SwimRun")]
    [InlineData("\"Movement_SwimRun:points\"", "Movement_SwimRun:points")]
    [InlineData("\"0xaca624c1\"", "crit-chance-melee")]
    [InlineData("\"sprint-speed\"", "sprint-speed")]
    [InlineData("\"parry\"", "parry")]
    public void Json_names_a_stat_by_key_debug_name_or_id(string json, string key)
    {
        var s = JsonSerializer.Deserialize<Stat>(json)!;
        Assert.Equal(key, s.Key);
        Assert.Equal($"\"{key}\"", JsonSerializer.Serialize(s));
    }

    [Fact]
    public void Json_refuses_what_names_no_stat()
    {
        var e = Assert.Throws<JsonException>(() => JsonSerializer.Deserialize<Stat>("\"NoSuchAttribute\""));
        Assert.Contains("GameAttributes name", e.Message);
        // a GUID stays a share, as before
        var g = JsonSerializer.Deserialize<Stat>("\"1d05303a-24d0-4bc1-b7f2-d81e599de00a\"")!;
        Assert.Equal(StatKind.Share, g.Kind);
    }

    private static string Repo([CallerFilePath] string self = "") => Path.GetFullPath(Path.Combine(Path.GetDirectoryName(self)!, "../../.."));

    [Fact]
    public void The_schema_takes_every_premade_key_and_any_attribute_by_name_or_id()
    {
        using var schema = JsonDocument.Parse(File.ReadAllText(Path.Combine(Repo(), "schema/kiln-blocks.schema.json")));
        var anyOf = schema.RootElement.GetProperty("$defs").GetProperty("status").GetProperty("properties").GetProperty("modifies")
            .GetProperty("propertyNames").GetProperty("anyOf");
        var keys = anyOf[0].GetProperty("enum").EnumerateArray().Select(e => e.GetString()!).ToHashSet();
        Assert.Equal(Stat.All.Select(s => s.Key).Order(), keys.Order());
        var named = new Regex(anyOf[1].GetProperty("pattern").GetString()!);
        Assert.Matches(named, "CritChance_Adder_Melee");
        Assert.Matches(named, "Movement_Walk:points");
        Assert.Matches(named, "0xaca624c1");
        Assert.DoesNotMatch(named, "strenght");
        Assert.DoesNotMatch(named, "Movement_Walk:twice");
        foreach (var a in GameAttributes.All) Assert.Matches(named, a.Name);
    }

#pragma warning disable CS0618  // the obsolete premades keep their behaviour
    [Fact]
    public void The_fixed_premades_keep_what_mods_rely_on_and_say_what_it_is()
    {
        // SprintSpeed always added metres per second to Movement_Sprint; Parry always added to the parry base
        Assert.Equal("sprint-speed", Stat.SprintSpeed.Key);
        Assert.Equal(new Guid("fb6d1030-dbd4-4c07-89e7-534d28b1a9c0"), Stat.SprintSpeed.Attribute);
        Assert.Equal(GameAttributes.Movement_Sprint, Stat.SprintSpeed.Id);
        Assert.Equal(StatKind.Share, Stat.SprintSpeed.Kind);
        Assert.Equal("parry", Stat.Parry.Key);
        Assert.Equal(GameAttributes.ParryProficiency_Base, Stat.Parry.Id);
        Assert.Equal(StatKind.Share, Stat.Parry.Kind);
        // the same effect under the right names
        Assert.Equal(Stat.SprintSpeed.Attribute, Stat.SprintSpeedMetersPerSecond.Attribute);
        Assert.Equal(Stat.SprintSpeed.Kind, Stat.SprintSpeedMetersPerSecond.Kind);
        Assert.Equal(Stat.Parry.Attribute, Stat.ParryBase.Attribute);
        Assert.Equal(GameAttributes.ParryProficiency_Multiplier, Stat.ParryPower.Id);
        foreach (var name in new[] { nameof(Stat.SprintSpeed), nameof(Stat.Parry) })
        {
            var obsolete = typeof(Stat).GetField(name)!.GetCustomAttribute<ObsoleteAttribute>();
            Assert.NotNull(obsolete);
            Assert.False(obsolete!.IsError);
            Assert.Contains(name == nameof(Stat.Parry) ? "Stat.ParryBase" : "Stat.SprintSpeedMetersPerSecond", obsolete.Message);
        }
        Assert.Null(typeof(Stat).GetField(nameof(Stat.SprintSpeedMetersPerSecond))!.GetCustomAttribute<ObsoleteAttribute>());
    }
#pragma warning restore CS0618

    [Fact]
    public void The_new_premades_name_the_attributes_the_research_found()
    {
        var want = new (Stat Stat, AttributeId Attribute, StatKind Kind)[]
        {
            (Stat.ManaCost, GameAttributes.ManaCostMod, StatKind.Share),
            (Stat.ManaRegenDelay, GameAttributes.Mana_RechargeTimeout, StatKind.Points),
            (Stat.SpellChargeTime, GameAttributes.RangedCombat_Spell_ChargeDurationMod, StatKind.Share),
            (Stat.DrawTime, GameAttributes.RangedCombat_Arrow_ChargeDurationMod, StatKind.Share),
            (Stat.CritChanceMagic, GameAttributes.CritChance_Adder_Magic, StatKind.Share),
            (Stat.CritChanceRanged, GameAttributes.CritChance_Adder_Ranged, StatKind.Share),
            (Stat.CritDamageBonus, GameAttributes.CritDamageMod_Adder, StatKind.Share),
            (Stat.StaggerMelee, GameAttributes.StaminaDamageMod_Melee, StatKind.Share),
            (Stat.StaffDamage, GameAttributes.WeaponCategoryDamageMod_Staff, StatKind.Share),
            (Stat.WandDamage, GameAttributes.WeaponCategoryDamageMod_Wand, StatKind.Share),
            (Stat.BowDamage, GameAttributes.WeaponCategoryDamageMod_Bow, StatKind.Share),
            (Stat.SkillshotDamage, GameAttributes.DamageModSkillShot_Adder, StatKind.Share),
            (Stat.DamageVsHollow, GameAttributes.DamageModAgainst_Faction_Skeleton, StatKind.Share),
            (Stat.DamageVsFell, GameAttributes.DamageModAgainst_Faction_Fogger, StatKind.Share),
        };
        foreach (var (stat, attribute, kind) in want)
        {
            Assert.Equal(attribute, stat.Id);
            Assert.Equal(kind, stat.Kind);
        }
        // every premade's key is unique, and its kind matches its attribute's value type
        Assert.Equal(Stat.All.Length, Stat.All.Select(s => s.Key).Distinct().Count());
        foreach (var s in Stat.All)
            if (s.Id.Info is { } info) Assert.Equal(info.IsWhole, s.Whole);
        // the premades since 0.2.0-dev.32.37 are named as their attributes; the older ones keep their keys' words
        Assert.Equal("Sprint Speed", Stat.SprintSpeedMetersPerSecond.DisplayName);
        Assert.Equal("Melee Critical Strike Chance", Stat.CritChanceMelee.DisplayName);
        Assert.Equal("Damage against Hollow", Stat.DamageVsHollow.DisplayName);
        Assert.Equal("Bow Draw Time", Stat.DrawTime.DisplayName);
        Assert.Equal("Move Speed", Stat.MoveSpeed.DisplayName);
        Assert.Equal("Resist Fire", Stat.ResistFire.DisplayName);
        Assert.Equal("Comfort", Stat.Of(GameAttributes.Comfort).DisplayName);
        Assert.Equal("Frost Ward", new Stat("frost-ward", Guid.NewGuid()).DisplayName);
        foreach (var s in Stat.All) Assert.False(string.IsNullOrWhiteSpace(s.DisplayName), s.Key);
    }

    [Fact]
    public void A_stat_named_by_guid_shows_its_attributes_name_not_the_guid()
    {
        // JSON's GUID form (HealingMod_Adder's): the key is the GUID, the name is the attribute's
        var g = JsonSerializer.Deserialize<Stat>("\"a45270b3-b791-4dd7-906c-d75ca03f3689\"")!;
        Assert.Equal("Healing Bonus", g.DisplayName);
        Assert.Equal("Attribute 12345678", Stat.Of(new AttributeId(0x12345678u)).DisplayName);
    }

    [Theory]
    [InlineData("strength", 5, "+5")]
    [InlineData("max-health", -3, "-3")]
    [InlineData("move-speed", 0.05, "+5%")]
    [InlineData("resist-fire", 0.125, "+12.5%")]
    [InlineData("crit-chance-melee", 0.05, "+5%")]
    [InlineData("mana-regen-delay", -200, "-0.2 s")]
    [InlineData("shroud-time", 60, "+60 s")]
    [InlineData("sprint-speed-mps", 0.8, "+0.8 m/s")]
    [InlineData("parry-base", 0.1, "+0.1")]
    [InlineData("Movement_SwimRun", 1, "+1 m/s")]
    [InlineData("CritChance_Adder_Melee", -0.02, "-2%")]
    public void A_change_shows_in_its_attributes_unit(string key, double value, string text) =>
        Assert.Equal(text, Stat.FromKey(key)!.DisplayChange(value));
}
