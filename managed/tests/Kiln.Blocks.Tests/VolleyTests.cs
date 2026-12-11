// SPDX-License-Identifier: MIT
// ProjectileBlock.Count/Spread (K7): which shots take a count, what a block registers, and the table the OnRelease handler reads.
using System.Text.Json.Nodes;
using Xunit;

namespace Kiln.BlockTests;

[Collection("volleys")]
public sealed class VolleyTests
{
    [Fact]
    public void A_spells_count_is_its_items_and_a_wand_attacks_its_sequences()
    {
        var spell = Compiler.Lower(ItemCompileGoldenTests.NewMod(), "fan", BlockJson.Parse<SpellBlock>("""
            { "name": "Fan", "cast": { "manaCost": 5 }, "delivery": { "type": "projectile", "count": 5, "spread": 12, "onHit": [ { "damage": { "fire": 4 } } ] } }
            """));
        var v = spell.Low.Json["volley"]!;
        Assert.Equal($"0x{spell.Handle.Id:x8}", (string?)v["item"]);
        Assert.Equal("0x00000000", (string?)v["sequence"]);
        Assert.Equal(5, (int)v["count"]!);
        Assert.Equal(12f, (float)v["spread"]!);

        var wand = Compiler.Lower(ItemCompileGoldenTests.NewMod(), "fan-wand", new WandBlock
        {
            Name = "Fan Wand", Stats = new WeaponStats { Level = 5, Rarity = Rarity.Uncommon },
            Primary = new WandAttack { Cast = new CastBlock { ManaCost = 6 }, Delivery = new ProjectileBlock { Count = 3, OnHit = [new EffectBlock { Damage = Damage.Fire(2) }] } },
        });
        var w = wand.Low.Json["volley"]!;
        Assert.Equal("0x00000000", (string?)w["item"]);
        Assert.NotEqual("0x00000000", (string?)w["sequence"]);
    }

    [Fact]
    public void A_count_is_only_for_a_shot_the_game_fires_and_within_its_limit()
    {
        var e = Assert.Throws<BlockError>(() => Compiler.Lower(ItemCompileGoldenTests.NewMod(), "a", new AbilityBlock
        {
            Name = "A", Delivery = new ProjectileBlock { Count = 3, OnHit = [new EffectBlock { Heal = 1 }] },
        }));
        Assert.Equal("delivery.count", e.Field);
        var big = Assert.Throws<BlockError>(() => Compiler.Lower(ItemCompileGoldenTests.NewMod(), "s", new SpellBlock
        {
            Name = "S", Cast = new CastBlock { ManaCost = 1 }, Delivery = new ProjectileBlock { Count = 256, OnHit = [new EffectBlock { Heal = 1 }] },
        }));
        Assert.Equal("delivery.count", big.Field);
        // a plain projectile registers nothing
        Assert.Null(Compiler.Lower(ItemCompileGoldenTests.NewMod(), "p", new SpellBlock
        {
            Name = "P", Cast = new CastBlock { ManaCost = 1 }, Delivery = new ProjectileBlock { OnHit = [new EffectBlock { Heal = 1 }] },
        }).Low.Json["volley"]);
    }

    [Fact]
    public void The_handler_finds_a_shot_by_its_item_else_by_its_sequence()
    {
        Volleys.Clear();
        Volleys.Set(0x11, 0, 5, 12);
        Volleys.Set(0, 0x22, 3, 5);
        Assert.Equal((5, 12f), Volleys.Find(0x11, 0x99));
        Assert.Equal((3, 5f), Volleys.Find(0x77, 0x22));
        Assert.Null(Volleys.Find(0x77, 0x99));
        Volleys.Set(0x11, 0, 1, 5);   // back to the game's own
        Assert.Null(Volleys.Find(0x11, 0x99));
        Volleys.Clear();
    }
}
