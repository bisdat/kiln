// SPDX-License-Identifier: MIT
using System.Reflection;
using Xunit;

namespace Kiln.Contract.Tests;

[Collection("SpawnOwnerContract")]
public sealed class SpawnOwnerContractTests : IDisposable
{
    public void Dispose()
    {
        HitCauseTracker.ResetForTest(deactivate: true);
        Spawn.SetOwnerTestSeams(null, null, null, null);
    }

    [Fact]
    public void Ownership_and_cause_apis_follow_server_and_thread_contracts()
    {
        Assert.NotNull(typeof(EntitySpawnedByOwnerEvent).GetCustomAttribute<ServerOnlyAttribute>());
        Assert.True(typeof(IEntityEvent).IsAssignableFrom(typeof(EntitySpawnedByOwnerEvent)));

        var ownerPlayerOfSpawn = typeof(Spawn).GetMethod(nameof(Spawn.OwnerPlayerOf), [typeof(EntityId)])!;
        Assert.NotNull(ownerPlayerOfSpawn.GetCustomAttribute<ServerOnlyAttribute>());
        Assert.NotNull(ownerPlayerOfSpawn.GetCustomAttribute<AnyThreadAttribute>());

        var spawnerOfSpawn = typeof(Spawn).GetMethod(nameof(Spawn.SpawnerOf), [typeof(EntityId)])!;
        Assert.NotNull(spawnerOfSpawn.GetCustomAttribute<ServerOnlyAttribute>());
        Assert.NotNull(spawnerOfSpawn.GetCustomAttribute<AnyThreadAttribute>());

        var ownerPlayerOfAbilities = typeof(Abilities).GetMethod(nameof(Abilities.OwnerPlayerOf), [typeof(EntityId)])!;
        Assert.NotNull(ownerPlayerOfAbilities.GetCustomAttribute<ServerOnlyAttribute>());
        Assert.NotNull(ownerPlayerOfAbilities.GetCustomAttribute<AnyThreadAttribute>());

        foreach (var causeOverload in typeof(Abilities).GetMethods().Where(m => m.Name == nameof(Abilities.CauseOf)))
        {
            Assert.NotNull(causeOverload.GetCustomAttribute<ServerOnlyAttribute>());
            Assert.NotNull(causeOverload.GetCustomAttribute<AnyThreadAttribute>());
        }

        Assert.Throws<ArgumentNullException>(() => Abilities.CauseOf((EntityDamagedEvent)null!));
        Assert.Throws<ArgumentNullException>(() => Abilities.CauseOf((EntityHurtEvent)null!));
    }

    [Fact]
    public void Offline_queries_return_none_or_unknown_without_throwing()
    {
        Assert.Equal(EntityId.None, Spawn.OwnerPlayerOf(EntityId.None));
        Assert.Equal(EntityId.None, Spawn.OwnerPlayerOf(new EntityId(5001)));
        Assert.Equal(new EntityId(1), Spawn.OwnerPlayerOf(new EntityId(1)));
        Assert.Equal(EntityId.None, Spawn.SpawnerOf(EntityId.None));
        Assert.Equal(EntityId.None, Spawn.SpawnerOf(new EntityId(5001)));
        Assert.Equal(EntityId.None, Abilities.OwnerPlayerOf(new EntityId(5001)));
        Assert.Equal(HitCauseKind.Unknown, Abilities.CauseOf(EntityId.None, new EntityId(5001), 0).Kind);
    }

    [Fact]
    public void Event_pipeline_wires_EntitySpawnedByOwnerEvent_and_CauseOf_overloads()
    {
        var player1 = new EntityId(1);
        var enemy = new EntityId(9001);
        var totem = new EntityId(2002);
        var shot = new EntityId(2003);
        var fireItem = new ItemId(10001);

        var received = new List<EntitySpawnedByOwnerEvent>();
        using var sub = Events.On<EntitySpawnedByOwnerEvent>(received.Add);
        Abilities.EnableOwnerResolution();

        var ev = new EntitySpawnedByOwnerEvent(player1, totem, shot, Guid.NewGuid(),
            "Player_Ally_Totem_Projectile_Fire", fireItem, 77, 996880756u, 0, 2, 0, 42);
        Spawn.EmitOwnerEventForTest(ev);

        var posted = Assert.Single(received);
        Assert.True(posted.Involves(player1));
        Assert.True(posted.Involves(totem));
        Assert.True(posted.Involves(shot));
        Assert.False(posted.Involves(enemy));

        CombatNative.Event rawDamaged;
        unsafe
        {
            rawDamaged = new CombatNative.Event
            {
                Size = (uint)sizeof(CombatNative.Event),
                Target = enemy.Value,
                Attacker = totem.Value,
                Source = shot.Value,
                Amount = 45,
                HealthBefore = 100,
                HealthAfter = 55,
                HealthMax = 100,
                ImpactId = 77,
            };
        }
        var damaged = new EntityDamagedEvent(rawDamaged);
        var causeDamaged = Abilities.CauseOf(damaged);
        Assert.Equal(player1, causeDamaged.OwnerPlayer);
        Assert.Equal(HitCauseKind.Summon, causeDamaged.Kind);
        Assert.Equal(fireItem, causeDamaged.Item);
        Assert.Equal(996880756u, causeDamaged.ProgramId);
        Assert.False(string.IsNullOrEmpty(causeDamaged.DisplayName));

        var hurt = new EntityHurtEvent(rawDamaged, default);
        var causeHurt = Abilities.CauseOf(hurt);
        Assert.Equal(player1, causeHurt.OwnerPlayer);
        Assert.Equal(HitCauseKind.Summon, causeHurt.Kind);
    }
}
