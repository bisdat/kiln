// SPDX-License-Identifier: MIT
using System.Linq;
using System.Reflection;
using Xunit;

namespace Kiln.AbilitiesTests;

[Collection("HitCauseTracker")]
public sealed class HitCauseTests : IDisposable
{
    private const uint SharedTotemProgramId = 996880756u;  // fire + ice totem shots share one program id

    public HitCauseTests()
    {
        HitCauseTracker.ResetForTest(deactivate: true);
        Spawn.SetOwnerTestSeams(null, null, null, null);
    }

    public void Dispose()
    {
        HitCauseTracker.ResetForTest(deactivate: true);
        Spawn.SetOwnerTestSeams(null, null, null, null);
    }

    [Fact]
    public void Fire_and_ice_totems_sharing_program_id_distinguish_cleanly()
    {
        var fireItem = new ItemId(10001);
        var iceItem = new ItemId(10002);
        var player1 = new EntityId(1);
        var player2 = new EntityId(2);
        var fireProj = new EntityId(2001);
        var fireTotem = new EntityId(2002);
        var fireShot = new EntityId(2003);
        var iceProj = new EntityId(2011);
        var iceTotem = new EntityId(2012);
        var iceShot = new EntityId(2013);

        HitCauseTracker.TestItemDisplayNameResolver = id => id == fireItem ? "Fire Totem Spell" : id == iceItem ? "Ice Totem Spell" : null;
        Abilities.EnableOwnerResolution();

        // Simulate multi-hop creation events observed by HitCauseTracker (even before hits fire).
        Spawn.EmitOwnerEventForTest(new EntitySpawnedByOwnerEvent(
            player1, player1, fireProj, Guid.NewGuid(), "Projectile_Thrown_Totem_Fire", fireItem, 0, 0, 0, 1, Spawn.OwnerFlagBrokenHierarchy, 10));
        Spawn.EmitOwnerEventForTest(new EntitySpawnedByOwnerEvent(
            player1, fireProj, fireTotem, Guid.NewGuid(), "Player_Ally_Totem_Projectile_Fire", fireItem, 51, 0x1eddccf9, 0, 2, Spawn.OwnerFlagBrokenHierarchy, 11));
        Spawn.EmitOwnerEventForTest(new EntitySpawnedByOwnerEvent(
            player1, fireTotem, fireShot, Guid.NewGuid(), "Generic_Empty", fireItem, 77, SharedTotemProgramId, 0, 2, 0, 12));

        Spawn.EmitOwnerEventForTest(new EntitySpawnedByOwnerEvent(
            player2, player2, iceProj, Guid.NewGuid(), "Projectile_Thrown_Totem_Ice", iceItem, 0, 0, 0, 1, Spawn.OwnerFlagBrokenHierarchy, 10));
        Spawn.EmitOwnerEventForTest(new EntitySpawnedByOwnerEvent(
            player2, iceProj, iceTotem, Guid.NewGuid(), "Player_Ally_Totem_Projectile_Ice", iceItem, 52, 0x22222222, 0, 2, Spawn.OwnerFlagBrokenHierarchy, 11));
        Spawn.EmitOwnerEventForTest(new EntitySpawnedByOwnerEvent(
            player2, iceTotem, iceShot, Guid.NewGuid(), "Generic_Empty", iceItem, 88, SharedTotemProgramId, 0, 2, 0, 12));

        // Shots arrive with Attacker = totem entity itself (Impact.Root = totem), Source = vanished shot entity, generic template.
        var fireCause = Abilities.CauseOf(fireTotem, fireShot, 77, SharedTotemProgramId);
        var iceCause = Abilities.CauseOf(iceTotem, iceShot, 88, SharedTotemProgramId);

        Assert.Equal(player1, fireCause.OwnerPlayer);
        Assert.Equal(HitCauseKind.Summon, fireCause.Kind);
        Assert.Equal(fireItem, fireCause.Item);
        Assert.Equal(0u, fireCause.SkillId);
        Assert.Equal(SharedTotemProgramId, fireCause.ProgramId);
        Assert.Equal("Player_Ally_Totem_Projectile_Fire", fireCause.TemplateName);
        Assert.Equal("Fire Totem Spell", fireCause.DisplayName);
        Assert.Equal(fireShot, fireCause.OriginEntity);

        Assert.Equal(player2, iceCause.OwnerPlayer);
        Assert.Equal(HitCauseKind.Summon, iceCause.Kind);
        Assert.Equal(iceItem, iceCause.Item);
        Assert.Equal(SharedTotemProgramId, iceCause.ProgramId);
        Assert.Equal("Player_Ally_Totem_Projectile_Ice", iceCause.TemplateName);
        Assert.Equal("Ice Totem Spell", iceCause.DisplayName);
    }

    [Fact]
    public void Direct_weapon_skips_generic_template_and_uses_item_display_name()
    {
        var sword = new ItemId(30001);
        var player = new EntityId(1);
        var impactEnt = new EntityId(4001);
        HitCauseTracker.TestItemDisplayNameResolver = id => id == sword ? "Sunforged Sword" : null;
        Abilities.EnableOwnerResolution();

        HitCauseTracker.RecordSyntheticSnapshot(new HitCauseTracker.SourceSnap
        {
            Entity = impactEnt,
            Spawner = player,
            OwnerPlayer = player,
            Item = sword,
            ImpactId = 410,
            ProgramId = 0x11223344,
            TemplateName = "Base_Impact_Equipment",
        });

        var cause = Abilities.CauseOf(player, impactEnt, 410, 0x11223344);
        Assert.Equal(player, cause.OwnerPlayer);
        Assert.Equal(HitCauseKind.Direct, cause.Kind);
        Assert.Equal(sword, cause.Item);
        Assert.Equal(0u, cause.SkillId);
        Assert.Null(cause.TemplateName);
        Assert.Equal("Sunforged Sword", cause.DisplayName);
    }

    [Fact]
    public void Skill_impact_sets_skill_kind_and_skill_id()
    {
        var player = new EntityId(3);
        var impactEnt = new EntityId(4100);
        HitCauseTracker.TestSkillDisplayNameResolver = id => id == 0x81d8b64f ? "Blink Attack" : null;
        Abilities.EnableOwnerResolution();

        HitCauseTracker.RecordSyntheticSnapshot(new HitCauseTracker.SourceSnap
        {
            Entity = impactEnt,
            Spawner = player,
            OwnerPlayer = player,
            SkillId = 0x81d8b64f,
            ImpactId = 411,
            ProgramId = 0x55667788,
            TemplateName = "Generic_Empty",
        });

        var cause = Abilities.CauseOf(player, impactEnt, 411, 0x55667788);
        Assert.Equal(player, cause.OwnerPlayer);
        Assert.Equal(HitCauseKind.Skill, cause.Kind);
        Assert.Equal(ItemId.None, cause.Item);
        Assert.Equal(0x81d8b64fu, cause.SkillId);
        Assert.Null(cause.TemplateName);
        Assert.Equal("Blink Attack", cause.DisplayName);
    }

    [Fact]
    public void Perk_proc_and_gem_effects_classify_accurately()
    {
        var player = new EntityId(4);
        var armor = new ItemId(50001);
        var perkEnt = new EntityId(4201);
        var procImpact = new EntityId(4202);
        var gem = new ItemId(50002);
        var gemImpact = new EntityId(4203);
        var gemBurst = new EntityId(4204);

        HitCauseTracker.TestItemDisplayNameResolver = id => id == armor ? "Warden Breastplate" : id == gem ? "Gem of Thunder" : null;
        Abilities.EnableOwnerResolution();
        HitCauseTracker.RecordEquipmentForTest(player, armor, new EntityId(4200), perkEntity: perkEnt, perkId: 99, gemItem: gem, gemEntity: gemImpact);

        // Perk proc impact spawned from perkEntity (transient entity resolved through equipment snapshot).
        HitCauseTracker.RecordSyntheticSnapshot(new HitCauseTracker.SourceSnap
        {
            Entity = procImpact,
            Spawner = perkEnt,
            OwnerPlayer = player,
            Item = armor,
            ImpactId = 420,
            IsProc = true,
            PerkId = 99,
            TemplateName = "Base_Impact_Equipment",
        });
        var proc = Abilities.CauseOf(player, procImpact, 420, 0);
        Assert.Equal(HitCauseKind.Proc, proc.Kind);
        Assert.Equal(armor, proc.Item);
        Assert.Equal(0u, proc.SkillId);
        Assert.Equal("Warden Breastplate", proc.DisplayName);

        // Gem effect spawned directly by gemImpact.
        HitCauseTracker.RecordSyntheticSnapshot(new HitCauseTracker.SourceSnap
        {
            Entity = gemBurst,
            Spawner = gemImpact,
            OwnerPlayer = player,
            Item = gem,
            ImpactId = 421,
            IsGem = true,
            TemplateName = "Generic_Empty",
        });
        var gemCause = Abilities.CauseOf(player, gemBurst, 421, 0);
        Assert.Equal(HitCauseKind.Gem, gemCause.Kind);
        Assert.Equal(gem, gemCause.Item);
        Assert.Equal("Gem of Thunder", gemCause.DisplayName);
    }

    [Fact]
    public void Buff_dot_inherits_owner_and_parent_item()
    {
        var player = new EntityId(5);
        var fireItem = new ItemId(10001);
        var totem = new EntityId(2050);
        HitCauseTracker.TestItemDisplayNameResolver = id => id == fireItem ? "Fire Totem Spell" : null;
        Abilities.EnableOwnerResolution();

        HitCauseTracker.RecordSyntheticSnapshot(new HitCauseTracker.SourceSnap
        {
            Entity = totem,
            Spawner = player,
            OwnerPlayer = player,
            Item = fireItem,
            TemplateName = "Player_Ally_Totem_Projectile_Fire",
            IsSummon = true,
        });
        HitCauseTracker.RecordBuffApplied(totem, impactId: 601, programId: 0xDEADBEEF, target: new EntityId(9001));

        // DoT ticks later after impact entity despawned, resolved by impactId 601.
        var dot = Abilities.CauseOf(totem, EntityId.None, 601, 0xDEADBEEF);
        Assert.Equal(player, dot.OwnerPlayer);
        Assert.Equal(HitCauseKind.DoT, dot.Kind);
        Assert.Equal(fireItem, dot.Item);
        Assert.Equal(0u, dot.SkillId);
        Assert.Equal("Fire Totem Spell", dot.DisplayName);
    }

    [Fact]
    public void Mod_origin_and_unknown_fallbacks_never_return_null_display_name()
    {
        var player = new EntityId(1);
        var modEntity = new EntityId(4300);
        Spawn.SetOwnerTestSeams(
            e => e == modEntity ? player : EntityId.None,
            null,
            null,
            e => e == modEntity);
        Abilities.EnableOwnerResolution();

        var modCause = Abilities.CauseOf(player, modEntity, 0, 0);
        Assert.Equal(HitCauseKind.Mod, modCause.Kind);
        Assert.Equal("Mod", modCause.DisplayName);

        var unkCause = Abilities.CauseOf(EntityId.None, new EntityId(77777), 0, 0);
        Assert.Equal(HitCauseKind.Unknown, unkCause.Kind);
        Assert.Equal("Unknown", unkCause.DisplayName);
    }

    [Fact]
    public void Cache_is_inactive_until_used_bounded_and_resets_cleanly()
    {
        Assert.False(HitCauseTracker.IsActive);
        Abilities.EnableOwnerResolution();
        Assert.True(HitCauseTracker.IsActive);

        for (uint i = 1; i <= HitCauseTracker.MaxSnapshots + 250; i++)
        {
            HitCauseTracker.RecordSyntheticSnapshot(new HitCauseTracker.SourceSnap
            {
                Entity = new EntityId(10000 + i),
                Spawner = new EntityId(1),
                OwnerPlayer = new EntityId(1),
                Item = new ItemId(500 + (i % 10)),
            });
        }
        // Eviction drops the oldest entry (10001) while keeping recent ones.
        Assert.Equal(EntityId.None, HitCauseTracker.TryGetCachedOwner(new EntityId(10001)));
        Assert.Equal(new EntityId(1), HitCauseTracker.TryGetCachedOwner(new EntityId(10000 + HitCauseTracker.MaxSnapshots + 250)));

        HitCauseTracker.ResetForTest(deactivate: true);
        Assert.False(HitCauseTracker.IsActive);
        Assert.Equal(EntityId.None, HitCauseTracker.TryGetCachedOwner(new EntityId(10000 + HitCauseTracker.MaxSnapshots + 250)));
    }

    [Fact]
    public void Same_step_impact_before_pre_drain_inherits_parent_totem_from_native_owner_info()
    {
        var fireItem = new ItemId(10001);
        var player1 = new EntityId(1);
        var fireTotem = new EntityId(2060);
        var shot = new EntityId(2061);
        HitCauseTracker.TestItemDisplayNameResolver = id => id == fireItem ? "Fire Totem Spell" : null;
        Spawn.SetOwnerTestSeams(
            e => e == fireTotem ? player1 : EntityId.None,
            e => e == fireTotem ? player1 : EntityId.None,
            (EntityId e, out SpawnOwnerRecord rec) =>
            {
                if (e == fireTotem)
                {
                    rec = new SpawnOwnerRecord(fireTotem, player1, player1, 2, 0, fireItem, 51, 0x1eddccf9, 0, 1,
                        Guid.Empty, "Player_Ally_Totem_Projectile_Fire", 11);
                    return true;
                }
                rec = default;
                return false;
            });

        Abilities.EnableOwnerResolution();
        // Simulate same-step StartImpact before Pre has drained EntitySpawnedByOwnerEvent for fireTotem.
        // In Combat.OnDamageCalculated, hit.Attacker is root owner player1 (not fireTotem) and Source is EntityId.None.
        HitCauseTracker.RecordImpactStarted(9001, SharedTotemProgramId, shot, fireTotem, player1);

        var cause = Abilities.CauseOf(player1, EntityId.None, 9001, SharedTotemProgramId);
        Assert.Equal(player1, cause.OwnerPlayer);
        Assert.Equal(HitCauseKind.Summon, cause.Kind);
        Assert.Equal(fireItem, cause.Item);
        Assert.Equal("Player_Ally_Totem_Projectile_Fire", cause.TemplateName);
        Assert.Equal("Fire Totem Spell", cause.DisplayName);
    }

    [Fact]
    public void SourceSnap_is_immutable_and_concurrent_readers_do_not_race_with_buff_updates()
    {
        var nonInitFields = typeof(HitCauseTracker.SourceSnap)
            .GetFields(BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic)
            .Where(f => !f.IsInitOnly)
            .ToArray();
        Assert.Empty(nonInitFields);

        var player = new EntityId(5);
        var fireItem = new ItemId(10001);
        var totem = new EntityId(2070);
        HitCauseTracker.TestItemDisplayNameResolver = id => id == fireItem ? "Fire Totem Spell" : null;
        Abilities.EnableOwnerResolution();

        HitCauseTracker.RecordSyntheticSnapshot(new HitCauseTracker.SourceSnap
        {
            Entity = totem,
            Spawner = player,
            OwnerPlayer = player,
            Item = fireItem,
            TemplateName = "Player_Ally_Totem_Projectile_Fire",
            IsSummon = true,
        });
        HitCauseTracker.RecordBuffApplied(totem, impactId: 601, programId: SharedTotemProgramId, target: new EntityId(9001));

        using var cts = new CancellationTokenSource();
        Exception? readerError = null;
        var readers = Enumerable.Range(0, 4).Select(_ => Task.Run(() =>
        {
            try
            {
                while (!cts.IsCancellationRequested)
                {
                    var c = Abilities.CauseOf(totem, EntityId.None, 601, SharedTotemProgramId);
                    if (c.DisplayName is null) throw new InvalidOperationException("DisplayName was null");
                    var o = Abilities.OwnerPlayerOf(totem);
                    if (o.IsNone) throw new InvalidOperationException("Owner lost under concurrent reads");
                }
            }
            catch (Exception ex)
            {
                Interlocked.CompareExchange(ref readerError, ex, null);
            }
        })).ToArray();

        for (var i = 0; i < 200; i++)
        {
            HitCauseTracker.RecordBuffApplied(totem, impactId: 601, programId: SharedTotemProgramId, target: new EntityId(9001 + (uint)i));
            HitCauseTracker.RecordEquipmentForTest(player, fireItem, new EntityId(4300 + (uint)(i % 16)));
        }
        cts.Cancel();
        Task.WaitAll(readers);
        Assert.Null(readerError);
    }

    [Fact]
    public void Off_tick_resolution_skips_tick_only_items_service_calls()
    {
        var tickReads = 0;
        HitCauseTracker.IsTickThread = () =>
        {
            Interlocked.Increment(ref tickReads);
            return false;
        };
        var player = new EntityId(1);
        var item = new ItemId(0x2b0cf1d5u);
        var ent = new EntityId(4400);
        Abilities.EnableOwnerResolution();
        HitCauseTracker.RecordSyntheticSnapshot(new HitCauseTracker.SourceSnap
        {
            Entity = ent,
            Spawner = player,
            OwnerPlayer = player,
            Item = item,
            ImpactId = 441,
            TemplateName = "Base_Impact_Equipment",
        });
        var before = Volatile.Read(ref tickReads);
        var cause = Abilities.CauseOf(player, ent, 441, 0);
        Assert.False(string.IsNullOrWhiteSpace(cause.DisplayName));
        Assert.True(Volatile.Read(ref tickReads) > before, "off-tick check must gate Items.Get path");
    }
}
