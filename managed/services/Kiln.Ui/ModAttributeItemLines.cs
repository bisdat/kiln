// SPDX-License-Identifier: MIT
// Mod attribute bonuses in item tooltips (since 0.2.0-dev.32.37, lane modattr-equip): the game's tooltip shows rows for its own
// configs only (a row is a loca text of the game's), so a Kiln client shows each mod attribute bonus an item carries as a line
// after its stats ("+15% Spell Echo"), on the game's items and mods' items alike (Ui.Tooltip.AddLines for every item). The
// bonuses come from where the world runs (Attributes.ItemBonuses): a host's own table, a joined client's copy of its server's
// (ModAttributeRelay), never a joined client's own registry, so a client with a mod its server lacks shows nothing for it
// (attr-gear's attack-speed lesson), and an attribute only the server's mods define reads by the server's name and format. A
// dedicated server draws nothing; a vanilla client has no such line.
namespace Kiln;

internal static class ModAttributeItemLines
{
    private static readonly object Lock = new();
    private static UiValueRegistration? _lines;
    // item -> its lines for one table generation (the provider runs every frame a tooltip is open: no allocation then)
    private static readonly Dictionary<uint, (ulong Generation, UiTooltipLines Lines)> Cache = new();

    internal static void Install()
    {
        lock (Lock)
        {
            if (_lines is not null) return;
            try
            {
                if (!Client.Available || !Client.IsClient) return;
                _lines = Ui.Tooltip.AddLines(static (in UiValueContext _, in UiItemView item) => LinesFor(item.Item), TooltipPlace.AfterStats);
            }
            catch (Exception e)
            {
                Backend.Current.Log(0, LogLevel.Warn, $"mod attributes: item tooltips show no mod attribute bonuses: {e.Message}");
            }
        }
    }

    /// <summary>The lines of an item's mod attribute bonuses (none: <see cref="UiTooltipLines.None"/>).</summary>
    internal static UiTooltipLines LinesFor(ItemId item)
    {
        if (item.Value == 0) return UiTooltipLines.None;
        var gen = Generation();
        lock (Lock)
            if (Cache.TryGetValue(item.Value, out var c) && c.Generation == gen) return c.Lines;
        var bonuses = Attributes.ItemBonuses(item);
        UiTooltipLines lines;
        if (bonuses.Count == 0) lines = UiTooltipLines.None;
        else
        {
            var all = new TooltipLine[bonuses.Count];
            var defined = true;
            for (var i = 0; i < all.Length; i++)
            {
                defined &= bonuses[i].Known;  // defined here, or named by the server (a server-side mod's attribute)
                all[i] = new TooltipLine(bonuses[i].Text, bonuses[i].Value >= 0 ? TooltipColor.Positive : TooltipColor.Negative);
            }
            lines = UiTooltipLines.With(all);
            if (!defined) return lines;  // a name or a format still to come (a mod defines it later): made again next time
        }
        lock (Lock)
        {
            if (Cache.Count > 4096) Cache.Clear();
            Cache[item.Value] = (gen, lines);
        }
        return lines;
    }

    // the table's generation where the world runs: a host's own, a joined client's copy
    private static ulong Generation() => ModAttributeItems.IsJoinedClient() ? ModAttributeItems.RemoteGeneration : ModAttributeItems.Generation();

    /// <summary>Tests only.</summary>
    internal static void ResetForTests()
    {
        lock (Lock) Cache.Clear();
    }
}
