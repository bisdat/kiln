// SPDX-License-Identifier: MIT
namespace Kiln;

/// <summary>
/// Post-mitigation health loss caused by a gem effect (<see cref="Amount"/> &gt; 0). Observe-only: fired on the server
/// tick thread (and on subscribed joined Kiln clients over the <c>kiln:gemdmg</c> channel) after a hit actually deals
/// damage. Zero-damage blocked/immune hits and canceled <see cref="EntityHurtEvent"/> hits do not fire this event.
/// </summary>
public sealed class GemDamageEvent : KilnEvent, IEntityEvent
{
    static GemDamageEvent()
    {
        GemDamageTracker.EnsureActivated();
        GemDamageRelay.OnLocalSubscriberChanged();
    }

    /// <summary>For event filters (<see cref="EventFilter"/>): the wearer, target, or origin entity.</summary>
    public bool Involves(EntityId entity) =>
        !entity.IsNone && (Target == entity || Player == entity || OriginEntity == entity);

    internal GemDamageEvent(
        GemAttribution attribution,
        EntityId target,
        int amount,
        DamageAmounts damageByType,
        HitFlags flags,
        bool lethal,
        CombatOrigin origin,
        uint impactId,
        ulong step)
    {
        Attribution = attribution;
        Target = target;
        Amount = amount;
        DamageByType = damageByType;
        Flags = flags;
        Lethal = lethal;
        Origin = origin;
        ImpactId = impactId;
        Step = step;
    }

    /// <summary>The full attribution record (wearer, socketed gem, kind, origin entity, display name).</summary>
    public GemAttribution Attribution { get; }

    /// <summary>The player wearing the gem.</summary>
    public EntityId Player => Attribution.Player;

    /// <summary>The entity that lost health.</summary>
    public EntityId Target { get; }

    /// <summary>The socketed gem and slot metadata.</summary>
    public EquippedGem Gem => Attribution.Gem;

    /// <summary>How the gem caused this hit.</summary>
    public GemDamageKind Kind => Attribution.Kind;

    /// <summary>The direct gem impact, buff entity, spawned hazard, or summoned creature behind the hit.</summary>
    public EntityId OriginEntity => Attribution.OriginEntity;

    /// <summary>Readable display name of the gem (never null).</summary>
    public string DisplayName => Attribution.DisplayName;

    /// <summary>Actual health lost by the target (always &gt; 0).</summary>
    public int Amount { get; }

    /// <summary>Post-mitigation breakdown by damage type when available (scaled to <see cref="Amount"/>), or unattributed.</summary>
    public DamageAmounts DamageByType { get; }

    /// <summary>Engine hit flags of the underlying damage event.</summary>
    public HitFlags Flags { get; }

    /// <summary>True when this hit took the target from above 0 health to 0 or below.</summary>
    public bool KillingBlow => (Flags & HitFlags.KillingBlow) != 0;

    /// <summary>True when this hit killed the target (including builds reporting lethal without <see cref="HitFlags.KillingBlow"/>).</summary>
    public bool Lethal { get; }

    /// <summary>Whether the underlying hit came from the game engine or <see cref="Combat"/>.</summary>
    public CombatOrigin Origin { get; }

    /// <summary>Native or Kiln impact identifier (0 when unavailable).</summary>
    public uint ImpactId { get; }

    /// <summary>Simulation step in which the hit landed.</summary>
    public ulong Step { get; }

    /// <summary>Static catalog details of the gem, or null when unknown locally. Tick thread only.</summary>
    [TickThreadOnly]
    public GemInfo? Info => Gems.Get(Gem.Socket.Gem);

    /// <summary>Short summary for logs.</summary>
    public override string ToString() => $"{DisplayName} ({Kind}) {Player} -> {Target} for {Amount}{(Lethal ? " (lethal)" : "")}";
}
