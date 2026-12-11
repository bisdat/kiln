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
        Volleys.Set("m", 0x11, 0, 5, 12);
        Volleys.Set("m", 0, 0x22, 3, 5);
        Assert.Equal((5, 12f), Volleys.Find(0x11, 0x99));
        Assert.Equal((3, 5f), Volleys.Find(0x77, 0x22));
        Assert.Null(Volleys.Find(0x77, 0x99));
        Volleys.Set("m", 0x11, 0, 1, 5);   // back to the game's own
        Assert.Null(Volleys.Find(0x11, 0x99));
        Volleys.Set("m", 0x11, 0, 1, 20);  // a spread with one projectile turns nothing: nothing kept
        Assert.Null(Volleys.Find(0x11, 0x99));
        Volleys.Clear();
    }

    [Fact]
    public void A_spread_alone_registers_nothing()
    {
        Assert.Null(Compiler.Lower(ItemCompileGoldenTests.NewMod(), "p", new SpellBlock
        {
            Name = "P", Cast = new CastBlock { ManaCost = 1 }, Delivery = new ProjectileBlock { Spread = 20, OnHit = [new EffectBlock { Heal = 1 }] },
        }).Low.Json["volley"]);
        // and on a delivery Kiln spawns it is no error: there is nothing to fan out
        Compiler.Lower(ItemCompileGoldenTests.NewMod(), "a", new AbilityBlock { Name = "A", Delivery = new ProjectileBlock { Spread = 20, OnHit = [new EffectBlock { Heal = 1 }] } });
    }

    [Fact]
    public void A_reload_or_an_unload_forgets_the_mods_counts_and_no_one_elses()
    {
        Volleys.Clear();
        Volleys.Set("a", 0x11, 0, 5, 12);
        Volleys.Set("volley-reset-test", 0x12, 0, 3, 5);
        Volleys.Forget("a");
        Assert.Null(Volleys.Find(0x11, 0));
        Assert.Equal((3, 5f), Volleys.Find(0x12, 0));
        // the ledger's reset (a reload's new owner, an unload) is what forgets them
        var mod = new ModBlocks("volley-reset-test", 1);
        mod.Reset();
        Assert.Null(Volleys.Find(0x12, 0));
        Volleys.Clear();
    }

    [Fact]
    public unsafe void The_blocks_count_is_the_shots_base_and_runs_before_other_handlers()
    {
        // first of all OnRelease handlers: a mod's "two more" (e.Count += 2) adds to the block's count, whichever was added first
        Assert.Equal(int.MaxValue, Volleys.Priority);
        Volleys.Clear();
        Volleys.Set("m", 0x11, 0, 5, 12);
        var ev = new ReleaseNative.Event
        {
            Size = (uint)sizeof(ReleaseNative.Event), Flags = ReleaseNative.FlagOwnProjectile | ReleaseNative.FlagProjectile, Ammo = 0x11, GameCount = 1, Count = 1,
            Spread = ReleaseNative.DefaultSpread,
        };
        var e = new ReleaseEvent(&ev);
        Volleys.OnRelease(ref e);
        Assert.Equal(5, ev.Count);
        Assert.Equal(12f, ev.Spread);
        Assert.Equal(0, ev.Consume);   // the extra ones are free
        // a Multi Shot skill's event keeps the game's
        var skill = ev with { RequiredSkill = 0xbd804792u, Count = 1, Spread = ReleaseNative.DefaultSpread };
        var s = new ReleaseEvent(&skill);
        Volleys.OnRelease(ref s);
        Assert.Equal(1, skill.Count);
        Volleys.Clear();
    }
    [Fact]
    public unsafe void A_wand_attacks_multishot_and_its_projectiles_count_multiply()
    {
        // Multishot 3 (attr-gear: the spawn event's own count, the damage split three ways) and Count 4 (a volley per projectile the game fires):
        // 12 projectiles of a third each. Neither is refused (mechanism, not policy); this pins the count so it does not change silently.
        var mod = ItemCompileGoldenTests.NewMod();
        var wand = Compiler.Lower(mod, "fan-triple", new WandBlock
        {
            Name = "Fan Triple", Stats = new WeaponStats { Level = 5, Rarity = Rarity.Uncommon },
            Primary = new WandAttack
            {
                Cast = new CastBlock { ManaCost = 6 }, Multishot = 3,
                Delivery = new ProjectileBlock { Count = 4, Spread = 6, OnHit = [new EffectBlock { Damage = Damage.Fire(9) }] },
            },
        });
        var rules = wand.Low.Json["sequenceRules"]!["primary"]!.AsObject();
        Assert.Equal(3, (int)rules["events[SpawnEntityEvent#0].minSpawnCount"]!);
        Assert.Equal(3, (int)rules["events[SpawnEntityEvent#0].maxSpawnCount"]!);
        var v = wand.Low.Json["volley"]!;
        Assert.Equal(4, (int)v["count"]!);
        var sequence = Convert.ToUInt32((string)v["sequence"]!, 16);
        Assert.NotEqual(0u, sequence);
        Assert.Contains(mod.Programs.Values, p => p.Blob.AsSpan().IndexOf(BitConverter.GetBytes(1f / 3)) >= 0);   // Multishot's share

        Volleys.Clear();
        Volleys.Set("m", 0, sequence, 4, 6);
        var ev = new ReleaseNative.Event
        {
            Size = (uint)sizeof(ReleaseNative.Event), Flags = ReleaseNative.FlagOwnProjectile | ReleaseNative.FlagProjectile, Weapon = 0x51, Sequence = sequence,
            GameCount = 3, Count = 3, Spread = ReleaseNative.DefaultSpread,
        };
        var e = new ReleaseEvent(&ev);
        Volleys.OnRelease(ref e);
        Assert.Equal(12, ev.Count);
        Assert.Equal(6f, ev.Spread);
        // a plain shot (the game's count 1) takes the block's count as it is
        var one = ev with { GameCount = 1, Count = 1, Spread = ReleaseNative.DefaultSpread };
        var o = new ReleaseEvent(&one);
        Volleys.OnRelease(ref o);
        Assert.Equal(4, one.Count);
        // and the product stops at the spawn event's 255
        Volleys.Set("m", 0, sequence, 100, 6);
        var big = ev with { GameCount = 3, Count = 3, Spread = ReleaseNative.DefaultSpread };
        var b = new ReleaseEvent(&big);
        Volleys.OnRelease(ref b);
        Assert.Equal(ReleaseEvent.MaxCount, big.Count);
        Volleys.Clear();
    }
}
