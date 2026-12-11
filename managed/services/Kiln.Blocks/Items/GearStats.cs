// SPDX-License-Identifier: MIT
// Gear numbers past the basics (0.2.0-dev.32.37, attr-gear): equip bonuses on any gear, and a weapon's one-line fields (overcharge, draw, charge
// and fire time, arrow speed, parry power, attack speed, extra arrows), each with the tooltip row the game shows for it. The configs and their rows
// are the game's own (dev32 attribute catalog, docs/kiln/modding/item-blocks.md "Bonuses" and "Weapon numbers"):
//  - a config the starter lacks is added by kiln.gamedata (any game data's config of that id is its model); its row is the block's to give;
//  - a wand or a piece of armour says all its rows (Draft.Rows); a weapon keeps its starter's and merges its own into them by row id when content
//    is ready (GearRuntime.AddRowMerge), so a row the starter has is replaced in place and a new one goes after them.
using System.Text.Json.Nodes;

namespace Kiln;

internal static partial class Compiler
{
    // Weapon configs (ItemInfo.impactValues) the game's weapon programs read, and the rows its gear shows for them.
    internal const uint ConfigOvercharge = 0xbc34a504, ConfigChargeTime = 0x579b2657, ConfigFireTime = 0x41a7d373, ConfigParryPower = 0x735fbce8;
    internal const uint RowOvercharge = 0x385ebd13, RowDrawSpeed = 0x8d660f4a, RowChargeTimeId = 0x5c76837c, RowParryPower = 0xcb17623b,
        RowAttackSpeed = 0xce1adcb5, RowArrowSpeed = 0x036b8596, RowMultishot = 0xf085b678;
    /// <summary>The launch speed the game's "Arrow Speed" row counts from: every bow shows round((speed / 75 - 1) x 100)%.</summary>
    internal const double ArrowSpeedBase = 75;  // kiln-game-value: kept: the base of the game's Arrow Speed row (client 27234833's item data: every bow's row is round((speed / 75 - 1) x 100)), only the number Kiln shows in the row; reviewed in the attr-gear review 12-11

    /// <summary>A tooltip row's stored number for a value in the block's units, as the game's gear stores it: Normal rounded (a parry power of 0.7
    /// shows 1), Percentage the share x 100, Duration milliseconds from seconds, DurationMilliseconds as written, Float x 100.</summary>
    internal static int RowValue(string format, double value) => (int)Math.Round(format switch
    {
        "Percentage" or "Float" => value * 100,
        "Duration" => value * 1000,
        _ => value,
    }, MidpointRounding.AwayFromZero);   // as kiln.gamedata's rows follow their configs (llround)

    internal static JsonObject Row(uint locaId, string format, double value, bool signed)
    {
        var row = Row($"0x{locaId:x8}", format, RowValue(format, value));
        if (signed) row["isSigned"] = true;
        return row;
    }

    /// <summary>The bonuses: each config (added where the starter lacks it), and its row where the game has one. A mod's own attribute
    /// (<see cref="EquipBonus.Of"/>) is no config of the game's: it goes into <paramref name="mod"/>, the item's mod attribute bonuses, which
    /// kiln.combat applies to whoever has the item active, as the game applies its configs (ModBonuses: the same data path as the items
    /// registry's item.Bonus, no program).</summary>
    private static void Bonuses(Draft d, IDictionary<EquipBonus, double>? bonus, string path, List<JsonObject> rows, Dictionary<Stat, double> mod)
    {
        if (bonus == null) return;
        foreach (var (b, value) in bonus)
        {
            if (b == null) throw new BlockError(d.Ctx.Block, path, "a bonus with no name");
            if (!double.IsFinite(value)) throw new BlockError(d.Ctx.Block, $"{path}[{b.Key}]", $"{value} is no number");
            if (b.Whole && value != Math.Floor(value)) throw new BlockError(d.Ctx.Block, $"{path}[{b.Key}]", $"{value}: this bonus is a whole number");
            if (b.ModStat is { } modStat)
            {
                mod[modStat] = value;  // the item's mod attribute bonus (kiln.combat's item table), not the equipment program's config
                continue;
            }
            if (b.ConfigId == 0) throw new BlockError(d.Ctx.Block, $"{path}[{b.Key}]", "this bonus is no item config of the game's equipment program and no mod attribute");
            d.Rules[$"impactValues.{b.Config}"] = value * b.Scale;
            if (b.Row != 0) rows.Add(Row(b.Row, b.Format, value, b.Signed));
        }
    }

    /// <summary>A gear item's mod attribute bonuses (<see cref="EquipBonus.Of"/>): after the commit, the mod's bonuses of the item in kiln.combat's
    /// item table (under the mod's owner, so its unload takes them back), which applies them to whoever has the item active (in hand, worn,
    /// the arrows its weapon takes) exactly while the game runs the item's equipment program, and which Kiln clients' tooltips read.</summary>
    private static void ModBonuses(BlockContext ctx, Lowered low, Guid item, IReadOnlyDictionary<Stat, double> mod)
    {
        if (mod.Count == 0) return;
        var id = BlockIds.Fnv(item);
        var list = mod.Select(x => (Attribute: BlockIds.Fnv(x.Key.Attribute), x.Value)).ToArray();
        var owner = ctx.Mod;
        low.AfterCommit(() => GearRuntime.AddModBonuses(owner, id, list));
        low.Json["modBonuses"] = new JsonObject(list.Select(x => KeyValuePair.Create($"0x{x.Attribute:x8}", (JsonNode?)x.Value)));
    }

    /// <summary>The class's own attack time in seconds, the tooltip's "Attack Speed" row of the game's weapons of the class (daggers 0.4, one-handed
    /// weapons and wands 0.6, two-handed weapons 0.775); null for a class without one (a bow, a staff, a shield).</summary>
    internal static double? AttackSeconds(WeaponClass cls) => cls.Key switch
    {
        "daggers" => 0.4,
        "sword" or "axe" or "mace" or "wand" => 0.6,
        "greatsword" or "greataxe" or "hammer" => 0.775,
        _ => null,
    };

    /// <summary>A weapon's numbers past the basics: their configs and fields go on the draft, their rows into <paramref name="rows"/>.</summary>
    private static void WeaponNumbers(Draft d, WeaponClass cls, WeaponStats s, List<JsonObject> rows, bool wand, Dictionary<Stat, double> mod)
    {
        var block = d.Ctx.Block;
        static bool Bad(double? v, double min) => v is { } x && (!double.IsFinite(x) || x < min);
        Bonuses(d, s.Bonus, "stats.bonus", rows, mod);
        if (Bad(s.Overcharge, 0)) throw new BlockError(block, "stats.overcharge", $"{s.Overcharge} is less than 0");
        if (Bad(s.DrawTime, 0)) throw new BlockError(block, "stats.drawTime", $"{s.DrawTime} is less than 0");
        if (Bad(s.ChargeTime, 0)) throw new BlockError(block, "stats.chargeTime", $"{s.ChargeTime} is less than 0");
        if (Bad(s.FireTime, 0)) throw new BlockError(block, "stats.fireTime", $"{s.FireTime} is less than 0");
        if (Bad(s.ParryPower, 0)) throw new BlockError(block, "stats.parryPower", $"{s.ParryPower} is less than 0");
        if (s.ArrowSpeed is { } speed && (!double.IsFinite(speed) || speed <= 0)) throw new BlockError(block, "stats.arrowSpeed", $"{speed} must be more than 0");
        if (s.AttackSpeed is { } fast && (!double.IsFinite(fast) || fast < ActionSpeed.Min || fast > ActionSpeed.Max))
            throw new BlockError(block, "stats.attackSpeed", $"{fast} is outside {ActionSpeed.Min}..{ActionSpeed.Max}");
        if (s.ExtraArrows is < 0 or > 255) throw new BlockError(block, "stats.extraArrows", $"{s.ExtraArrows} is outside 0..255");
        if (s.DrawTime != null && s.ChargeTime != null)
            throw new BlockError(block, "stats.chargeTime", "drawTime and chargeTime are one number of the item (a bow's draw is its charge): give one of them");

        // Overcharge: the wand's rolls read it; a wand block that says none has none (the starter wand's 12% would be a number no attack of it reads)
        if (s.Overcharge is { } oc)
        {
            d.Rules[$"impactValues.0x{ConfigOvercharge:x8}"] = oc;
            if (oc > 0) rows.Add(Row(RowOvercharge, "Percentage", oc, false));
        }
        else if (wand) d.Rules[$"impactValues.0x{ConfigOvercharge:x8}"] = 0;
        if (s.DrawTime is { } draw)
        {
            d.Rules[$"impactValues.0x{ConfigChargeTime:x8}"] = draw;
            rows.Add(Row(RowDrawSpeed, "Duration", draw, false));
        }
        if (s.ChargeTime is { } charge)
        {
            d.Rules[$"impactValues.0x{ConfigChargeTime:x8}"] = charge;
            rows.Add(Row(RowChargeTimeId, "Duration", charge, false));
        }
        if (s.FireTime is { } fire) d.Rules[$"impactValues.0x{ConfigFireTime:x8}"] = fire;
        if (s.ArrowSpeed is { } arrows)
        {
            d.Rules["equipment.placedEntityLocalSpawnVelocity.z"] = arrows;
            rows.Add(Row(RowArrowSpeed, "Percentage", arrows / ArrowSpeedBase - 1, true));
        }
        if (s.ParryPower is { } parry)
        {
            d.Rules[$"impactValues.0x{ConfigParryPower:x8}"] = parry;
            rows.Add(Row(RowParryPower, "Normal", parry, false));
        }
        if (s.AttackSpeed is { } rate)
        {
            if (AttackSeconds(cls) is { } seconds) rows.Add(Row(RowAttackSpeed, "Duration", seconds / rate, false));
            var game = d.Game;
            d.Low.AfterCommit(() => GearRuntime.AddItemSpeed(d.Ctx.Mod, game, rate));
            d.Low.Json["attackSpeed"] = rate;
        }
        if (s.ExtraArrows is > 0 and var extra)
        {
            rows.Add(Row(RowMultishot, "Normal", extra, true));
            var game = d.Game;
            d.Low.AfterCommit(() => GearRuntime.AddExtraArrows(d.Ctx.Mod, game, extra));
            d.Low.Json["extraArrows"] = extra;
        }
    }
}
