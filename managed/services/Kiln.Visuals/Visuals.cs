// SPDX-License-Identifier: MIT
// Public static entry point for Kiln.Visuals: entity equipment and glider visual overrides, local client try-on preview,
// and automatic server-to-client synchronization over kiln:visuals v1.
using System.Reflection;
using System.Runtime.CompilerServices;

namespace Kiln;

/// <summary>
/// Entity equipment and glider visual overrides (armour, shields, main-hand weapons, and gliders) with priority
/// layering across mods, client-only local try-on preview, and automatic replication to Kiln clients over
/// <c>kiln:visuals</c> v1. Since 0.2.0-dev.32.30.
/// </summary>
/// <remarks>
/// <para><b>Stats isolation.</b> Visual overrides alter only the resolved visual models, spawned visual entities,
/// dyes, and hide/blend masks. Real equipped items, armour stats, weapon perks, gems, damage, hitboxes, durability,
/// and glider flight physics remain untouched.</para>
/// <para><b>Replication and villagers.</b> Server-authoritative calls (<see cref="Set(EntityId, VisualOverride)"/>,
/// <see cref="Clear"/>, <see cref="ClearAll"/>) apply immediately to the local server and sync automatically to all
/// ready Kiln clients over <c>kiln:visuals</c> v1 (<c>required: false</c>). Weapons, shields, and gliders spawn
/// server-replicated entities and are visible to vanilla clients as well, including on villagers and other NPCs with
/// animation-graph attachment slots (pass <see cref="VisualOverrideFlags.ApplyWhenEmpty"/> for empty villager slots);
/// armour overrides render on Kiln clients and leave vanilla clients on the underlying equipped or vanity piece.</para>
/// <para><b>Priority and lifecycle.</b> Multiple mods may override the same entity and slot; higher
/// <see cref="VisualOverride.Priority"/> wins (ties break deterministically by owner). Client-only
/// <see cref="SetLocalPreview(VisualOverride)"/> entries always win locally on this client and are never sent to the
/// server. Unloading a mod automatically removes its overrides, recomputes fallback winners, and syncs deltas.</para>
/// </remarks>
public static class Visuals
{
    /// <summary>Capability row for equipment visual overrides (<see cref="VisualSlot.Head"/> through
    /// <see cref="VisualSlot.MainHand"/>).</summary>
    public const string EquipmentCapability = "visuals.equipment";

    /// <summary>Capability row for glider visual overrides (<see cref="VisualSlot.Glider"/>).</summary>
    public const string GliderCapability = "visuals.glider";

    /// <summary>Capability row for server-to-client visual synchronization (<c>kiln:visuals</c> v1).</summary>
    public const string SyncCapability = "visuals.sync";

    /// <summary>True when equipment visual overrides (<see cref="EquipmentCapability"/>) are active in this process. Any thread.</summary>
    [AnyThread, CapabilityGuard(EquipmentCapability)]
    public static bool Available => VisualsCaps.EquipmentOn;

    /// <summary>True when glider visual overrides (<see cref="GliderCapability"/>) are active in this process. Any thread.</summary>
    [AnyThread, CapabilityGuard(GliderCapability)]
    public static bool GliderAvailable => VisualsCaps.GliderOn;

    /// <summary>Sets or clears the calling mod's server-authoritative visual override for one slot on
    /// <paramref name="entity"/> and syncs any change in the winning override to ready Kiln clients.</summary>
    /// <param name="entity">Target entity (player, villager, or other animated NPC); must not be <see cref="EntityId.None"/>.</param>
    /// <param name="entry">The override to apply (<see cref="VisualOverride.Show"/>, <see cref="VisualOverride.Hide"/>,
    /// or <see cref="VisualOverride.Clear"/>).</param>
    /// <exception cref="ArgumentException"><paramref name="entity"/> is <see cref="EntityId.None"/>, or
    /// <paramref name="entry"/> has an invalid slot, flags, or item id.</exception>
    /// <exception cref="InvalidOperationException">Not called on the server tick thread, called on a joined client, or called outside mod code.</exception>
    /// <exception cref="KilnUnavailableException"><see cref="EquipmentCapability"/> (for armour, shield, or main-hand
    /// slots) or <see cref="GliderCapability"/> (for <see cref="VisualSlot.Glider"/>) is unavailable.</exception>
    [ServerOnly, TickThreadOnly, RequiresCapability(EquipmentCapability)]
    public static void Set(EntityId entity, VisualOverride entry) =>
        VisualsRuntime.Set(entity, entry);

    /// <summary>Atomically sets or clears a batch of the calling mod's server-authoritative visual overrides on
    /// <paramref name="entity"/> and syncs any winning changes to ready Kiln clients.</summary>
    /// <param name="entity">Target entity (player, villager, or other animated NPC); must not be <see cref="EntityId.None"/>.</param>
    /// <param name="entries">Overrides to apply in order; later entries for the same slot overwrite earlier ones for the calling mod.</param>
    /// <exception cref="ArgumentException"><paramref name="entity"/> is <see cref="EntityId.None"/>, or any entry has
    /// an invalid slot, flags, or item id.</exception>
    /// <exception cref="InvalidOperationException">Not called on the server tick thread, called on a joined client, or called outside mod code.</exception>
    /// <exception cref="KilnUnavailableException">A required slot capability (<see cref="EquipmentCapability"/> or
    /// <see cref="GliderCapability"/>) is unavailable.</exception>
    [ServerOnly, TickThreadOnly, RequiresCapability(EquipmentCapability)]
    public static void Set(EntityId entity, ReadOnlySpan<VisualOverride> entries) =>
        VisualsRuntime.SetBatch(entity, entries);

    /// <summary>Clears the calling mod's server-authoritative visual override for <paramref name="slot"/> on
    /// <paramref name="entity"/>, falling back to any lower-priority mod override and syncing any winning change.</summary>
    /// <param name="entity">Target entity; must not be <see cref="EntityId.None"/>.</param>
    /// <param name="slot">The visual slot to clear for the calling mod.</param>
    /// <exception cref="ArgumentException"><paramref name="entity"/> is <see cref="EntityId.None"/> or
    /// <paramref name="slot"/> is not a valid <see cref="VisualSlot"/>.</exception>
    /// <exception cref="InvalidOperationException">Not called on the server tick thread, called on a joined client, or called outside mod code.</exception>
    [ServerOnly, TickThreadOnly]
    public static void Clear(EntityId entity, VisualSlot slot) =>
        VisualsRuntime.Clear(entity, slot);

    /// <summary>Clears all of the calling mod's server-authoritative visual overrides on <paramref name="entity"/>,
    /// leaving other mods' overrides intact and syncing any winning changes.</summary>
    /// <param name="entity">Target entity; must not be <see cref="EntityId.None"/>.</param>
    /// <exception cref="ArgumentException"><paramref name="entity"/> is <see cref="EntityId.None"/>.</exception>
    /// <exception cref="InvalidOperationException">Not called on the server tick thread, called on a joined client, or called outside mod code.</exception>
    [ServerOnly, TickThreadOnly]
    public static void ClearAll(EntityId entity) =>
        VisualsRuntime.ClearAll(entity);

    /// <summary>Returns the current effective winning visual override for <paramref name="slot"/> on
    /// <paramref name="entity"/> across all active layers (including local preview on this client), or null when no
    /// override is active. Any thread.</summary>
    /// <param name="entity">The entity to query.</param>
    /// <param name="slot">The visual slot to query.</param>
    /// <returns>The winning <see cref="VisualOverride"/>, or null if none is active.</returns>
    /// <exception cref="ArgumentException"><paramref name="slot"/> is not a valid <see cref="VisualSlot"/>.</exception>
    [AnyThread]
    public static VisualOverride? Effective(EntityId entity, VisualSlot slot) =>
        VisualsRuntime.Effective(entity, slot);

    /// <summary>Sets or clears a client-only local preview override for one slot on the local player. Local preview
    /// entries always take precedence over synced server overrides on this client, are never sent to the server, and
    /// are cleared automatically when disconnecting, changing worlds, or unloading the mod.</summary>
    /// <param name="entry">The local preview override to apply or clear.</param>
    /// <exception cref="ArgumentException"><paramref name="entry"/> has an invalid slot, flags, or item id.</exception>
    /// <exception cref="InvalidOperationException">Called on a dedicated server or outside mod code.</exception>
    /// <exception cref="KilnUnavailableException">A required slot capability (<see cref="EquipmentCapability"/> or
    /// <see cref="GliderCapability"/>) is unavailable.</exception>
    [ClientOnly, AnyThread, RequiresCapability(EquipmentCapability)]
    [MethodImpl(MethodImplOptions.NoInlining)]
    public static void SetLocalPreview(VisualOverride entry) =>
        VisualsRuntime.SetLocalPreview(entry, Assembly.GetCallingAssembly());

    /// <summary>Atomically sets or clears a batch of client-only local preview overrides on the local player. Local
    /// preview entries take precedence over synced server overrides on this client, are never sent to the server, and
    /// are cleared automatically when disconnecting, changing worlds, or unloading the mod.</summary>
    /// <param name="entries">Local preview overrides to apply in order.</param>
    /// <exception cref="ArgumentException">Any entry has an invalid slot, flags, or item id.</exception>
    /// <exception cref="InvalidOperationException">Called on a dedicated server or outside mod code.</exception>
    /// <exception cref="KilnUnavailableException">A required slot capability (<see cref="EquipmentCapability"/> or
    /// <see cref="GliderCapability"/>) is unavailable.</exception>
    [ClientOnly, AnyThread, RequiresCapability(EquipmentCapability)]
    [MethodImpl(MethodImplOptions.NoInlining)]
    public static void SetLocalPreview(ReadOnlySpan<VisualOverride> entries) =>
        VisualsRuntime.SetLocalPreviewBatch(entries, Assembly.GetCallingAssembly());

    /// <summary>Clears the calling mod's client-only local preview override for <paramref name="slot"/> on the local
    /// player, revealing any underlying synced server override or real equipped look.</summary>
    /// <param name="slot">The visual slot to clear from local preview.</param>
    /// <exception cref="ArgumentException"><paramref name="slot"/> is not a valid <see cref="VisualSlot"/>.</exception>
    /// <exception cref="InvalidOperationException">Called on a dedicated server or outside mod code.</exception>
    [ClientOnly, AnyThread]
    [MethodImpl(MethodImplOptions.NoInlining)]
    public static void ClearLocalPreview(VisualSlot slot) =>
        VisualsRuntime.ClearLocalPreview(slot, Assembly.GetCallingAssembly());

    /// <summary>Clears all of the calling mod's client-only local preview overrides on the local player.</summary>
    /// <exception cref="InvalidOperationException">Called on a dedicated server or outside mod code.</exception>
    [ClientOnly, AnyThread]
    [MethodImpl(MethodImplOptions.NoInlining)]
    public static void ClearAllLocalPreview() =>
        VisualsRuntime.ClearAllLocalPreview(Assembly.GetCallingAssembly());

    /// <summary>Raised on the server tick thread when the winning server-authoritative visual override for an
    /// <c>(entity, slot)</c> pair actually changes (from <see cref="Set(EntityId, VisualOverride)"/>,
    /// <see cref="Clear"/>, <see cref="ClearAll"/>, player departure, entity despawn, or mod unload). Owned by the
    /// subscribing mod and removed automatically when that mod unloads.</summary>
    public static event Action<EntityId, VisualSlot>? EffectiveChanged
    {
        [MethodImpl(MethodImplOptions.NoInlining)]
        add => VisualsRuntime.AddEffectiveChanged(value, Assembly.GetCallingAssembly());
        remove => VisualsRuntime.RemoveEffectiveChanged(value);
    }
}
