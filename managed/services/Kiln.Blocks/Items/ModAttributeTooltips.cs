// SPDX-License-Identifier: MIT
// Mods' own attributes on gear (EquipBonus.Of, since 0.2.0-dev.32.37): the game's item tooltip has rows only for its own
// configs, so a Kiln client shows each mod attribute bonus as a line in the item's detail view (Ui.Tooltip.AddLines,
// "+15% Spell Echo"), right after the stats. Registered where the item's block is compiled on a game client; a dedicated
// server shows nothing and needs nothing.
namespace Kiln;

internal static class ModAttributeTooltips
{
    private static readonly object Lock = new();
    private static readonly Dictionary<uint, UiValueRegistration> Registered = new();

    /// <summary>The bonus as a tooltip line's text: "+15% Spell Echo", "+3 Rage", "Spell Echo x1.2" for a multiplier.</summary>
    internal static string Text(Stat stat, double value)
    {
        var a = Attributes.FindMod(stat.Attribute);
        var name = a?.DisplayName ?? stat.Key;
        var inv = System.Globalization.CultureInfo.InvariantCulture;
        if (a is not null && a.GuidOf(ModAttributeSlot.Multiplier) == stat.Attribute) return $"{(value >= 0 ? "+" : "")}{Math.Round(value * 100, 2).ToString("0.##", inv)}% {name} (base)";
        var shown = a is null ? value.ToString("0.##", inv) : a.Format switch
        {
            AttributeFormat.Percent or AttributeFormat.Share or AttributeFormat.Multiplier => Math.Round(value * 100, 2).ToString("0.##", inv) + "%",
            _ => a.DisplayValue(value),
        };
        if (value >= 0 && !shown.StartsWith('+')) shown = "+" + shown;
        return $"{shown} {name}";
    }

    /// <summary>An item's lines, made when first shown and made again until every attribute they name is defined (a data
    /// file's armour is compiled before the mod's code defines its attributes: their names and formats come later).</summary>
    internal sealed class Lines(KeyValuePair<Stat, double>[] worn)
    {
        private UiTooltipLines? _done;

        internal UiTooltipLines Get()
        {
            if (_done is { } done) return done;
            var all = true;
            var lines = new TooltipLine[worn.Length];
            for (var i = 0; i < worn.Length; i++)
            {
                var (stat, value) = (worn[i].Key, worn[i].Value);
                all &= Attributes.FindMod(stat.Attribute) is not null;
                lines[i] = new TooltipLine(Text(stat, value), value >= 0 ? TooltipColor.Positive : TooltipColor.Negative);
            }
            var answer = UiTooltipLines.With(lines);
            if (all) _done = answer;
            return answer;
        }
    }

    /// <summary>After an item's commit: its lines, on a game client (replacing the item's earlier lines on a reload).</summary>
    internal static void Add(uint item, IReadOnlyDictionary<Stat, double> worn)
    {
        bool client;
        try
        {
            client = Client.Available && Client.IsClient;
        }
        catch (Exception)
        {
            client = false;
        }
        if (!client || worn.Count == 0) return;
        var lines = new Lines(worn.ToArray());
        lock (Lock)
        {
            if (Registered.Remove(item, out var old)) old.Dispose();
            try
            {
                Registered[item] = Ui.Tooltip.AddLines(new ItemId(item), (in UiValueContext _, in UiItemView _) => lines.Get(), TooltipPlace.AfterStats);
            }
            catch (Exception e)
            {
                BlocksBridge.Log(LogLevel.Warn, $"blocks: the mod attribute lines of item 0x{item:x8} are not in its tooltip: {e.Message}");
            }
        }
    }
}
