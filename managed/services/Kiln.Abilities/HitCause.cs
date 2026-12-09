// SPDX-License-Identifier: MIT
namespace Kiln;

/// <summary>Classification of how a hit or damage instance originated (<see cref="HitCause.Kind"/>).
/// Since 0.2.0-dev.32.30.</summary>
public enum HitCauseKind
{
    /// <summary>Origin could not be classified beyond the raw attacker or unknown source.</summary>
    Unknown = 0,

    /// <summary>Direct hit from an equipped weapon, shield, spell charge, arrow, or thrown/used item.</summary>
    Direct = 1,

    /// <summary>Attack from a spawned summon, ally totem, skull, wisp, or pet projectile.</summary>
    Summon = 2,

    /// <summary>Periodic damage over time applied by a buff or lingering hazard.</summary>
    DoT = 3,

    /// <summary>Triggered proc from a weapon or armour perk.</summary>
    Proc = 4,

    /// <summary>Attack spawned directly from an unlocked skill node (<c>SkillIdComponent</c>).</summary>
    Skill = 5,

    /// <summary>Effect or projectile originating directly from a socketed gem.</summary>
    Gem = 6,

    /// <summary>Impact or hit initiated explicitly by a Kiln mod (<c>Abilities.RunImpact</c>, <c>Spawn.Entity</c>, etc.).</summary>
    Mod = 7,
}

/// <summary>Resolved source attribution for a hit (<see cref="Abilities.CauseOf(EntityDamagedEvent)"/>).
/// Since 0.2.0-dev.32.30.</summary>
/// <param name="OwnerPlayer">Root player resolved transitively through summons, totems, projectiles, buffs, and impacts
/// (<see cref="EntityId.None"/> when non-player).</param>
/// <param name="Kind">Classification of what caused the hit.</param>
/// <param name="Item">Triggering weapon, spell, arrow, thrown totem/consumable, or gem item (<see cref="ItemId.None"/> when none).</param>
/// <param name="SkillId">Skill node id from <c>SkillIdComponent</c> when <see cref="Kind"/> is <see cref="HitCauseKind.Skill"/>
/// (<c>0</c> otherwise).</param>
/// <param name="ProgramId">FNV-1a of the Impact program GUID (<c>0</c> when unknown).</param>
/// <param name="TemplateName">Specific template name captured along the entity/spawn chain, skipping generic wrappers such
/// as <c>Generic_Empty</c> or <c>Base_Impact_Equipment</c> when a more specific ancestor, item, or skill exists.</param>
/// <param name="DisplayName">Non-null player-readable label (item display name -> skill display name -> readable template
/// name -> kind fallback).</param>
/// <param name="OriginEntity">Totem, summon, buff, or impact entity associated with the hit (<see cref="EntityId.None"/> if none).</param>
public sealed record HitCause(
    EntityId OwnerPlayer,
    HitCauseKind Kind,
    ItemId Item,
    uint SkillId,
    uint ProgramId,
    string? TemplateName,
    string DisplayName,
    EntityId OriginEntity)
{
    internal static HitCause UnknownFor(EntityId owner, EntityId origin, uint programId = 0) =>
        new(owner, HitCauseKind.Unknown, ItemId.None, 0, programId, null, nameof(HitCauseKind.Unknown), origin);
}
