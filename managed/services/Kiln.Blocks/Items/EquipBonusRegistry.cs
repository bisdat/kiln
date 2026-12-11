// SPDX-License-Identifier: MIT
// EquipBonus on the items registry (0.2.0-dev.32.37, attr-gear): any of the game's 117 gear bonuses on any item, the game's own included, through the
// registry's raw config map (items.configs), which adds a config the item lacks with the tooltip row the game shows for it.
using System.Diagnostics.CodeAnalysis;
using Kiln.Registry;

namespace Kiln;

#pragma warning disable KILNX031   // the items registry's entry type is KILNX031: this extension carries the same id

/// <summary>Gear bonuses on an entry of the items registry: <c>stage.Items["game:weapon_t5_2h_greataxe_02"].Bonus(EquipBonus.CritChanceMelee, 0.08)</c>.
/// The value is in the bonus's own units (<see cref="EquipBonus.Whole"/>, a share for a percentage; <see cref="EquipBonus.SprintSpeed"/> a share
/// of the base speed); an item without the config gets it, and the tooltip row the game shows for it, after its own rows. The game applies it at the
/// next equip or hotbar switch. Since 0.2.0-dev.32.37.</summary>
[Experimental("KILNX031", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/registries/items.md")]
public static class EquipBonusRegistry
{
    /// <summary>Sets the bonus on the item: the config <see cref="EquipBonus.Config"/> to <paramref name="value"/> times <see cref="EquipBonus.Scale"/>, added
    /// where the item lacks it, its tooltip row following. Inside a registry callback, as any registry edit.</summary>
    /// <exception cref="ArgumentException">The value is no finite number, or a fraction on a whole bonus; the bonus is no item config (a mod's own
    /// attribute, <see cref="EquipBonus.Of"/>: give it with a gear block's <c>Bonus</c>, whose worn program applies it).</exception>
    public static void Bonus(this ItemEntry item, EquipBonus bonus, double value)
    {
        ArgumentNullException.ThrowIfNull(item);
        ArgumentNullException.ThrowIfNull(bonus);
        if (bonus.ConfigId == 0)
            throw new ArgumentException(bonus.Attribute != Guid.Empty
                ? $"{bonus.Key} is a mod's own attribute (EquipBonus.Of): the items registry sets the game's item configs, and a mod attribute is none; give it with a gear block's Bonus (WeaponStats, ArmorStats), whose worn program applies it"
                : $"{bonus.Key} is no item config of the game's equipment program", nameof(bonus));
        if (!double.IsFinite(value)) throw new ArgumentException($"{bonus.Key}: {value} is no number", nameof(value));
        if (bonus.Whole && value != Math.Floor(value)) throw new ArgumentException($"{bonus.Key} is a whole number; {value} is not one", nameof(value));
        item.Configs.Set(bonus.ConfigId, value * bonus.Scale);
    }

    /// <summary>The bonus the item carries, in the bonus's units, or null when it has none.</summary>
    public static double? Bonus(this ItemEntry item, EquipBonus bonus)
    {
        ArgumentNullException.ThrowIfNull(item);
        ArgumentNullException.ThrowIfNull(bonus);
        return bonus.ConfigId != 0 && item.Configs[bonus.ConfigId] is { } v ? v.Number / bonus.Scale : null;
    }
}
