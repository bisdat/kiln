// SPDX-License-Identifier: MIT
// Lab-only (see RegistryProofTestMod.cs). attr-gear (items 0.1.10): the items registry's raw map (items.configs) sampled as a
// gamedata registry's raw map is (RegistryProofTestMod.GameData.cs: every key counted by its kind, one round trip per writable kind),
// over the items' kiln.gamedata entries (Content.ItemData), and the add of a config an item lacks: a key added through the raw map
// (with the equipment bonus's tooltip row) and a named weapon field added to an item without it, each read back through the
// registry, raw by kiln.gamedata's path and in the item's tooltip rows (Content.TooltipValues), then taken back: an effect each
// (the suite's "effects", PASS/FAIL in kiln.log; kilnctl does not judge them).
using System.Globalization;
using System.Text.Json.Nodes;
using Kiln;

namespace RegistryProofTest;

public sealed unsafe partial class RegistryProofTestMod
{
    private void SampleItemConfigs(string registry, string field, string configs, List<(Probed E, string Id)> entries, JsonObject table)
    {
        var data = new List<(GameDataEntry E, string Id)>();
        foreach (var (e, id) in entries)
        {
            GameDataEntry? g = null;
            try { g = Content.ItemData.Get(e.Guid); } catch (Exception) { }
            if (g is not null && g.Guid == e.Guid) data.Add((g, id));
        }
        Log.Info($"registry-proof-test: {registry}.{field}: {data.Count} of {entries.Count} items with kiln.gamedata's item data");
        _kinds[$"{registry}.{field}"] = CountMapKinds(registry, field, configs, data, table);
        foreach (var mode in new[] { "sint32", "sint32-refusal", "uint32", "uint32-refusal", "float", "time", "bool", "enum" })
            if (SampleMapKey(registry, field, configs, data, mode, data.Count) is { } m) _samples.Add(m);  // every item: 9 enum keys on 27235125
        AddEffect(registry, data, $"{field}.0x7a1297c6", "0x7a1297c6", 0.08, 0x380ba786, 8);  // melee critical chance, its row 8 %
        AddEffect(registry, data, "overcharge", "0xbc34a504", 0.4, 0x385ebd13, 40);         // a named weapon field, its row 40 %
    }

    /// <summary>The add of a config an item lacks (attr-gear R1): the first item with tooltip rows and without the config takes
    /// <paramref name="value"/> through <paramref name="place"/>; the registry reads it back, kiln.gamedata finds the config in the
    /// item's configs with that value, the item's tooltip shows the row <paramref name="row"/> at <paramref name="shown"/>; the
    /// change taken back, the item has neither.</summary>
    private void AddEffect(string registry, List<(GameDataEntry E, string Id)> items, string place, string config, double value, uint row, int shown)
    {
        var q = $"{registry}.{place}";
        foreach (var (e, id) in items.Take(2000))
        {
            if (HasConfig(e, config) || e.TooltipValues().Count == 0) continue;
            var (ok, refusal, _) = Change(registry, id, place, JsonValue.Create(value), out var handle);
            if (!ok)
            {
                Log.Info($"registry-proof-test: add {q} on {id} refused: {refusal}");
                continue;
            }
            var back = Read(registry, id, place);
            var raw = HasConfig(e, config) ? RawNumber(e, config) : null;
            var tip = e.TooltipValues().FirstOrDefault(r => r.LocaId == row);
            var reverted = Finish(handle, true).Outcome == Reverted;
            var gone = !HasConfig(e, config) && e.TooltipValues().All(r => r.LocaId != row);
            var readOk = back is not null && double.TryParse(back, NumberStyles.Float, CultureInfo.InvariantCulture, out var b) && Math.Abs(b - value) < 1e-6;
            var rawOk = raw is { } r0 && Math.Abs(r0 - value) < 1e-6;
            var tipOk = tip is not null && tip.Raw == shown;
            var observed = $"{id}: read {back ?? "null"}, config {(raw is { } r1 ? r1.ToString(CultureInfo.InvariantCulture) : "none")}, row " +
                           $"{(tip is null ? "none" : tip.Raw.ToString(CultureInfo.InvariantCulture))}; taken back: {(reverted ? "reverted" : "not reverted")}, " +
                           $"{(gone ? "config and row gone" : "still there")}";
            var all = readOk && rawOk && tipOk && reverted && gone;
            _effects.Add(new JsonObject { ["field"] = q, ["setting"] = $"add {value.ToString(CultureInfo.InvariantCulture)}", ["observed"] = observed,
                                          ["result"] = all ? "followed" : "not followed" });
            Check(all, $"add {q} to an item without it, its tooltip row, and taken back: {observed}");
            return;
        }
        Log.Info($"registry-proof-test: INCONCLUSIVE add {q}: no item with tooltip rows and without the config took it");
    }

    // the config by its id through kiln.gamedata's path (the item's configs as they are now): none when the path names no config
    private static bool HasConfig(GameDataEntry e, string config) => RawNumber(e, config) is not null;

    private static double? RawNumber(GameDataEntry e, string config)
    {
        try
        {
            var v = e.Get("impactValues." + config + ".value");
            return v.Type switch { ContentValueType.Float => v.Number, ContentValueType.Int => v.Integer, _ => null };
        }
        catch (Exception) { return null; }
    }
}
