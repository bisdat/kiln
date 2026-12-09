// SPDX-License-Identifier: MIT
namespace Kiln;

/// <summary>How a gem effect produced a hit (<see cref="GemAttribution"/> and <see cref="GemDamageEvent"/>).</summary>
public enum GemDamageKind : byte
{
    /// <summary>Direct hit or child impact belonging to the gem's active impact.</summary>
    Direct = 0,
    /// <summary>Lingering debuff or damage-over-time buff applied by a gem (Bleeding, Burning, Toxic, Currents).</summary>
    Buff = 1,
    /// <summary>Hazard, projectile, or area entity spawned by a gem where the wearer remains the attacker.</summary>
    Spawned = 2,
    /// <summary>Attack dealt by a creature summoned by a gem (such as Gem of Skulls or Gem of Necromancy).</summary>
    Summon = 3,
    /// <summary>Damage or buff applied by a mod-registered C# trigger handler (<see cref="Gems.Register"/> or
    /// <see cref="Gems.BeginAttribution"/>).</summary>
    ModHandler = 4,
}

/// <summary>Provenance tying a damage hit, buff, or entity back to the player and socketed gem that caused it.</summary>
public sealed record GemAttribution
{
    internal GemAttribution(
        EntityId player,
        EquippedGem gem,
        GemDamageKind kind,
        EntityId originEntity = default,
        string? displayName = null)
    {
        Player = player;
        Gem = gem;
        Kind = kind;
        OriginEntity = originEntity;
        DisplayName = !string.IsNullOrWhiteSpace(displayName) ? displayName : GemDamageTracker.CachedDisplayName(gem.Socket.Gem);
    }

    /// <summary>The player wearing the gem that caused the effect.</summary>
    public EntityId Player { get; }

    /// <summary>The socketed gem and slot metadata. On a joined client or after a weapon swap, <see cref="EquippedGem.Impact"/>
    /// or <see cref="SocketedGem.Carrier"/> may be <see cref="EntityId.None"/> / <see cref="ItemInstanceRef.None"/>.</summary>
    public EquippedGem Gem { get; }

    /// <summary>How the gem caused the damage (direct impact, lingering buff, spawned hazard, summoned creature, or mod trigger).</summary>
    public GemDamageKind Kind { get; }

    /// <summary>The gem impact, buff entity, spawned hazard, or summoned creature directly behind the hit (<see cref="EntityId.None"/> when unavailable).</summary>
    public EntityId OriginEntity { get; }

    /// <summary>Readable display name of the gem (never null).</summary>
    public string DisplayName { get; }

    /// <summary>Static catalog details of the gem, or null when the gem item is unknown locally. Tick thread only.</summary>
    [TickThreadOnly]
    public GemInfo? Info => Gems.Get(Gem.Socket.Gem);

    /// <summary>Short summary for logs.</summary>
    public override string ToString() => $"{DisplayName} ({Kind}, wearer {Player}, level {Gem.Socket.Level})";
}
