// SPDX-License-Identifier: MIT
// Public value types for Kiln.Visuals: visual slots, override flags, and the immutable VisualOverride record struct.
namespace Kiln;

/// <summary>Equipment or glider slot targeted by a visual override (<see cref="Visuals"/>). Since 0.2.0-dev.32.30.</summary>
public enum VisualSlot
{
    /// <summary>Head armour slot (<c>Armour_Head</c>).</summary>
    Head = 0,

    /// <summary>Upper-body chest armour slot (<c>Armour_UpperBody</c>).</summary>
    UpperBody = 1,

    /// <summary>Arms and gloves armour slot (<c>Armour_Arms</c>).</summary>
    Arms = 2,

    /// <summary>Lower-body leg armour slot (<c>Armour_LowerBody</c>).</summary>
    LowerBody = 3,

    /// <summary>Feet and boots armour slot (<c>Armour_Feet</c>).</summary>
    Feet = 4,

    /// <summary>Off-hand shield slot (<c>Shield</c>).</summary>
    Shield = 5,

    /// <summary>Active main-hand weapon or tool slot (<c>MainHand</c>).</summary>
    MainHand = 6,

    /// <summary>Glider visual spawned when gliding (mapped natively to the glider equipment slot).</summary>
    Glider = 7, // kiln-game-value: not a game value: Kiln's own KilnVisualSlot ABI ordinal (kiln_visuals.h)
}

/// <summary>Behaviour modifiers for a <see cref="VisualOverride"/>. Since 0.2.0-dev.32.30.</summary>
[Flags]
public enum VisualOverrideFlags
{
    /// <summary>Default behaviour: apply only when the real slot holds an item, preserve any worn dye, and use the override item's animation set.</summary>
    None = 0,

    /// <summary>Apply the override even when the real equipment slot has no item equipped.</summary>
    ApplyWhenEmpty = 1 << 0,

    /// <summary>Strip any dye applied to the worn item and render the override item's base colours instead.</summary>
    ClearDye = 1 << 2,

    /// <summary>Keep the real equipped item's animation set on <see cref="VisualSlot.MainHand"/> or <see cref="VisualSlot.Shield"/> when the override item uses a different weapon class.</summary>
    PreserveAnimationSets = 1 << 3,
}

/// <summary>A single visual override entry for one <see cref="VisualSlot"/> on an entity: show another item's look, hide the slot's visual, or clear the calling mod's override. Since 0.2.0-dev.32.30.</summary>
/// <param name="Slot">The visual slot to override or clear.</param>
/// <param name="Item">Item whose visual model, entity, or glider template to display, or null when hiding or clearing.</param>
/// <param name="Hidden">True to hide the slot's visual without removing the real equipped item or changing its stats.</param>
/// <param name="Dye">Optional dye palette item to apply instead of the worn item's dye (ignored when <see cref="VisualOverrideFlags.ClearDye"/> is set or <paramref name="Hidden"/> is true).</param>
/// <param name="Flags">Optional override behaviour flags.</param>
/// <param name="Priority">Layer priority across mods; higher priority wins (default 0).</param>
public readonly record struct VisualOverride(
    VisualSlot Slot,
    ItemId? Item = null,
    bool Hidden = false,
    ItemId? Dye = null,
    VisualOverrideFlags Flags = VisualOverrideFlags.None,
    int Priority = 0)
{
    /// <summary>Creates a visual override that displays <paramref name="item"/>'s appearance in <paramref name="slot"/>.</summary>
    /// <param name="slot">The visual slot to override.</param>
    /// <param name="item">The item whose visual appearance should be rendered.</param>
    /// <param name="dye">Optional dye palette item override, or null to preserve the worn item's dye.</param>
    /// <param name="flags">Optional override behaviour flags.</param>
    /// <param name="priority">Layer priority across mods; higher wins (default 0).</param>
    /// <returns>A <see cref="VisualOverride"/> configured to show <paramref name="item"/>.</returns>
    public static VisualOverride Show(VisualSlot slot, ItemId item, ItemId? dye = null,
        VisualOverrideFlags flags = VisualOverrideFlags.None, int priority = 0)
        => new(slot, item, false, dye, flags, priority);

    /// <summary>Creates a visual override that hides <paramref name="slot"/> without altering the equipped item or its stats.</summary>
    /// <param name="slot">The visual slot to hide.</param>
    /// <param name="priority">Layer priority across mods; higher wins (default 0).</param>
    /// <returns>A <see cref="VisualOverride"/> configured to hide <paramref name="slot"/>.</returns>
    public static VisualOverride Hide(VisualSlot slot, int priority = 0)
        => new(slot, null, true, null, VisualOverrideFlags.None, priority);

    /// <summary>Creates a clear entry that removes the calling mod's override on <paramref name="slot"/>.</summary>
    /// <param name="slot">The visual slot to clear.</param>
    /// <returns>A <see cref="VisualOverride"/> that clears the calling mod's override on <paramref name="slot"/>.</returns>
    public static VisualOverride Clear(VisualSlot slot)
        => new(slot, null, false);
}
