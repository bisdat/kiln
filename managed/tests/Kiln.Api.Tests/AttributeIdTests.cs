// SPDX-License-Identifier: MIT
using Kiln;
using Xunit;

namespace Kiln.Api.Tests;

/// <summary>AttributeId, the generated GameAttributes catalog and AttributeFormats (since 0.2.0-dev.32.37).</summary>
[Collection("display names")]
public sealed class AttributeIdTests
{
    [Fact]
    public void The_catalog_has_every_attribute_of_the_game_once_with_a_name_players_can_read()
    {
        Assert.Equal(307, GameAttributes.All.Count);
        Assert.Equal(GameAttributes.All.Count, GameAttributes.All.Select(a => a.Id.Value).Distinct().Count());
        Assert.Equal(GameAttributes.All.Count, GameAttributes.All.Select(a => a.Name.ToLowerInvariant()).Distinct().Count());
        Assert.Equal(59, GameAttributes.All.Select(a => a.Group).Distinct().Count());
        foreach (var a in GameAttributes.All)
        {
            Assert.False(string.IsNullOrWhiteSpace(a.DisplayName), a.Name);
            Assert.False(string.IsNullOrWhiteSpace(a.Id.DisplayName), a.Name);
            Assert.DoesNotContain('_', a.DisplayName);
            Assert.Same(a, GameAttributes.Find(a.Id));
            Assert.Same(a, GameAttributes.Find(a.Name));
            Assert.Same(a, GameAttributes.Find(a.Name.ToUpperInvariant()));
            Assert.Equal(a.Name, a.Id.Name);
            // slot 0 of a group is the group's own attribute, named after it
            if (a.Slot == 0) Assert.Equal(a.Group, a.Name);
        }
    }

    [Fact]
    public void Every_guid_hashes_to_its_id_and_the_stand_ins_are_the_generators()
    {
        var standIns = 0;
        foreach (var a in GameAttributes.All)
        {
            Assert.Equal(a.Id, AttributeId.Of(a.Guid));
            Assert.Equal(a.Guid, a.Id.Guid);
            if (!a.GuidIsStandIn) continue;
            standIns++;
            // the C# meet-in-the-middle makes the same 16 bytes as tools/typegen/attributes.py
            Assert.Equal(a.Guid, AttributeGuids.Compute(a.Id.Value));
            var b = a.Guid.ToByteArray();
            Assert.Equal(0, b[7] & 0xF0);  // never a v4 GUID of the game's
        }
        Assert.Equal(142, standIns);
    }

    [Fact]
    public void A_stand_in_is_made_for_an_id_the_catalog_does_not_know()
    {
        AttributeId unknown = 0x12345678u;
        Assert.False(unknown.IsKnown);
        Assert.Null(unknown.Info);
        var g = unknown.Guid;
        Assert.Equal(unknown, AttributeId.Of(g));
        Assert.Equal(g, unknown.Guid);  // cached, the same each time
        Assert.Equal("Attribute 12345678", unknown.DisplayName);
        Assert.Equal("0x12345678", unknown.Name);
        Assert.Equal(DisplayNameSource.Derived, unknown.DisplayNameSource);
        Assert.Equal("1.5", unknown.DisplayValue(1.5));
    }

    [Fact]
    public void Known_attributes_carry_the_games_facts()
    {
        var melee = GameAttributes.CritChance_Adder_Melee.Info!;
        Assert.Equal(0xaca624c1u, GameAttributes.Ids.CritChance_Adder_Melee);
        Assert.Equal(GameAttributes.Ids.CritChance_Adder_Melee, GameAttributes.CritChance_Adder_Melee.Value);
        Assert.Equal("Melee Critical Strike Chance", melee.DisplayName);
        Assert.Equal("CritChance", melee.Group);
        Assert.Equal(AttributeValueType.Float32, melee.ValueType);
        Assert.Equal(AttributeFormat.Percent, melee.Format);
        Assert.Equal("critChanceMelee", melee.ScreenField);
        Assert.True(melee.OnClient);
        Assert.False(melee.GuidIsStandIn);
        Assert.Equal(new Guid(GameAttributes.Guids.CritChance_Adder_Melee), melee.Guid);

        var sprint = GameAttributes.Movement_Sprint.Info!;
        Assert.Equal(8.0, sprint.PlayerDefault);
        Assert.Equal(AttributeFormat.MetersPerSecond, sprint.Format);
        Assert.Equal("8 m/s", sprint.DisplayValue(8));

        var crit = GameAttributes.CritChance.Info!;
        Assert.Contains("CritChance_Base", crit.Formula!);
        Assert.Equal(0.75, GameAttributes.CritChance_Max.Info!.PlayerDefault!.Value, 6);

        // the game quirk: ManaRechargeMod is not on the player template, so a "% mana regeneration" does nothing on players
        var manaRate = GameAttributes.ManaRechargeMod.Info!;
        Assert.False(manaRate.OnPlayer);
        Assert.Null(manaRate.PlayerDefault);
        Assert.Equal(new[] { "ThreatBonus", "Durability", "ManaRechargeMod", "Fuel" },
            GameAttributes.All.Where(a => !a.OnPlayer).Select(a => a.Group).Distinct().OrderBy(g => g == "ThreatBonus" ? 0 : g == "Durability" ? 1 : g == "ManaRechargeMod" ? 2 : 3));

        Assert.True(GameAttributes.Strength_Base.Info!.IsWhole);
        Assert.Equal(AttributeValueType.UInt32, GameAttributes.Level.Info!.ValueType);
        Assert.Equal(AttributeFormat.Susceptibility, GameAttributes.DamageSusceptibility_Fire.Info!.Format);
        Assert.Equal(AttributeFormat.Milliseconds, GameAttributes.Mana_RechargeTimeout.Info!.Format);
        Assert.Equal(8, GameAttributes.InGroup("Stamina").Count);
        Assert.Empty(GameAttributes.InGroup("NoSuchGroup"));
        Assert.Contains("27234833", GameAttributes.GameBuild);
    }

    [Fact]
    public void An_id_converts_from_a_number_and_a_guid_and_back()
    {
        AttributeId fromId = 0x8d19048au;
        AttributeId fromGuid = new Guid("b99964df-4c30-46f3-9133-5089d6a4b0c6");  // ManaCostMod's GUID in the game's data
        Assert.Equal(fromId, fromGuid);
        Assert.Equal(GameAttributes.ManaCostMod, fromGuid);
        uint back = fromGuid;
        Assert.Equal(0x8d19048au, back);
        Assert.True(fromGuid == 0x8d19048au);
        Assert.True(0x8d19048au == fromGuid);
        Assert.False(fromGuid != 0x8d19048au);
        Assert.Equal("0x8d19048a", fromGuid.ToString());
        Assert.Equal(AttributeId.None, AttributeId.Of(Guid.Empty));
        Assert.True(default(AttributeId).IsNone);
        Assert.Equal("No attribute", AttributeId.None.DisplayName);
        Assert.Equal(Guid.Empty, AttributeId.None.Guid);
        Assert.Equal(fromId, AttributeId.FromGuidBytes(new Guid("b99964df-4c30-46f3-9133-5089d6a4b0c6").ToByteArray()));
        Assert.Equal(AttributeId.None, AttributeId.FromGuidBytes(new byte[16]));
        Assert.Throws<ArgumentException>(() => AttributeId.FromGuidBytes(new byte[3]));
    }

    [Theory]
    [InlineData("CritChance_Adder_Melee", 0xaca624c1u)]
    [InlineData("critchance_adder_melee", 0xaca624c1u)]
    [InlineData("0xaca624c1", 0xaca624c1u)]
    [InlineData("ACA624C1", 0xaca624c1u)]
    [InlineData("game:attr_aca624c1", 0xaca624c1u)]
    [InlineData("1b61182f-9392-4e20-be07-91ee1914158e", 0xaca624c1u)]
    [InlineData("0x12345678", 0x12345678u)]
    public void Parse_takes_names_ids_and_guids(string text, uint id)
    {
        Assert.Equal(id, AttributeId.Parse(text).Value);
        Assert.True(AttributeId.TryParse(text, out var parsed));
        Assert.Equal(id, parsed.Value);
    }

    [Theory]
    [InlineData(null)]
    [InlineData("")]
    [InlineData("0x0")]
    [InlineData("NoSuchAttribute")]
    [InlineData("0x123456789")]
    [InlineData("00000000-0000-0000-0000-000000000000")]
    public void Parse_refuses_what_names_no_attribute(string? text)
    {
        Assert.False(AttributeId.TryParse(text, out var id));
        Assert.True(id.IsNone);
        if (text is not null) Assert.Throws<FormatException>(() => AttributeId.Parse(text));
    }

    [Fact]
    public void A_screen_label_is_the_games_text_where_the_game_has_one()
    {
        var old = DisplayNames.EnglishOverride;
        try
        {
            DisplayNames.EnglishOverride = _ => "Kritische Nahkampfchance";
            Assert.Equal("Kritische Nahkampfchance", GameAttributes.CritChance_Adder_Melee.DisplayName);
            Assert.Equal(DisplayNameSource.Game, GameAttributes.CritChance_Adder_Melee.DisplayNameSource);
            // a name Kiln gives (no screen label): its own English, from the catalog
            Assert.Equal("Walk Speed", GameAttributes.Movement_Walk.DisplayName);
            Assert.Equal(DisplayNameSource.Catalog, GameAttributes.Movement_Walk.DisplayNameSource);
            DisplayNames.EnglishOverride = _ => null;
            Assert.Equal("Melee Critical Strike Chance", GameAttributes.CritChance_Adder_Melee.DisplayName);
            Assert.Equal(DisplayNameSource.Catalog, GameAttributes.CritChance_Adder_Melee.DisplayNameSource);
            Assert.Equal(DisplayNameSource.Derived, GameAttributes.Threat_Pool0_Decline.DisplayNameSource);
            Assert.Equal("Threat Pool 0 Decline", GameAttributes.Threat_Pool0_Decline.DisplayName);
        }
        finally
        {
            DisplayNames.EnglishOverride = old;
        }
    }

    [Theory]
    [InlineData(AttributeFormat.Points, 120.4, "120")]
    [InlineData(AttributeFormat.Share, 0.1, "+10%")]
    [InlineData(AttributeFormat.Share, -0.05, "-5%")]
    [InlineData(AttributeFormat.Multiplier, 1.25, "+25%")]
    [InlineData(AttributeFormat.Multiplier, 0.9, "-10%")]
    [InlineData(AttributeFormat.Multiplier, 1.0, "+0%")]
    [InlineData(AttributeFormat.Percent, 0.05, "5%")]
    [InlineData(AttributeFormat.Susceptibility, 0.8, "20%")]
    [InlineData(AttributeFormat.Milliseconds, 500, "0.5 s")]
    [InlineData(AttributeFormat.Seconds, 45, "45 s")]
    [InlineData(AttributeFormat.Seconds, 240, "4:00 min")]
    [InlineData(AttributeFormat.Seconds, 900, "15:00 min")]
    [InlineData(AttributeFormat.Seconds, 3725, "1:02:05 h")]
    [InlineData(AttributeFormat.MetersPerSecond, 8, "8 m/s")]
    [InlineData(AttributeFormat.Number, 0.85, "0.85")]
    [InlineData(AttributeFormat.Number, double.NaN, "?")]
    public void Values_show_as_the_screen_shows_them(AttributeFormat format, double value, string text) =>
        Assert.Equal(text, AttributeFormats.Display(format, value));

    // 32.37 (the owner's client: "Healing Received" read only "%" at 0): zero has its number in every format, and a value that rounds to
    // zero from below (a sum of shares left at -1e-17, -0.0) is never "-0"
    [Theory]
    [InlineData(AttributeFormat.Points, "0")]
    [InlineData(AttributeFormat.Share, "+0%")]
    [InlineData(AttributeFormat.Percent, "0%")]
    [InlineData(AttributeFormat.Susceptibility, "100%")]
    [InlineData(AttributeFormat.Milliseconds, "0 s")]
    [InlineData(AttributeFormat.Seconds, "0 s")]
    [InlineData(AttributeFormat.MetersPerSecond, "0 m/s")]
    [InlineData(AttributeFormat.Number, "0")]
    public void Zero_shows_its_number_in_every_format(AttributeFormat format, string text)
    {
        Assert.Equal(text, AttributeFormats.Display(format, 0));
        Assert.Equal(text, AttributeFormats.Display(format, -0.0));
        Assert.Equal(text, AttributeFormats.Display(format, -1e-17));
    }

    [Fact]
    public void A_multiplier_at_one_is_plus_zero_and_every_format_has_text()
    {
        Assert.Equal("+0%", AttributeFormats.Display(AttributeFormat.Multiplier, 1));
        Assert.Equal("+0%", AttributeFormats.Display(AttributeFormat.Multiplier, 1 - 1e-17));
        foreach (var format in Enum.GetValues<AttributeFormat>())
            Assert.False(string.IsNullOrEmpty(AttributeFormats.Display(format, 0)), $"{format} at 0");
    }
}
