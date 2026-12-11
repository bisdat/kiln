// SPDX-License-Identifier: MIT
using System.Buffers.Binary;
using System.Reflection;
using System.Text.Json;
using Kiln;
using Xunit;

namespace Kiln.PlayerTests;

/// <summary>Player.Attributes' decoding of the game's Attributes screen (keen::ecs::NetworkPlayerAttributes) over the layout
/// captured from client 27234833 (Fixtures/network-player-attributes-27234833.json), since 0.2.0-dev.32.37.</summary>
public sealed class PlayerAttributeSheetTests
{
    private static readonly IReadOnlyDictionary<string, PlayerAttributeSheet.Slot> Layout = LoadLayout(0);

    private static IReadOnlyDictionary<string, PlayerAttributeSheet.Slot> LoadLayout(int shift)
    {
        var path = Path.Combine(AppContext.BaseDirectory, "Fixtures", "network-player-attributes-27234833.json");
        using var doc = JsonDocument.Parse(File.ReadAllText(path));
        var map = new Dictionary<string, PlayerAttributeSheet.Slot>();
        foreach (var f in doc.RootElement.GetProperty("fields").EnumerateArray())
            map[f.GetProperty("name").GetString()!] = new(f.GetProperty("offset").GetInt32() + shift, f.GetProperty("width").GetInt32(), f.GetProperty("kind").GetInt32());
        return map;
    }

    // The component's bytes as the game's program network_player_attributes writes them.
    private sealed class Writer(IReadOnlyDictionary<string, PlayerAttributeSheet.Slot> layout, int size = 256)
    {
        public byte[] Bytes { get; } = new byte[size];
        private Span<byte> At(string field) => Bytes.AsSpan(layout[field].Offset, layout[field].Width);
        public Writer U16(string field, int v) { BinaryPrimitives.WriteUInt16LittleEndian(At(field), checked((ushort)v)); return this; }
        public Writer U8(string field, int v) { At(field)[0] = checked((byte)v); return this; }
        public Writer F32(string field, float v) { BinaryPrimitives.WriteSingleLittleEndian(At(field), v); return this; }
        // "enc": u16 round(clamp(x, 0, 655) * 100)
        public Writer Enc(string field, double v) => U16(field, (int)Math.Round(Math.Clamp(v, 0, 655) * 100));
    }

    private static Writer AWarrior(IReadOnlyDictionary<string, PlayerAttributeSheet.Slot> layout) => new Writer(layout)
        .U16("level", 12).U16("experience", 1500).U16("experienceRequired", 4000)
        .U16("health", 340).U16("healthMax", 400).U16("mana", 90).U16("manaMax", 120).U16("stamina", 100).U16("staminaMax", 150)
        .Enc("meleeDamageMod", 1.25).Enc("rangedDamageMod", 1.0).Enc("magicDamageMod", 0.9)
        .U16("oxygen", 30).U16("oxygenMax", 30).U16("fogResistance", 180).U16("fogResistanceMax", 240)
        .U16("bodyHeat", 30).U16("bodyHeatMax", 120)
        .U8("baseAttributes.strength", 14).U8("baseAttributes.constitution", 9)
        .U16("healthReg", 12).U16("healthRegDelay", 500).U16("manaRegDelay", 1500)
        .Enc("healing", 1.15).F32("reviveDuration", 6).F32("reviveHealth", 0.1f)
        .U16("freezingResistance", 2).U16("wetDurationReduction", 900)
        .F32("movementNormal", 5).F32("movementSprint", 8).U8("comfortLevel", 7).Enc("manaCostMod", 0.9)
        .Enc("critDamageMod", 1.5).F32("critChance", 0.05f).F32("critChanceMelee", 0.06f)
        .Enc("damageModSneak", 10).Enc("skeletonFoeDamage", 1.08).Enc("bowDamage", 1.2).Enc("magicDamageFire", 1.1)
        .Enc("parryProficiency", 0.7).U16("armorAttributes.physicalArmor", 87).U16("armorAttributes.bluntArmor", 5)
        .Enc("physicalBaseSusceptibility", 0.8).Enc("poisonSusceptibility", 0.75).F32("armorAttributes.physicalBlowthrough", 0.4f);

    [Fact]
    public void Every_row_of_the_screen_decodes_with_its_number_and_its_text()
    {
        var s = PlayerAttributeSheet.Decode(new EntityId(77), PlayerStateOrigin.Replicated, Layout, AWarrior(Layout).Bytes);
        Assert.Equal(new EntityId(77), s.Player);
        Assert.Equal(PlayerStateOrigin.Replicated, s.Origin);
        Assert.Equal(12, s.Level.Value);
        Assert.Equal(340, s.Health.Value);
        Assert.Equal(400, s.HealthMax.Value);
        Assert.Equal(1.25, s.MeleeDamage.Value, 6);
        Assert.Equal("+25%", s.MeleeDamage.DisplayValue);
        Assert.Equal("-10%", s.MagicDamage.DisplayValue);
        Assert.Equal("Melee Damage: +25%", s.MeleeDamage.ToString());
        Assert.Equal("4:00 min", s.ShroudTimeMax.DisplayValue);
        Assert.Equal("3:00 min", s.ShroudTime.DisplayValue);
        Assert.Equal(14, s.Strength.Value);
        Assert.Equal("0.5 s", s.HealthRegenDelay.DisplayValue);
        Assert.Equal("1.5 s", s.ManaRegenDelay.DisplayValue);
        Assert.Equal("+15%", s.Healing.DisplayValue);
        Assert.Equal("6 s", s.ReviveDuration.DisplayValue);
        Assert.Equal("10%", s.ReviveHealing.DisplayValue);
        Assert.Equal("15:00 min", s.WetDurationReduction.DisplayValue);
        Assert.Equal("8 m/s", s.SprintSpeed.DisplayValue);
        Assert.Equal(7, s.Comfort.Value);
        Assert.Equal("-10%", s.ManaCost.DisplayValue);
        Assert.Equal("150%", s.CritDamage.DisplayValue);
        Assert.Equal("5%", s.CritChance.DisplayValue);
        Assert.Equal("6%", s.CritChanceMelee.DisplayValue);
        Assert.Equal("+900%", s.SneakDamage.DisplayValue);
        Assert.Equal("+8%", s.DamageVsHollow.DisplayValue);
        Assert.Equal("+20%", s.BowDamage.DisplayValue);
        Assert.Equal("+10%", s.FireDamage.DisplayValue);
        Assert.Equal("70%", s.ParryPower.DisplayValue);
        Assert.Equal(87, s.PhysicalArmor.Value);
        Assert.Equal(5, s.BluntArmor.Value);
        Assert.Equal("20%", s.PhysicalResistance.DisplayValue);
        Assert.Equal("25%", s.PoisonResistance.DisplayValue);
        Assert.Equal("40%", s.PhysicalBlowthrough.DisplayValue);
        // derived: 1 - body heat / maximum
        Assert.Equal(0.75, s.FrostBuildUp.Value, 6);
        Assert.True(s.FrostBuildUp.IsKnown);
        Assert.Equal("", s.FrostBuildUp.Field);
        // fields the game never fills read 0
        Assert.Equal(0, s.LifeLeech.Value);
        // the rows the screen computes from outside this data are not known without their inputs
        Assert.False(s.PassageLevel.IsKnown);
        Assert.False(s.FrostResistanceDuration.IsKnown);
        Assert.Equal("Passage Level", s.PassageLevel.Label);
        Assert.Equal(AttributeTab.Overview, s.PassageLevel.Tab);
        Assert.Equal("Physical Armor", s.PhysicalArmor.Label);
        Assert.Equal("Blunt Armor", s.BluntArmor.Label);
        Assert.Equal("Cutting Resistance", s.CuttingResistance.Label);
    }

    [Fact]
    public void The_rows_the_screen_computes_follow_the_games_formulas()
    {
        // client 27234833: Passage Level is the world's Flame level; Frost Resistance Duration is
        // ((freezingResistance + 1) * 95 - 75) * playerBodyHeatFactor * bodyHeat / bodyHeatMax, whole seconds; Frost Build-Up is
        // 1 - bodyHeat / bodyHeatMax, 1 when the maximum is 0
        var rule = new PlayerAttributeSheet.FreezeRule(95, 75, 1);
        var bytes = AWarrior(Layout).U16("freezingResistance", 2).U16("bodyHeat", 30).U16("bodyHeatMax", 120).Bytes;
        var s = PlayerAttributeSheet.Decode(EntityId.None, PlayerStateOrigin.Server, Layout, bytes, flameLevel: 6, freeze: rule);
        Assert.True(s.PassageLevel.IsKnown);
        Assert.Equal("6", s.PassageLevel.DisplayValue);
        Assert.Equal(Math.Truncate((3 * 95 - 75) * 30.0 / 120), s.FrostResistanceDuration.Value);  // 210 s at a quarter of the heat
        Assert.Equal("52 s", s.FrostResistanceDuration.DisplayValue);
        Assert.Equal(AttributeTab.Basics, s.FrostResistanceDuration.Tab);
        var full = PlayerAttributeSheet.Decode(EntityId.None, PlayerStateOrigin.Server, Layout,
            AWarrior(Layout).U16("freezingResistance", 0).U16("bodyHeat", 10000).U16("bodyHeatMax", 10000).Bytes, freeze: rule with { BodyHeatFactor = 2 });
        Assert.Equal(40, full.FrostResistanceDuration.Value);                                          // 20 s, times the world's 2
        Assert.Equal(0, full.FrostBuildUp.Value);
        var none = PlayerAttributeSheet.Decode(EntityId.None, PlayerStateOrigin.Server, Layout,
            AWarrior(Layout).U16("bodyHeat", 0).U16("bodyHeatMax", 0).U16("freezingResistance", 1).Bytes, freeze: rule);
        Assert.Equal(1, none.FrostBuildUp.Value);                                                      // no maximum: 100%
        Assert.Equal(115, none.FrostResistanceDuration.Value);                                         // and the whole duration
    }

    [Fact]
    public void Rows_carry_their_attribute_and_tab()
    {
        var s = PlayerAttributeSheet.Decode(EntityId.None, PlayerStateOrigin.Server, Layout, AWarrior(Layout).Bytes);
        Assert.Equal(GameAttributes.CritChance_Adder_Melee, s.CritChanceMelee.Attribute);
        Assert.Equal("Melee Critical Strike Chance", s.CritChanceMelee.Label);
        Assert.Equal(AttributeTab.Damage, s.CritChanceMelee.Tab);
        Assert.Equal("critChanceMelee", s.CritChanceMelee.Field);
        Assert.Equal(s.CritChanceMelee, s.Row(GameAttributes.CritChance_Adder_Melee));
        Assert.Equal(s.CritChanceMelee, s.Row("critchancemelee"));
        Assert.Null(s.Row("NoSuchRow"));
        Assert.Null(s.Row(GameAttributes.Movement_Walk));
        Assert.Equal("Damage against Hollow", s.DamageVsHollow.Label);
        Assert.Equal(AttributeTab.Overview, s.Health.Tab);
        Assert.All(s.Rows, r => Assert.False(string.IsNullOrWhiteSpace(r.Label)));
        Assert.Equal(new[] { AttributeTab.Overview, AttributeTab.Basics, AttributeTab.Damage, AttributeTab.Protection, AttributeTab.Other },
            s.Rows.Select(r => r.Tab).Distinct());
        Assert.StartsWith("Level: 12, Experience: 1500", s.ToString());
    }

    [Fact]
    public void Block_is_known_only_where_the_server_read_it()
    {
        var bytes = AWarrior(Layout).Bytes;
        var client = PlayerAttributeSheet.Decode(EntityId.None, PlayerStateOrigin.Replicated, Layout, bytes);
        Assert.False(client.Block.IsKnown);
        Assert.True(double.IsNaN(client.Block.Value));
        Assert.Equal("?", client.Block.DisplayValue);
        var server = PlayerAttributeSheet.Decode(EntityId.None, PlayerStateOrigin.Server, Layout, bytes, block: 15);
        Assert.True(server.Block.IsKnown);
        Assert.Equal("15", server.Block.DisplayValue);
        Assert.Equal(GameAttributes.Block, server.Block.Attribute);
    }

    [Fact]
    public void Every_field_reads_by_the_games_name()
    {
        var s = PlayerAttributeSheet.Decode(EntityId.None, PlayerStateOrigin.Server, Layout, AWarrior(Layout).Bytes);
        Assert.Equal(118, s.FieldNames.Count());
        Assert.Equal(12, s.Field("healthReg"));
        Assert.Equal(125, s.Field("meleeDamageMod"));  // as stored: hundredths
        Assert.Equal(0.4, s.Field("armorAttributes.physicalBlowthrough")!.Value, 6);
        Assert.Null(s.Field("noSuchField"));
    }

    [Fact]
    public void A_build_that_moves_the_fields_still_decodes_by_name()
    {
        var moved = LoadLayout(64);
        var s = PlayerAttributeSheet.Decode(EntityId.None, PlayerStateOrigin.Server, moved, new Writer(moved, 320).U16("health", 340).Enc("bowDamage", 1.2).Bytes);
        Assert.Equal(340, s.Health.Value);
        Assert.Equal("+20%", s.BowDamage.DisplayValue);
        // a build without a field: that row is not known, the others are
        var fewer = Layout.Where(kv => kv.Key != "critChance").ToDictionary(kv => kv.Key, kv => kv.Value);
        var t = PlayerAttributeSheet.Decode(EntityId.None, PlayerStateOrigin.Server, fewer, AWarrior(Layout).Bytes);
        Assert.False(t.CritChance.IsKnown);
        Assert.True(t.CritChanceMelee.IsKnown);
        // bytes shorter than a field: unknown, never a read past the end
        var cut = PlayerAttributeSheet.Decode(EntityId.None, PlayerStateOrigin.Server, Layout, new byte[100]);
        Assert.False(cut.ManaCost.IsKnown);
        Assert.False(cut.Level.IsKnown);
        Assert.True(cut.CritChance.IsKnown);
    }

    [Fact]
    public void Every_row_names_a_field_of_the_captured_layout_and_has_a_property()
    {
        var keys = PlayerAttributeSheet.Defs.Select(d => d.Key).ToList();
        Assert.Equal(keys.Count, keys.Distinct().Count());
        foreach (var d in PlayerAttributeSheet.Defs)
        {
            if (d.Field.Length > 0) Assert.True(Layout.ContainsKey(d.Field), $"{d.Key}: {d.Field} is not a field of NetworkPlayerAttributes");
            if (d.Attribute is { } a) Assert.True(GameAttributes.Find(a) is not null, $"{d.Key}: {a} is not in GameAttributes");
            var p = typeof(PlayerAttributeSheet).GetProperty(d.Key, BindingFlags.Public | BindingFlags.Instance);
            Assert.True(p is not null && p.PropertyType == typeof(AttributeRow), $"{d.Key} has no property");
        }
        var rowProperties = typeof(PlayerAttributeSheet).GetProperties(BindingFlags.Public | BindingFlags.Instance).Where(p => p.PropertyType == typeof(AttributeRow));
        Assert.Equal(keys.Order(), rowProperties.Select(p => p.Name).Order());
        // every NetworkPlayerAttributes field the catalog says shows an attribute is decoded by a row of that attribute
        foreach (var a in GameAttributes.All.Where(a => a.ScreenField is not null))
            Assert.Contains(PlayerAttributeSheet.Defs, d => d.Field == a.ScreenField);
    }
}
