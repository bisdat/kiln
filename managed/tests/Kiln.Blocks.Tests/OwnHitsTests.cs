// SPDX-License-Identifier: MIT
// debuff-perkhits (0.2.0-dev.32.37): the hits of a spell's or an item's own delivery are the caster's hits. Their attack kinds carry no
// AttackCategories.Other, the mark every on-hit trigger skips, so a perk's or a weapon's OnHit, OnKill and Leech run on all of them (a zone's
// ticks, a projectile's hits, a second damage), not only the spell's main hit. What a trigger does itself stays marked (its own effects, a
// status it applies, an ability it casts), so nothing an on-hit effect does runs it again. The game's answer is the lab's
// (mods/tests/blocks-abilities-test, PerkKilnHits.cs).
using Xunit;

namespace Kiln.BlockTests;

[Collection("raw gates")]
public sealed class OwnHitsTests
{
    private const byte Melee = 0x01, Magic = 0x04, Other = 0x10, Area = 0x20;

    private static BlockContext Ctx() => new(new ModBlocks("own-hits-test", 1), "spell nova");

    // on a target (a zone's, a beam's, a projectile's onHit, a trigger's)
    private static readonly IReadOnlyList<EffectRef> TwoHits =
    [
        new EffectBlock { Damage = new DamageBlock { Fire = 30 } },             // the main hit
        new EffectBlock { Damage = new DamageBlock { Fire = 5 } },              // a second hit of the spell's
        new EffectBlock { Damage = new DamageBlock { Blunt = 2 }, Chance = 0.5 },  // a physical one
    ];
    // at a place (where a projectile lands): the same, on whoever stands near
    private static readonly IReadOnlyList<EffectRef> AreaHits = [new EffectBlock { Area = new AreaBlock { Radius = 3, Effects = TwoHits } }];

    private static byte[] Kinds(EffectEmitter e) => e.HitCategories.ToArray();

    [Fact]
    public void A_spells_own_delivery_marks_none_of_its_hits()
    {
        using (EffectEmitter.OwnHits(true))
        {
            var (_, _, e, _) = EffectEmitter.PointProgram(Ctx(), "p", AreaHits, "onImpact", primary: true);
            Assert.False(e.Marked);
            Assert.Equal(new byte[] { Magic | Area, Magic, Melee }, Kinds(e));
        }
        // the scope ends: what is made next is marked again
        Assert.True(EffectEmitter.DeliveryMarked);
    }

    [Fact]
    public void Any_other_delivery_marks_every_hit_but_the_main_one_as_before()
    {
        var (_, _, e, _) = EffectEmitter.PointProgram(Ctx(), "p", AreaHits, "onImpact", primary: true);
        Assert.True(e.Marked);
        Assert.Equal(new byte[] { Magic | Area, Magic | Other, Melee | Other }, Kinds(e));
        var (_, _, ability, _) = EffectEmitter.DeliveryProgram(Ctx(), "z", new ZoneBlock { Radius = 3, Seconds = 2, Effects = TwoHits }, "delivery", null, "onCast", false);
        Assert.All(ability.HitCategories, c => Assert.Equal(Other, c & Other));
    }

    [Fact]
    public void LowerDelivery_marks_by_whose_delivery_it_is_and_puts_the_scope_back()
    {
        var ctx = Ctx();
        var zone = new ZoneBlock { Radius = 3, Seconds = 2, Effects = TwoHits };
        var own = Compiler.LowerDelivery(ctx, new Lowered(ctx.Mod), "own", "own", zone, "delivery", primary: false, ownHits: true);
        Assert.Equal(new byte[] { Magic, Magic, Melee }, Kinds(own.Emitter));
        Assert.True(EffectEmitter.DeliveryMarked);
        var ability = Compiler.LowerDelivery(ctx, new Lowered(ctx.Mod), "ability", "ability", zone, "delivery", primary: false);
        Assert.Equal(new byte[] { Magic | Other, Magic | Other, Melee | Other }, Kinds(ability.Emitter));
        // a projectile's onHit runs in its flight program, its onImpact in the place's: both are the spell's own
        var bolt = new ProjectileBlock { OnHit = [new EffectBlock { Damage = new DamageBlock { Ice = 9 } }], OnImpact = AreaHits };
        var p = Compiler.LowerDelivery(ctx, new Lowered(ctx.Mod), "bolt", "bolt", bolt, "delivery", ownHits: true);
        Assert.DoesNotContain(p.Emitter.HitCategories, c => (c & Other) != 0);
        using (EffectEmitter.OwnHits(true))
        {
            var (_, _, flight, _) = EffectEmitter.ProjectileProgram(ctx, "f", null, "onCast", bolt.OnHit, "onHit", primary: false);
            Assert.Equal(new byte[] { Magic }, Kinds(flight));
        }
    }

    [Fact]
    public void A_trigger_and_a_status_mark_their_hits_even_inside_a_spells_lowering()
    {
        using (EffectEmitter.OwnHits(true))
        {
            // a perk's, a weapon's or a talent's onHit: its own damage never runs it again
            var (_, _, w, listing) = EffectEmitter.WielderProgram(Ctx(), "w", TwoHits, "onHit", null, null, null, null);
            Assert.True(w.Marked);
            Assert.All(w.HitCategories, c => Assert.Equal(Other, c & Other));
            // and it skips every marked hit it reads
            Assert.Contains("hasAttackCategory(marked, no, hitCategory)", listing);
            // a status's programs, a shield's, an NPC rule's: made with the plain constructor, marked
            Assert.True(new EffectEmitter(new ProgramBuilder("s"), Ctx()).Marked);
        }
    }

    // review (debuff-perkhits): the chain perk -> status -> its damaging tick -> perk. The perk's onHit applies a status whose ticks (and
    // apply and expiry) deal damage; every one of those hits carries Other, which the perk's program skips, so the status never runs
    // the perk again. An inline status compiles where it is first used, here inside a spell's own delivery (its hits unmarked): the
    // status's program stays marked all the same.
    private static StatusBlock Scorch() => new()
    {
        Name = "Scorch", Seconds = 4, TickEvery = 0.5,
        OnApply = [new EffectBlock { Damage = new DamageBlock { Fire = 1 } }],
        OnTick = [new EffectBlock { Damage = new DamageBlock { Fire = 3 } }, new EffectBlock { Damage = new DamageBlock { Cut = 2 } }],
        OnExpire = [new EffectBlock { Damage = new DamageBlock { Fire = 4 } }],
    };

    [Fact]
    public void A_perks_onHit_status_with_a_damaging_tick_never_runs_the_perk_again()
    {
        var ctx = Ctx();
        using (EffectEmitter.OwnHits(true))
        {
            // the status's program: all four of its hits marked, even made while a spell's own delivery is lowered
            var (_, _, status, _) = EffectEmitter.StatusProgram(ctx, "scorch", Scorch());
            Assert.True(status.Marked);
            Assert.Equal(new byte[] { Magic | Other, Magic | Other, Melee | Other, Magic | Other }, Kinds(status));
            // the perk's onHit that applies it (and hits itself): its own hits marked, and it skips every marked hit it reads
            var (_, _, perk, listing) = EffectEmitter.WielderProgram(ctx, "thirst",
                [new EffectBlock { Damage = new DamageBlock { Ice = 2 }, Applies = new StatusApply { Status = Scorch() } }], "onHit", null, null, null, null);
            Assert.Equal(new byte[] { Magic | Other }, Kinds(perk));
            Assert.Contains("applyBuff(", listing);
            Assert.Contains("hasAttackCategory(marked, no, hitCategory)", listing);
        }
    }

    [Fact]
    public void An_inline_status_a_spells_delivery_applies_compiles_marked_and_the_scope_stays_the_spells()
    {
        var ctx = Ctx();
        var zone = new ZoneBlock
        {
            Radius = 3, Seconds = 2,
            Effects = [new EffectBlock { Damage = new DamageBlock { Fire = 6 }, Applies = new StatusApply { Status = Scorch() } }, new EffectBlock { Damage = new DamageBlock { Fire = 8 } }],
        };
        var own = Compiler.LowerDelivery(ctx, new Lowered(ctx.Mod), "own", "own", zone, "delivery", primary: false, ownHits: true);
        // the zone's hits, the one after the inline status's compile included, are the spell's own
        Assert.Equal(new byte[] { Magic, Magic }, Kinds(own.Emitter));
        Assert.Contains(ctx.Mod.Handles.Values, h => h is BlockHandle<StatusBlock> { Block.Name: "Scorch" });
        Assert.True(EffectEmitter.DeliveryMarked);
    }

    [Fact]
    public void A_held_beam_of_a_spell_is_the_spells_own()
    {
        var ctx = Ctx();
        using (EffectEmitter.OwnHits(true))
        {
            var (_, _, e, _) = EffectEmitter.ChannelBeamProgram(ctx, "lance", new BeamBlock { TickEvery = 0.25, Effects = TwoHits }, "delivery", null, "onCast", false);
            Assert.Equal(new byte[] { Magic, Magic, Melee }, Kinds(e));
            Assert.DoesNotContain(e.HitCategories, c => (c & Other) != 0);
        }
        var (_, _, marked, _) = EffectEmitter.ChannelBeamProgram(ctx, "lance", new BeamBlock { TickEvery = 0.25, Effects = TwoHits }, "delivery", null, "onCast", false);
        Assert.All(marked.HitCategories, c => Assert.Equal(Other, c & Other));
    }
}
