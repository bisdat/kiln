// SPDX-License-Identifier: MIT
// K5 and K6 (0.2.0-dev.32.37): a status's absorb shield and its controls. The status program signals its holder when it starts and ends; Kiln keeps a shield's pool
// per holder and takes each hit's damage from it first (EntityHurtEvent); a root is move-speed -1; a stun holds a creature still.
using Xunit;

namespace Kiln.BlockTests;

public sealed class StatusControlsTests
{
    private static ModBlocks NewMod() => ItemCompileGoldenTests.NewMod();

    private static ImpactSignalEvent Signal(uint tag, EntityId holder) =>
        new(new ImpactRef(1, 2, new EntityId(3000), holder), tag, 0, 0, BitConverter.GetBytes(holder.Value), 1);

    private static EntityHurtEvent Hit(EntityId target, int amount) => new(target, new EntityId(4000), EntityId.None, amount, 100, 100, false);

    [Fact]
    public void A_shield_takes_hits_until_its_pool_is_used_up_and_ends_with_its_status()
    {
        var tag = StatusControls.TagOf("controls-test", "shield-a");
        StatusControls.Add(tag, new StatusControls.Spec("controls-test", "shield-a", 30, null, null, false));
        var holder = new EntityId(2001);
        StatusControls.OnSignal(Signal(tag, holder));
        Assert.Equal(30, StatusControls.HeldOf(holder, tag)!.Pool);

        var first = Hit(holder, 20);
        StatusControls.OnHurt(first);
        Assert.Equal(0, first.Amount);
        Assert.Equal(10, StatusControls.HeldOf(holder, tag)!.Pool);

        var second = Hit(holder, 25);
        StatusControls.OnHurt(second);
        Assert.Equal(15, second.Amount);
        Assert.Equal(0, StatusControls.HeldOf(holder, tag)!.Pool);

        var other = Hit(new EntityId(2002), 9);   // someone without it
        StatusControls.OnHurt(other);
        Assert.Equal(9, other.Amount);

        StatusControls.OnSignal(Signal(tag | StatusControls.EndBit, holder));
        Assert.Null(StatusControls.HeldOf(holder, tag));
        var after = Hit(holder, 5);
        StatusControls.OnHurt(after);
        Assert.Equal(5, after.Amount);
        StatusControls.Forget("controls-test");
    }

    [Fact]
    public void A_new_start_fills_the_pool_again_and_forgetting_the_mod_lets_go()
    {
        var tag = StatusControls.TagOf("controls-test2", "shield-b");
        StatusControls.Add(tag, new StatusControls.Spec("controls-test2", "shield-b", 10, null, null, false));
        var holder = new EntityId(2003);
        StatusControls.OnSignal(Signal(tag, holder));
        StatusControls.OnHurt(Hit(holder, 8));
        Assert.Equal(2, StatusControls.HeldOf(holder, tag)!.Pool);
        StatusControls.OnSignal(Signal(tag, holder));
        Assert.Equal(10, StatusControls.HeldOf(holder, tag)!.Pool);
        StatusControls.Forget("controls-test2");
        Assert.Null(StatusControls.HeldOf(holder, tag));
        Assert.Null(StatusControls.SpecOf(tag));
    }

    [Fact]
    public void A_shield_of_some_types_takes_only_their_share()
    {
        var parts = new DamageVector([0.5f, 0, 0, 0.5f]);   // half cut, half fire
        var byType = DamageAmounts.Scale(parts, 40);
        Assert.Equal(20, StatusControls.Takes(byType, 40, [DamageType.Fire]));
        Assert.Equal(40, StatusControls.Takes(byType, 40, [DamageType.Fire, DamageType.Cut]));
        Assert.Equal(0, StatusControls.Takes(byType, 40, [DamageType.Ice]));
        Assert.Equal(40, StatusControls.Takes(byType, 40, null));
    }

    [Fact]
    public void Tags_are_stable_and_never_shared()
    {
        var a = StatusControls.TagOf("controls-test3", "x");
        Assert.Equal(a, StatusControls.TagOf("controls-test3", "x"));
        Assert.NotEqual(a, StatusControls.TagOf("controls-test3", "y"));
        Assert.Equal(StatusControls.TagBit, a & 0xFFFF0000);
        Assert.Equal(0u, a & StatusControls.EndBit);
    }

    private static string Listing(ModBlocks mod, string key) => mod.Programs.Values.Single(p => p.Key == key).Listing;

    [Fact]
    public void A_shield_status_signals_its_start_and_end_and_has_an_onAbsorb_program()
    {
        var mod = NewMod();
        Compiler.Lower(mod, "ward", BlockJson.Parse<StatusBlock>(
            """{ "name": "Ward", "seconds": 10, "absorbs": { "amount": 50, "types": ["fire", "fog"], "onAbsorb": [ { "damage": { "fire": 5 } } ] } }"""));
        var status = Listing(mod, "ward.status");
        Assert.Contains("statusStarted", status);
        Assert.Contains("statusEnded", status);
        Assert.Contains("applyDamage", Listing(mod, "ward.absorb"));
    }

    [Fact]
    public void Root_and_stun_take_move_speed_and_a_stun_signals()
    {
        var mod = NewMod();
        Compiler.Lower(mod, "snare", new StatusBlock { Name = "Snare", Seconds = 3, Controls = StatusControl.Root });
        Assert.Contains("applyAttributeValue", Listing(mod, "snare.status"));
        Assert.DoesNotContain("statusStarted", Listing(mod, "snare.status"));
        Compiler.Lower(mod, "daze", BlockJson.Parse<StatusBlock>("""{ "name": "Daze", "seconds": 2, "controls": "stun" }"""));
        Assert.Contains("statusStarted", Listing(mod, "daze.status"));
        Assert.Contains("applyAttributeValue", Listing(mod, "daze.status"));
        var e = Assert.Throws<BlockError>(() => Compiler.Lower(mod, "both", new StatusBlock { Name = "B", Seconds = 1, Controls = StatusControl.Root, Modifies = { [Stat.MoveSpeed] = -0.5 } }));
        Assert.Contains("controls", e.Message);
    }

    [Theory]
    [InlineData("""{ "name": "W", "seconds": 1, "absorbs": { "amount": 0 } }""", "absorbs.amount")]
    [InlineData("""{ "name": "W", "seconds": 1, "absorbs": { "amount": 5, "types": [] } }""", "absorbs.types")]
    public void Shield_mistakes_are_refused_by_field(string json, string field)
    {
        var e = Assert.Throws<BlockError>(() => Compiler.Lower(NewMod(), "w", BlockJson.Parse<StatusBlock>(json)));
        Assert.Contains(field, e.Message);
    }

    [Fact]
    public void Long_stun_and_the_other_reactions_are_flinches()
    {
        Assert.Equal((int)HitReaction.LongStun, (int)Flinch.LongStun);
        Assert.Equal((int)HitReaction.TrapStun, (int)Flinch.TrapStun);
        Assert.Equal((int)HitReaction.ThrowIntoAir, (int)Flinch.ThrowIntoAir);
        Assert.Equal((int)HitReaction.Boss, (int)Flinch.Boss);
        Assert.Equal(Flinch.LongStun, BlockJson.Parse<EffectBlock>("""{ "flinch": "longStun" }""").Flinch);
    }
}
