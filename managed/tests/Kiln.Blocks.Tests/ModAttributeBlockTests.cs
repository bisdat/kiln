// SPDX-License-Identifier: MIT
// Mods' own attributes in blocks (since 0.2.0-dev.32.37): Stat.Of and EquipBonus.Of name the attribute by its slot's GUID, so
// the game's own applyAttributeValue / revertApplyAttributeValue pair grants it (kiln.combat.modattr answers those calls for
// mod ids); JSON names it by key; armour with a mod attribute bonus runs a worn program instead of an equipment config, and
// its tooltip line reads "+15% Spell Echo".
using System.Text.Json;
using System.Text.Json.Nodes;
using Xunit;

namespace Kiln.BlockTests;

[Collection("modattr")]
public sealed class ModAttributeBlockTests : IDisposable
{
    private const string Mod = "attr-blocks-test";
    private readonly ModAttribute _echo, _rage;

    public ModAttributeBlockTests()
    {
        ModAttributeRegistry.ResetForTests();
        _echo = Attributes.Define("spell-echo", new() { DisplayName = "Spell Echo", Format = AttributeFormat.Percent, Max = 1 });
        _rage = Attributes.Define("rage", new() { Format = AttributeFormat.Points });
    }

    public void Dispose() => ModAttributeRegistry.ResetForTests();

    private static string Listing(ModBlocks mod) => string.Join("\n", mod.Programs.Values.Select(p => p.Listing));

    // the GUID's 16 bytes in a program's variables (as the game stores an AttributeReference)
    private static bool Holds(ModBlocks mod, Guid g) =>
        mod.Programs.Values.Any(p => p.Blob.AsSpan().IndexOf(g.ToByteArray()) >= 0);

    [Fact]
    public void Stat_Of_names_the_slot_a_modifier_changes()
    {
        var s = Stat.Of(_echo);
        Assert.Equal("kiln:spell-echo", s.Key);
        Assert.Equal(_echo.Guid, s.Attribute);  // the attribute itself: a modifier of it goes to the Adder
        Assert.False(s.Whole);
        Assert.False(s.Subtract);
        Assert.Equal(s, Stat.Of(_echo, ModAttributeSlot.Adder));
        var b = Stat.Of(_rage, ModAttributeSlot.Base);
        Assert.Equal("kiln:rage:base", b.Key);
        Assert.Equal(_rage.GuidOf(ModAttributeSlot.Base), b.Attribute);
        Assert.True(b.Whole);
        Assert.False(Stat.Of(_rage, ModAttributeSlot.Multiplier).Whole);  // a multiplier is a share
        Assert.Throws<ArgumentNullException>(() => Stat.Of((ModAttribute)null!));
        // attr-core's Stat names and units: the attribute's own name and format
        Assert.Equal("Spell Echo", s.DisplayName);
        Assert.Equal("+15%", s.DisplayChange(0.15));
        Assert.Equal("Rage (Base)", b.DisplayName);
        Assert.Equal("+3", b.DisplayChange(3));
        Assert.Equal("+10%", Stat.Of(_rage, ModAttributeSlot.Multiplier).DisplayChange(0.1));
    }

    [Fact]
    public void JSON_names_a_mod_attribute_by_its_key()
    {
        var perk = JsonSerializer.Deserialize<PerkBlock>("""{ "name": "Echoing", "modifies": { "kiln:spell-echo": 0.15, "kiln:rage:base": 3 } }""", BlockJson.SharedOptions)!;
        Assert.Equal(0.15, perk.Modifies[Stat.Of(_echo)]);
        Assert.Equal(3, perk.Modifies[Stat.Of(_rage, ModAttributeSlot.Base)]);
        Assert.Throws<JsonException>(() => JsonSerializer.Deserialize<PerkBlock>("""{ "name": "X", "modifies": { "kiln:Not A Name": 1 } }""", BlockJson.SharedOptions));
        Assert.Throws<JsonException>(() => JsonSerializer.Deserialize<PerkBlock>("""{ "name": "X", "modifies": { "kiln:rage:wrong": 1 } }""", BlockJson.SharedOptions));
        var armor = JsonSerializer.Deserialize<ArmorBlock>("""{ "name": "Ring", "slot": "ring", "stats": { "bonus": { "mana": 25, "kiln:spell-echo": 0.1 } } }""", BlockJson.SharedOptions)!;
        Assert.Equal(0.1, armor.Stats!.Inline!.Bonus![EquipBonus.Of(_echo)]);
    }

    [Fact]
    public void A_data_file_names_an_attribute_its_mod_s_code_defines_later()
    {
        // data files are read before mod code runs: the key alone gives the ids the later Define has
        ModAttributeKeys.Check();
        var perk = JsonSerializer.Deserialize<PerkBlock>("""{ "name": "Warding", "modifies": { "kiln:ward": 2, "kiln:ward:multiplier": 0.1 } }""", BlockJson.SharedOptions)!;
        var armor = JsonSerializer.Deserialize<ArmorBlock>("""{ "name": "Ring", "slot": "ring", "stats": { "bonus": { "kiln:ward": 1, "kiln:typo-ward": 1 } } }""", BlockJson.SharedOptions)!;
        var ward = Attributes.Define("ward", new() { DisplayName = "Ward" });
        var stats = perk.Modifies.Keys.ToList();
        Assert.Contains(stats, x => x.Key == "kiln:ward" && x.Attribute == Stat.Of(ward).Attribute);
        Assert.Contains(stats, x => x.Key == "kiln:ward:multiplier" && x.Attribute == ward.GuidOf(ModAttributeSlot.Multiplier));
        var bonus = armor.Stats!.Inline!.Bonus!.Keys.Single(b => b.Key == "kiln:ward");
        Assert.Equal(Stat.Of(ward).Attribute, bonus.Attribute);
        // the tooltip line names it once it is defined
        Assert.Equal("+1 Ward", ModAttributeTooltips.Text(bonus.ModStat!, 1));
        // once the mods are in, a key no mod defines is reported (it grants nothing)
        Assert.Equal(new[] { "kiln:typo-ward" }, ModAttributeKeys.Check());
    }

    [Fact]
    public void EquipBonus_Of_carries_the_attribute_and_no_config()
    {
        var b = EquipBonus.Of(_echo);
        Assert.Equal("kiln:spell-echo", b.Key);
        Assert.Equal("", b.Config);
        Assert.Equal(_echo.Guid, b.Attribute);
        Assert.Equal(Guid.Empty, EquipBonus.Health.Attribute);
        Assert.Equal("Percentage", b.Format);
        Assert.Equal("Normal", EquipBonus.Of(_rage).Format);
    }

    [Fact]
    public void A_perk_grants_it_with_the_game_s_own_modifier_pair()
    {
        var mod = new ModBlocks(Mod, 1) { ManifestClients = "mod" };
        Compiler.Lower(mod, "echoing", new PerkBlock { Name = "Echoing", Modifies = { [Stat.Of(_echo)] = 0.15 } });
        var listing = Listing(mod);
        Assert.Contains("applyAttributeValue(", listing);
        Assert.True(Holds(mod, _echo.Guid), listing);
    }

    [Fact]
    public void Armour_with_a_mod_attribute_bonus_runs_a_worn_program_and_keeps_its_game_bonuses()
    {
        var mod = new ModBlocks(Mod, 1) { ManifestClients = "mod" };
        var j = Compiler.Lower(mod, "ring", new ArmorBlock
        {
            Name = "Echo Ring",
            Slot = ArmorSlot.Ring,
            Stats = new ArmorStats { Bonus = new Dictionary<EquipBonus, double> { [EquipBonus.Mana] = 25, [EquipBonus.Of(_echo)] = 0.15 } },
        }).Low.Json;
        var text = j.ToJsonString();
        Assert.Contains("impactValues.0xcdfaf8a5", text);       // the game's mana bonus is still its config
        Assert.DoesNotContain("\"impactValues.\"", text);         // the mod's has none
        Assert.NotNull(j["onHitProgram"]);                       // the wearer's program
        var listing = Listing(mod);
        var lines = listing.Split('\n');
        var apply = Array.FindIndex(lines, l => l.Contains("applyAttributeValue(") && l.Contains("wornAttr0"));
        var revert = Array.FindIndex(lines, l => l.Contains("revertApplyAttributeValue(") && l.Contains("wornAttr0"));
        Assert.True(apply >= 0 && revert > apply, listing);
        Assert.True(Holds(mod, _echo.Guid), listing);
    }

    // attr-gear review: a weapon's bonus (WeaponStats.Bonus, the shared Bonuses()) routes a mod attribute the same way: the wielder's
    // program applies it while the weapon is held, no empty config, its game bonuses still configs with their rows
    [Fact]
    public void A_weapon_with_a_mod_attribute_bonus_runs_a_worn_program_and_keeps_its_game_bonuses()
    {
        var mod = new ModBlocks(Mod, 1) { ManifestClients = "mod" };
        var j = Compiler.Lower(mod, "echo-sword", new WeaponBlock
        {
            Name = "Echo Sword", Class = WeaponClass.Sword,
            Stats = new WeaponStats { Bonus = new Dictionary<EquipBonus, double> { [EquipBonus.CritChanceMelee] = 0.08, [EquipBonus.Of(_echo)] = 0.1 } },
        }).Low.Json;
        var text = j.ToJsonString();
        Assert.Contains("impactValues.0x7a1297c6", text);
        Assert.DoesNotContain("\"impactValues.\"", text);
        Assert.NotNull(j["onHitProgram"]);
        var listing = Listing(mod);
        Assert.Contains("applyAttributeValue(", listing);
        Assert.Contains("revertApplyAttributeValue(", listing);
        Assert.True(Holds(mod, _echo.Guid), listing);
        Assert.DoesNotContain(_echo.Guid.ToString(), j["rowMerge"]?.ToJsonString() ?? "");   // no tooltip row: the line is Kiln's
    }

    [Fact]
    public void A_spell_with_a_mod_attribute_bonus_runs_a_worn_program_and_names_no_equipment_impact()
    {
        // spells-registry-builder review: the worn program follows every impact slot, the spell's (10) too; the equipment impact is only
        // for the game's configs
        var mod = new ModBlocks(Mod, 1) { ManifestClients = "mod" };
        var j = Compiler.Lower(mod, "echo-spell", new SpellBlock
        {
            Name = "Echo Spell", Cast = new CastBlock { ManaCost = 5 },
            Delivery = new ProjectileBlock { Speed = 40, OnHit = [new EffectBlock { Damage = Damage.Fire(10) }] },
            Bonus = new Dictionary<EquipBonus, double> { [EquipBonus.Of(_rage)] = 3 },
        }).Low.Json;
        Assert.NotNull(j["onHitProgram"]);
        Assert.True(Holds(mod, _rage.Guid), Listing(mod));
        Assert.False(j["items"]![0]!["refs"]!.AsObject().ContainsKey("equipment.impactEntity"), "no game config: no equipment impact");
    }

    [Fact]
    public void A_wand_with_a_mod_attribute_bonus_runs_a_worn_program()
    {
        var mod = new ModBlocks(Mod, 1) { ManifestClients = "mod" };
        var j = Compiler.Lower(mod, "echo-wand", new WandBlock
        {
            Name = "Echo Wand",
            Stats = new WeaponStats { Bonus = new Dictionary<EquipBonus, double> { [EquipBonus.Of(_rage)] = 3 } },
            Primary = new WandAttack { Cast = new CastBlock { ManaCost = 5 }, Delivery = new ProjectileBlock { Speed = 40, OnHit = [new EffectBlock { Damage = Damage.Fire(10) }] } },
        }).Low.Json;
        Assert.DoesNotContain("\"impactValues.\"", j.ToJsonString());
        Assert.NotNull(j["onHitProgram"]);
        Assert.True(Holds(mod, _rage.Guid), Listing(mod));
    }

    // the items registry sets the game's item configs: a mod attribute on a game item is refused in words, never an empty config
#pragma warning disable KILNX031
    [Fact]
    public void The_items_registry_refuses_a_mod_attribute_in_words()
    {
        var item = new Kiln.Registry.ItemEntry(new Kiln.Registry.RegistryId("game:weapon_t1_1h_sword_01"), new NoCells());
        var e = Assert.Throws<ArgumentException>(() => item.Bonus(EquipBonus.Of(_echo), 0.1));
        Assert.Contains("mod's own attribute", e.Message);
        Assert.Null(item.Bonus(EquipBonus.Of(_echo)));
    }

    private sealed class NoCells : Kiln.Registry.IRegistryCells
    {
        public bool TryGet(int field, int index, out object? value) { value = null; return false; }
        public void Set(int field, int index, object? value) => throw new InvalidOperationException("no write expected");
        public int Count(int listField) => 0;
        public void ListOp(int listField, Kiln.Registry.RegistryListOp op, IReadOnlyList<object?> values) { }
        public IReadOnlyList<Kiln.Registry.RegistryRawValue> MapCells(int mapField) => [];
        public void SetKey(int mapField, string key, object? value) => throw new InvalidOperationException("no write expected");
    }
#pragma warning restore KILNX031

    [Fact]
    public void A_whole_attribute_refuses_a_fraction()
    {
        var mod = new ModBlocks(Mod, 1) { ManifestClients = "mod" };
        Assert.Throws<BlockError>(() => Compiler.Lower(mod, "ring", new ArmorBlock
        {
            Name = "Rage Ring",
            Slot = ArmorSlot.Ring,
            Stats = new ArmorStats { Bonus = new Dictionary<EquipBonus, double> { [EquipBonus.Of(_rage)] = 1.5 } },
        }));
    }

    [Fact]
    public void The_tooltip_line_reads_as_the_attribute_shows()
    {
        Assert.Equal("+15% Spell Echo", ModAttributeTooltips.Text(Stat.Of(_echo), 0.15));
        Assert.Equal("-5% Spell Echo", ModAttributeTooltips.Text(Stat.Of(_echo), -0.05));
        Assert.Equal("+3 Rage", ModAttributeTooltips.Text(Stat.Of(_rage), 3));
        Assert.Equal("+20% Rage (base)", ModAttributeTooltips.Text(Stat.Of(_rage, ModAttributeSlot.Multiplier), 0.2));
    }
}
