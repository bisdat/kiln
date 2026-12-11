// SPDX-License-Identifier: MIT
// EquipBonus on the items registry (0.2.0-dev.32.37, attr-gear): any of the game's 117 gear bonuses on any item, the game's own included, through the
// registry's raw config map (items.configs), which adds a config the item lacks with the tooltip row the game shows for it.
// A mod's own attribute (EquipBonus.Of, lane modattr-equip) is data on the item the same way: the configs key of the attribute's id is Kiln's own
// value (no game config holds it), composed like any registry number over 0, and kiln.combat applies it to whoever has the item active
// (kiln_combat_modattr.h "Item bonuses"), as a gear block's Bonus does.
using System.Diagnostics.CodeAnalysis;
using Kiln.Registry;

namespace Kiln;

#pragma warning disable KILNX031   // the items registry's entry type is KILNX031: this extension carries the same id

/// <summary>Gear bonuses on an entry of the items registry: <c>stage.Items["game:weapon_t5_2h_greataxe_02"].Bonus(EquipBonus.CritChanceMelee, 0.08)</c>.
/// The value is in the bonus's own units (<see cref="EquipBonus.Whole"/>, a share for a percentage; <see cref="EquipBonus.SprintSpeed"/> a share
/// of the base speed); an item without the config gets it, and the tooltip row the game shows for it, after its own rows. The game applies it at the
/// next equip or hotbar switch. A mod's own attribute (<see cref="EquipBonus.Of"/>) works the same on any item: whoever has the item active gets it
/// (in hand, worn, or the arrows or spell the weapon in hand takes), from the next step. Since 0.2.0-dev.32.37.</summary>
[Experimental("KILNX031", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/registries/items.md")]
public static class EquipBonusRegistry
{
    /// <summary>Sets the bonus on the item: the config <see cref="EquipBonus.Config"/> to <paramref name="value"/> times <see cref="EquipBonus.Scale"/>, added
    /// where the item lacks it, its tooltip row following. A mod's own attribute (<see cref="EquipBonus.Of"/>) sets the item's bonus of that attribute
    /// (<see cref="KeyOf"/>: the attribute's id in <c>items.configs</c>, Kiln's value). Inside a registry callback, as any registry edit; an absolute
    /// value: a later mod's absolute value replaces it (<see cref="AddBonus"/> adds instead).</summary>
    /// <exception cref="ArgumentException">The value is no finite number, or a fraction on a whole bonus.</exception>
    public static void Bonus(this ItemEntry item, EquipBonus bonus, double value)
    {
        var key = Check(item, bonus, value);
        item.Configs.Set(key, value * bonus.Scale);
    }

    /// <summary>Adds <paramref name="amount"/> to the item's bonus: a relative edit (a data pack's <c>{"add": amount}</c>), so the adds of two mods
    /// stack. A mod's own attribute counts from 0 on any item; a config of the game's needs one the item already has (else composition refuses the
    /// edit for that item: <see cref="Bonus(ItemEntry, EquipBonus, double)"/> adds a config). Since 0.2.0-dev.32.37.</summary>
    /// <exception cref="ArgumentException">The amount is no finite number, or a fraction on a whole bonus.</exception>
    public static void AddBonus(this ItemEntry item, EquipBonus bonus, double amount)
    {
        var key = Check(item, bonus, amount);
        item.Configs.Add(key, amount * bonus.Scale);
    }

    /// <summary>The bonus the item carries, in the bonus's units, or null when it has none. A mod attribute's bonus reads as this callback set it
    /// (the registry composes it after the callbacks; <c>Attributes.ItemBonuses</c> reads what applies in a world).</summary>
    public static double? Bonus(this ItemEntry item, EquipBonus bonus)
    {
        ArgumentNullException.ThrowIfNull(item);
        ArgumentNullException.ThrowIfNull(bonus);
        var key = KeyOf(bonus);
        return key != 0 && item.Configs[key] is { } v ? v.Number / bonus.Scale : null;
    }

    /// <summary>The <c>items.configs</c> key the bonus is in: the game's config id (<see cref="EquipBonus.ConfigId"/>), or for a mod's own attribute
    /// (<see cref="EquipBonus.Of"/>) the attribute's id (that slot's: <see cref="ModAttribute.IdOf"/>), as a data pack names it
    /// (<c>"configs.0x1a2b3c4d"</c>). 0 for a bonus that is neither.</summary>
    public static uint KeyOf(EquipBonus bonus)
    {
        ArgumentNullException.ThrowIfNull(bonus);
        return bonus.Attribute != Guid.Empty ? BlockIds.Fnv(bonus.Attribute) : bonus.ConfigId;
    }

    private static uint Check(ItemEntry item, EquipBonus bonus, double value)
    {
        ArgumentNullException.ThrowIfNull(item);
        ArgumentNullException.ThrowIfNull(bonus);
        var key = KeyOf(bonus);
        if (key == 0) throw new ArgumentException($"{bonus.Key} is no item config of the game's equipment program and no mod attribute", nameof(bonus));
        if (!double.IsFinite(value)) throw new ArgumentException($"{bonus.Key}: {value} is no number", nameof(value));
        if (bonus.Whole && value != Math.Floor(value)) throw new ArgumentException($"{bonus.Key} is a whole number; {value} is not one", nameof(value));
        return key;
    }
}
