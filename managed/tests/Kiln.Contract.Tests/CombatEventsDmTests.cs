// SPDX-License-Identifier: MIT
// Red-first contract tests for DM-1 combat event extensions:
// - EntityDamagedEvent: ImpactId, ProgramId, DamageByType (overkill-clamped & unattributed fallback), OwnerPlayer, unheld dispatch
// - PendingHitEvent: ProgramId and OwnerPlayer (including Combat.OwnerPlayerResolver delegation)
// - EntityHealEvent: HealthAfter, EffectiveAmount, Overheal across normal, overheal, above-max, Amount edits, Cancel, unknown health, and all 4 HealCauses
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Kiln;
using Xunit;

namespace Kiln.Contract.Tests;

[Collection("damage")]
public sealed unsafe class CombatEventsDmTests : FakeTableTest
{
    private static delegate* unmanaged[Cdecl]<CombatNative.Event*, uint, void*, uint> _listener;
    private static void* _listenerUser;
    private static readonly List<(uint[] Ids, uint Interest)> HoldPushes = [];
    private static int _healthCurrent;
    private static int _healthMax;
    private static ulong _partsEventId;
    private static readonly float[] PartsWeights = new float[DamageNative.Types];
    private static bool _damageAvailable = true;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeSetListener(delegate* unmanaged[Cdecl]<CombatNative.Event*, uint, void*, uint> fn, void* user)
    {
        _listener = fn;
        _listenerUser = user;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeStatus(CombatNative.Status* s)
    {
        s->Health = 1;
        s->Hits = 1;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeAttributeIds(uint attr, CombatNative.AttributeIds* ids) => 3;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeGetHealth(uint e, CombatNative.Health* h)
    {
        h->Size = (uint)sizeof(CombatNative.Health);
        h->Current = _healthCurrent;
        h->Max = _healthMax;
        h->Dead = _healthCurrent < 1 ? (byte)1 : (byte)0;
        h->HasActor = 1;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeHeal(uint e, int amount, int* healed)
    {
        var before = _healthCurrent;
        var after = _healthMax > 0 ? Math.Min(_healthMax, before + amount) : before + amount;
        _healthCurrent = after;
        *healed = Math.Max(0, after - before);
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeHoldFilter(uint* entities, uint count, uint interest)
    {
        var ids = new uint[count];
        for (var i = 0; i < (int)count; i++) ids[i] = entities[i];
        HoldPushes.Add((ids, interest));
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeParts(ulong id, float* values, uint count)
    {
        if (!_damageAvailable || id == 0 || id != _partsEventId || count != DamageNative.Types) return 2;
        for (var i = 0; i < DamageNative.Types; i++) values[i] = PartsWeights[i];
        return 0;
    }

    public CombatEventsDmTests()
    {
        _listener = null;
        _listenerUser = null;
        HoldPushes.Clear();
        _healthCurrent = 50;
        _healthMax = 100;
        _partsEventId = 0;
        Array.Clear(PartsWeights);
        _damageAvailable = true;
        Combat.OwnerPlayerResolver = null;

        var c = Alloc<CombatNative.TableV3>();
        c->V2.V1.Header = new ServiceHeader { Size = (uint)sizeof(CombatNative.TableV3), Version = 1 };
        c->V2.V1.SetListener = &FakeSetListener;
        c->V2.V1.GetStatus = &FakeStatus;
        c->V2.V1.GetHealth = &FakeGetHealth;
        c->V2.V1.Heal = &FakeHeal;
        c->V2.AttributeIdsFn = &FakeAttributeIds;
        c->HoldFilter = &FakeHoldFilter;
        Swap(typeof(Combat), "_listening", 0);
        Serve("kiln.combat", (CombatNative.Table*)c, typeof(CombatNative), "_t");
        Combat.EnsureListener();

        var d = Alloc<DamageNative.Table>();
        d->Header = new ServiceHeader { Size = (uint)sizeof(DamageNative.Table), Version = 1 };
        d->EventParts = &FakeParts;
        Serve("kiln.combat.damage", d, typeof(DamageNative), "_t");
    }

    public override void Dispose()
    {
        Combat.OwnerPlayerResolver = null;
        base.Dispose();
    }

    private static uint PostNative(ref CombatNative.Event ev)
    {
        Combat.EnsureListener();
        fixed (CombatNative.Event* p = &ev)
            return _listener(p, 1, _listenerUser);
    }

    [Fact]
    public void EntityDamagedEvent_receives_impact_program_owner_and_scaled_types_without_hurt_hold()
    {
        var seen = new List<EntityDamagedEvent>();
        using var sub = Events.On<EntityDamagedEvent>(seen.Add);

        // Subscribing only to EntityDamagedEvent pushes Damaged interest without putting EntityDamagedEvent into HitWatch hold IDs.
        Assert.Contains(HoldPushes, p => (p.Interest & CombatNative.Mask(CombatNative.Damaged)) != 0);
        Assert.DoesNotContain(HoldPushes, p => (p.Interest & CombatNative.Mask(CombatNative.Hurt)) != 0);

        // Unheld game hit with overkill clamping: raw post-armour parts sum to 130 (Cut 32.5, Ice 97.5), target only lost 20 HP.
        _partsEventId = 701;
        PartsWeights[(int)DamageType.Cut] = 32.5f;
        PartsWeights[(int)DamageType.Ice] = 97.5f;
        var evNative = new CombatNative.Event
        {
            Size = (uint)sizeof(CombatNative.Event),
            Kind = CombatNative.Damaged,
            Id = 701,
            Target = 2000,
            Part = 2000,
            Attacker = 3,  // player id 1..1023
            Source = 500,
            Amount = 20,
            HealthBefore = 20,
            HealthAfter = 0,
            HealthMax = 100,
            HitFlags = (uint)HitFlags.KillingBlow,
            ImpactId = 0x1234ABCDu,
            ProgramId = 0x396274c4u,
            Origin = (byte)CombatOrigin.Game,
            Step = 12,
        };
        var nextInterest = PostNative(ref evNative);
        Assert.Equal(CombatNative.Mask(CombatNative.Damaged), nextInterest);

        var damaged = Assert.Single(seen);
        Assert.Equal(0x1234ABCDu, damaged.ImpactId);
        Assert.Equal(0x396274c4u, damaged.ProgramId);
        Assert.Equal(new EntityId(3), damaged.OwnerPlayer);
        Assert.Equal(5, damaged.DamageByType[DamageType.Cut]);
        Assert.Equal(15, damaged.DamageByType[DamageType.Ice]);
        Assert.Equal(20, damaged.DamageByType.Total);
        Assert.Equal(0, damaged.DamageByType.Unattributed);
    }

    [Fact]
    public void EntityDamagedEvent_for_held_modified_hit_kiln_true_damage_and_healing_hit()
    {
        var hurtSeen = new List<EntityHurtEvent>();
        var damagedSeen = new List<EntityDamagedEvent>();
        using var hurtSub = Events.On<EntityHurtEvent>(e =>
        {
            hurtSeen.Add(e);
            e.Amount = 40;
        });
        using var dmgSub = Events.On<EntityDamagedEvent>(damagedSeen.Add);

        _partsEventId = 801;
        PartsWeights[(int)DamageType.Fire] = 1f;
        PartsWeights[(int)DamageType.Lightning] = 3f;
        var hurtNative = new CombatNative.Event
        {
            Size = (uint)sizeof(CombatNative.Event),
            Kind = CombatNative.Hurt,
            Id = 801,
            Target = 2001,
            Part = 2002,
            Attacker = 4,
            Source = 400,
            Amount = 100,
            HealthBefore = 100,
            HealthMax = 100,
            ImpactId = 0xCAFEu,
            ProgramId = 0xAABBCCDDu,
            Origin = (byte)CombatOrigin.Game,
        };
        PostNative(ref hurtNative);
        Assert.Equal(40, hurtNative.Amount);
        var hurt = Assert.Single(hurtSeen);
        Assert.Equal(0xAABBCCDDu, hurt.ProgramId);
        Assert.Equal(new EntityId(4), hurt.OwnerPlayer);

        var damagedHeldNative = new CombatNative.Event
        {
            Size = (uint)sizeof(CombatNative.Event),
            Kind = CombatNative.Damaged,
            Id = 801,
            Target = 2001,
            Attacker = 4,
            Source = 400,
            Amount = 40,
            HealthBefore = 100,
            HealthAfter = 60,
            HealthMax = 100,
            ImpactId = 0xCAFEu,
            ProgramId = 0xAABBCCDDu,
            Origin = (byte)CombatOrigin.Game,
        };
        PostNative(ref damagedHeldNative);
        Assert.Equal(10, damagedSeen[0].DamageByType[DamageType.Fire]);
        Assert.Equal(30, damagedSeen[0].DamageByType[DamageType.Lightning]);
        Assert.Equal(40, damagedSeen[0].DamageByType.Total);
        Assert.Equal(0xAABBCCDDu, damagedSeen[0].ProgramId);
        Assert.Equal(0xCAFEu, damagedSeen[0].ImpactId);

        // Kiln true damage (ProgramId = 0, no damage parts) -> ProgramId 0 + Unattributed
        var kilnNative = new CombatNative.Event
        {
            Size = (uint)sizeof(CombatNative.Event),
            Kind = CombatNative.Damaged,
            Id = 802,
            Target = 2001,
            Attacker = 4,
            Source = 4,
            Amount = 25,
            HealthBefore = 60,
            HealthAfter = 35,
            HealthMax = 100,
            ImpactId = 0xcb000001u,
            ProgramId = 0,
            Origin = (byte)CombatOrigin.Kiln,
        };
        PostNative(ref kilnNative);
        Assert.Equal(0u, damagedSeen[1].ProgramId);
        Assert.Equal(25, damagedSeen[1].DamageByType.Unattributed);
        Assert.Equal(25, damagedSeen[1].DamageByType.Total);

        // Unavailable kiln.combat.damage falls back to Unattributed too
        _damageAvailable = false;
        _partsEventId = 803;
        var unavailableNative = new CombatNative.Event
        {
            Size = (uint)sizeof(CombatNative.Event),
            Kind = CombatNative.Damaged,
            Id = 803,
            Target = 2001,
            Attacker = 4,
            Amount = 12,
            ProgramId = 0,
            Origin = (byte)CombatOrigin.Game,
        };
        PostNative(ref unavailableNative);
        Assert.Equal(0u, damagedSeen[2].ProgramId);
        Assert.Equal(12, damagedSeen[2].DamageByType.Unattributed);

        // Healing hit landed (Amount < 0): DamageByType reads all zeros (no damage lost)
        _damageAvailable = true;
        _partsEventId = 804;
        var healDamagedNative = new CombatNative.Event
        {
            Size = (uint)sizeof(CombatNative.Event),
            Kind = CombatNative.Damaged,
            Id = 804,
            Target = 2001,
            Attacker = 4,
            Amount = -15,
            HealthBefore = 35,
            HealthAfter = 50,
            HealthMax = 100,
            HitFlags = (uint)HitFlags.Healing,
            Origin = (byte)CombatOrigin.Game,
        };
        PostNative(ref healDamagedNative);
        Assert.Equal(0, damagedSeen[3].DamageByType.Total);

        // Healing hit where health clamped down from above max (HitFlags.Healing with Amount > 0): DamageByType stays 0
        _partsEventId = 805;
        PartsWeights[(int)DamageType.Healing] = 30f;
        var healClampedDownNative = new CombatNative.Event
        {
            Size = (uint)sizeof(CombatNative.Event),
            Kind = CombatNative.Damaged,
            Id = 805,
            Target = 2001,
            Attacker = 4,
            Amount = 10,
            HealthBefore = 120,
            HealthAfter = 110,
            HealthMax = 100,
            HitFlags = (uint)HitFlags.Healing,
            Origin = (byte)CombatOrigin.Game,
        };
        PostNative(ref healClampedDownNative);
        Assert.Equal(0, damagedSeen[4].DamageByType.Total);
        Assert.Equal(0, damagedSeen[4].DamageByType.Unattributed);

        // Zero Amount: DamageByType reads all zeros
        _partsEventId = 806;
        PartsWeights[(int)DamageType.Cut] = 50f;
        var zeroDamagedNative = new CombatNative.Event
        {
            Size = (uint)sizeof(CombatNative.Event),
            Kind = CombatNative.Damaged,
            Id = 806,
            Target = 2001,
            Attacker = 4,
            Amount = 0,
            HealthBefore = 50,
            HealthAfter = 50,
            HealthMax = 100,
            Origin = (byte)CombatOrigin.Game,
        };
        PostNative(ref zeroDamagedNative);
        Assert.Equal(0, damagedSeen[5].DamageByType.Total);
    }

    [Fact]
    public void OwnerPlayer_defaults_to_player_attacker_and_uses_OwnerPlayerResolver_for_summons()
    {
        var dmgSeen = new List<EntityDamagedEvent>();
        var hurtSeen = new List<EntityHurtEvent>();
        using var sub1 = Events.On<EntityDamagedEvent>(dmgSeen.Add);
        using var sub2 = Events.On<EntityHurtEvent>(hurtSeen.Add);

        var summonId = new EntityId(9001);  // > 1023 -> IsPlayer is false
        var directCreatureNative = new CombatNative.Event
        {
            Size = (uint)sizeof(CombatNative.Event),
            Kind = CombatNative.Damaged,
            Target = 2000,
            Attacker = summonId.Value,
            Source = 9002,
            Amount = 10,
            ImpactId = 0x55u,
        };
        PostNative(ref directCreatureNative);
        Assert.Equal(EntityId.None, dmgSeen[0].OwnerPlayer);

        // Register custom summon/totem/skull resolver
        (EntityId Attacker, EntityId Source, uint Impact)? capturedArgs = null;
        Combat.OwnerPlayerResolver = (attacker, source, impact) =>
        {
            capturedArgs = (attacker, source, impact);
            return attacker == summonId ? new EntityId(2) : EntityId.None;
        };

        var hurtNative = new CombatNative.Event
        {
            Size = (uint)sizeof(CombatNative.Event),
            Kind = CombatNative.Hurt,
            Target = 2000,
            Attacker = summonId.Value,
            Source = 9002,
            Amount = 10,
            ImpactId = 0x77u,
        };
        PostNative(ref hurtNative);
        Assert.Equal((summonId, new EntityId(9002), 0x77u), capturedArgs);
        Assert.Equal(new EntityId(2), hurtSeen[0].OwnerPlayer);

        PostNative(ref directCreatureNative);
        Assert.Equal(new EntityId(2), dmgSeen[1].OwnerPlayer);

        // Direct player attacker still resolves even if custom resolver returns None
        var playerHit = new CombatNative.Event
        {
            Size = (uint)sizeof(CombatNative.Event),
            Kind = CombatNative.Damaged,
            Target = 2000,
            Attacker = 5,
            Source = 9003,
            Amount = 10,
            ImpactId = 0x88u,
        };
        PostNative(ref playerHit);
        Assert.Equal(new EntityId(5), dmgSeen[2].OwnerPlayer);

        // EntityHealEvent (HealCause.Hit) uses OwnerPlayerResolver too
        var healSeen = new List<EntityHealEvent>();
        using var sub3 = Events.On<EntityHealEvent>(healSeen.Add);
        var healHit = new CombatNative.Event
        {
            Size = (uint)sizeof(CombatNative.Event),
            Kind = CombatNative.Heal,
            Cause = CombatNative.HealHit,
            Target = 1,
            Attacker = summonId.Value,
            Source = 9002,
            Amount = 15,
            HealthBefore = 50,
            HealthMax = 100,
            ImpactId = 0x99u,
        };
        PostNative(ref healHit);
        Assert.Equal(new EntityId(2), healSeen[0].OwnerPlayer);

        // Throwing OwnerPlayerResolver must not break event dispatch or drop Interest, and falls back to player attacker / None
        Combat.OwnerPlayerResolver = (_, _, _) => throw new InvalidOperationException("boom");
        var nextInterest = PostNative(ref playerHit);
        Assert.Equal(CombatNative.Mask(CombatNative.Damaged) | CombatNative.Mask(CombatNative.Hurt) | CombatNative.Mask(CombatNative.Heal), nextInterest);
        Assert.Equal(new EntityId(5), dmgSeen[3].OwnerPlayer);
        PostNative(ref directCreatureNative);
        Assert.Equal(EntityId.None, dmgSeen[4].OwnerPlayer);
    }

    [Theory]
    [InlineData(HealCause.Hit)]
    [InlineData(HealCause.Kiln)]
    [InlineData(HealCause.Regeneration)]
    [InlineData(HealCause.Attribute)]
    public void EntityHealEvent_computes_HealthAfter_EffectiveAmount_and_Overheal_across_all_causes_and_edits(HealCause cause)
    {
        var seen = new List<EntityHealEvent>();
        using var sub = Events.On<EntityHealEvent>(seen.Add);

        void Emit(int amount, int before, int max)
        {
            if (cause == HealCause.Kiln)
            {
                _healthCurrent = before;
                _healthMax = max;
                Combat.Heal(new EntityId(1), amount);
                return;
            }
            var ev = new CombatNative.Event
            {
                Size = (uint)sizeof(CombatNative.Event),
                Kind = CombatNative.Heal,
                Cause = (byte)cause,
                Target = 1,
                Attacker = cause == HealCause.Hit ? 2u : 0u,
                Amount = amount,
                HealthBefore = before,
                HealthMax = max,
            };
            PostNative(ref ev);
        }

        // Normal heal
        Emit(30, 40, 100);
        Assert.Equal((70, 30, 0), (seen[^1].HealthAfter, seen[^1].EffectiveAmount, seen[^1].Overheal));

        // Zero amount heal
        Emit(0, 40, 100);
        Assert.Equal((40, 0, 0), (seen[^1].HealthAfter, seen[^1].EffectiveAmount, seen[^1].Overheal));

        // Partial overheal
        Emit(30, 85, 100);
        Assert.Equal((100, 15, 15), (seen[^1].HealthAfter, seen[^1].EffectiveAmount, seen[^1].Overheal));

        // Full HP overheal
        Emit(30, 100, 100);
        Assert.Equal((100, 0, 30), (seen[^1].HealthAfter, seen[^1].EffectiveAmount, seen[^1].Overheal));

        // Already above max HP: never appears to lower HP, even when canceled
        Emit(30, 120, 100);
        Assert.Equal((120, 0, 30), (seen[^1].HealthAfter, seen[^1].EffectiveAmount, seen[^1].Overheal));
        seen[^1].Cancel();
        Assert.Equal((120, 0, 0), (seen[^1].HealthAfter, seen[^1].EffectiveAmount, seen[^1].Overheal));

        // Dynamic Amount changes & Cancel() update properties live
        Emit(30, 85, 100);
        var mutable = seen[^1];
        mutable.Amount = 10;
        Assert.Equal((95, 10, 0), (mutable.HealthAfter, mutable.EffectiveAmount, mutable.Overheal));
        mutable.Amount = 50;
        Assert.Equal((100, 15, 35), (mutable.HealthAfter, mutable.EffectiveAmount, mutable.Overheal));
        mutable.Cancel();
        Assert.Equal((85, 0, 0), (mutable.HealthAfter, mutable.EffectiveAmount, mutable.Overheal));

        if (cause == HealCause.Kiln) return;  // Combat.Heal requires readable TryGetHealth

        // Unknown HealthBefore (-1), including zero and negative synthetic raw amount
        Emit(30, -1, 100);
        Assert.Equal((-1, 30, 0), (seen[^1].HealthAfter, seen[^1].EffectiveAmount, seen[^1].Overheal));
        seen[^1].Cancel();
        Assert.Equal((-1, 0, 0), (seen[^1].HealthAfter, seen[^1].EffectiveAmount, seen[^1].Overheal));
        Emit(-5, -1, 100);
        Assert.Equal((-1, 0, 0), (seen[^1].HealthAfter, seen[^1].EffectiveAmount, seen[^1].Overheal));

        // HealthMax <= 0
        Emit(30, 50, -1);
        Assert.Equal((80, 30, 0), (seen[^1].HealthAfter, seen[^1].EffectiveAmount, seen[^1].Overheal));
        Emit(30, 50, 0);
        Assert.Equal((80, 30, 0), (seen[^1].HealthAfter, seen[^1].EffectiveAmount, seen[^1].Overheal));

        // Large Amount does not overflow when capped by HealthMax
        Emit(int.MaxValue, 80, 100);
        Assert.Equal((100, 20, int.MaxValue - 20), (seen[^1].HealthAfter, seen[^1].EffectiveAmount, seen[^1].Overheal));
    }
}
