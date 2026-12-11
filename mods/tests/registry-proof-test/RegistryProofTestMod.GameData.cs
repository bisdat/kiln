// SPDX-License-Identifier: MIT
// Lab-only (as RegistryProofTestMod.cs): the live samples of dev.32's registries whose entries are kiln.gamedata's, buffs (the
// buff collection's records) and abilities (action sequences). Their entries come from Content.Buffs / Content.Sequences (kiln
// .content's enumeration has no such registry); a row's members are read raw by kiln.gamedata paths from the entry it lists (a
// buff's record; a sequence's first part, so an ability's "subSequences[0]." is left off); the bytes are the buff collection's
// and the sequence resource's. An eventTime row (abilities.timing.*) is probed earlier, never later: the first event of a kind
// moved earlier stays the first of its kind, so its raw path names it before and after the write. dev.32 round 2: an impactConfig
// row (buffs.magnitude: the buff's one whole or fractional config; buffs.tick.interval: the time config of the buff's program, by
// the row's "programs") is counted per config kind and sampled per kind, as kiln.content's impact configs are (a Sint32 whole
// round trip and its fractional refusal, a float fractional round trip, a time round trip). dev.32 R2d: a raw map row (buffs.configs,
// conv configMap) is counted per key by its kind, which the raw config's own type must agree with, and each writable kind the build
// has is sampled on one key of that kind (MapKindProbe).
using System.Globalization;
using System.Text.Json.Nodes;
using Kiln;

namespace RegistryProofTest;

public sealed unsafe partial class RegistryProofTestMod
{
    private static readonly string[] GameDataLive = { "buffs", "abilities", "impacts", "spawns" };  // spawns: round 3 (G11)
    private const string SubSequence0 = "subSequences[0].";

    private static GameDataRegistry GameDataOf(string registry) =>
        registry switch { "buffs" => Content.Buffs, "impacts" or "spawns" => Content.Templates, _ => Content.Sequences };

    private static uint Fnv1a(byte[] data)
    {
        var h = 2166136261u;
        foreach (var b in data) h = (h ^ b) * 16777619u;
        return h;
    }

    /// <summary>The kiln.gamedata path of a row's member from the entry kiln.gamedata lists.</summary>
    internal static string GameDataPath(string registry, string path) =>
        registry == "abilities" && path.StartsWith(SubSequence0, StringComparison.Ordinal) ? path[SubSequence0.Length..] : path;

    /// <summary>An eventTime probe: 0.75 x the first event's time (earlier, so it stays the first of its kind); none at 0.</summary>
    internal static JsonNode? EventTimeProbe(JsonNode? v) =>
        v is JsonValue t && t.TryGetValue<double>(out var s) && s > 0 ? JsonValue.Create(Math.Round(s * 0.75, 6)) : null;

    /// <summary>A canonical element row is read from its parent list, not from a literal "[]" field.</summary>
    internal static string GameDataRoot(string field) => field.IndexOf("[].", StringComparison.Ordinal) is var at && at >= 0 ? field[..at] : field;

    /// <summary>All original element indices, including null leaves; scalar rows keep their existing place and paths.</summary>
    internal static (string Place, int? Element, List<string> Paths, JsonNode? Read)[]? GameDataPlaces(
        string registry, string field, JsonObject rows, List<string> paths, JsonNode? read)
    {
        var at = field.IndexOf("[].", StringComparison.Ordinal);
        if (at < 0) return new[] { (field, (int?)null, paths.Select(p => GameDataPath(registry, p)).ToList(), read) };
        var list = field[..at];
        var leaf = field[(at + 3)..];
        if (read is not JsonArray elements || rows[list]?["paths"]?[0] is not JsonValue v || !v.TryGetValue<string>(out var parent)) return null;
        return elements.Select((element, index) =>
        {
            var selected = parent.EndsWith("#*]", StringComparison.Ordinal) ? parent[..^2] + index.ToString(CultureInfo.InvariantCulture) + "]" : parent + $"[{index}]";
            return ($"{list}[{index}].{leaf}", (int?)index, paths.Select(p => GameDataPath(registry, selected + "." + p)).ToList(),
                element is JsonObject obj ? Leaf(obj, leaf) : null);
        }).ToArray();
    }

    /// <summary>Config kinds count present leaves, not abilities; absent world entries still count once by their parent id.</summary>
    internal static Dictionary<string, int> GameDataKindCounts(JsonNode? read, string field, bool inWorld, Func<int, string?> kindOf)
    {
        var counts = new Dictionary<string, int>(StringComparer.Ordinal);
        void Add(string kind) => counts[kind] = counts.GetValueOrDefault(kind) + 1;
        var at = field.IndexOf("[].", StringComparison.Ordinal);
        if (at < 0)
        {
            var holds = read is JsonValue v && v.TryGetValue<double>(out _);
            if (ConfigKind(inWorld ? kindOf(0) : null, holds, inWorld) is { } kind) Add(kind);
            return counts;
        }
        if (read is not JsonArray elements) { Add(inWorld ? "unknown" : "notInWorld"); return counts; }
        var leaf = field[(at + 3)..];
        for (var i = 0; i < elements.Count; ++i)
            if (elements[i] is JsonObject obj && Leaf(obj, leaf) is not null) Add(inWorld ? kindOf(i) ?? "unknown" : "unknown");
        if (!inWorld && counts.Count == 0) Add("notInWorld");
        return counts;
    }

    // Moving a later event earlier must not pass its predecessor of the same kind (P62/P65).
    private static JsonNode? EventElementTimeProbe(JsonArray elements, int index)
    {
        if (elements[index] is not JsonObject obj || Leaf(obj, "time") is not JsonValue time || !time.TryGetValue<double>(out var t)) return null;
        if (index == 0) return EventTimeProbe(time);
        if (elements[index - 1] is not JsonObject prev || Leaf(prev, "time") is not JsonValue value || !value.TryGetValue<double>(out var before) || before < 0 || before >= t) return null;
        var probe = Math.Round(t - (t - before) * 0.25, 6);
        return probe >= before && probe < t ? JsonValue.Create(probe) : null;
    }

    internal static JsonNode? GameDataProbe(string field, JsonObject row, JsonNode read, JsonArray? raw, string mode, JsonArray? elements, int? element)
    {
        var conv = (string?)row["conv"] ?? "";
        if (field.EndsWith("[].time", StringComparison.Ordinal) && elements is not null && element is { } index) return EventElementTimeProbe(elements, index);
        if (conv is "time" or "eventTime") return EventTimeProbe(read);
        if (conv == "list" && read is JsonArray list)
        {
            for (var i = 0; i < list.Count; ++i)
                if (EventElementTimeProbe(list, i) is { } time)
                {
                    var probe = list.DeepClone().AsArray();
                    SetLeaf(probe[i]!.AsObject(), "time", time);
                    return probe;
                }
            return null;
        }
        // attr-gear R4: a release's chance (0..1) halves, or becomes 0.5 from 0 (the float probe's x1.25 of the usual 1 leaves its range)
        if (field.EndsWith("[].chance", StringComparison.Ordinal) && read is JsonValue cv && cv.TryGetValue<double>(out var c))
            return JsonValue.Create(c == 0 ? 0.5 : Math.Round(c * 0.5, 6));
        var kind = KindOfMode(mode);
        return mode.Length > 0 && (IsWholeKind(kind) || mode == "enum") ? ConfigKindProbe(mode, read, row)
            : ProbeOf(read, raw, row, Array.Empty<string>());
    }

    /// <summary>attr-gear R4: the probe of a reference leaf of an event list (abilities' releases[].skill, .forbiddenSkill): another id of
    /// the referenced table, also over none (most releases name no skill, none names a forbidden one on 27235125, so a null leaf is
    /// probed too: the write gives it a node, the revert takes it back). Null when the table gives no other id.</summary>
    internal static JsonNode? GameDataRefProbe(JsonNode? read, IReadOnlyList<string> ids)
    {
        var current = read is JsonValue v && v.TryGetValue<string>(out var s) ? s : null;
        return ids.FirstOrDefault(i => i != current) is { } other ? JsonValue.Create(other) : null;
    }

    /// <summary>Parent event lists are probed through time leaves: a whole replacement would also touch absent configs.</summary>
    internal static JsonArray GameDataProbeEdits(string registry, string id, string field, JsonNode? read, JsonNode probe)
    {
        if (read is JsonArray before && probe is JsonArray after && before.Count == after.Count)
        {
            var edits = new JsonArray();
            for (var i = 0; i < before.Count; ++i)
                if (before[i] is JsonObject b && after[i] is JsonObject a && Leaf(a, "time") is { } time && !JsonNode.DeepEquals(Leaf(b, "time"), time))
                    edits.Add(Edit(registry, id, $"{field}[{i}].time", time));
            if (edits.Count > 0) return edits;
        }
        return new JsonArray(Edit(registry, id, field, probe));
    }

    private static AssetKey? GameDataResourceOf(string registry, GameDataEntry e)
    {
        if (registry == "abilities") return new AssetKey(e.Guid, "keen::actor::ActorSequenceResource");
        if (registry is "impacts" or "spawns") return new AssetKey(e.Guid, "keen::ecs::TemplateResource");  // a template's own resource (impacts: round 2; spawns: round 3)
        if (registry == "items") return new AssetKey(e.Guid, "keen::ItemInfo");  // attr-gear R2: items.configs over the items' item data
        var keys = Assets.ListResources(Assets.TypeHash("keen::BuffTypeCollectionResource"));
        return keys.Length > 0 ? keys[0] : null;
    }

    private static JsonNode? GameDataRaw(string registry, GameDataEntry e, string path)
    {
        try { return RawValue(e.Get(GameDataPath(registry, path))); }
        catch (Exception) { return null; }
    }

    /// <summary>Every mapped row of a gamedata registry over the game's entries kiln.gamedata lists now (clones are no registry
    /// entry; an ability is its sequence's first part).</summary>
    private void SampleGameData(string registry)
    {
        var map = JsonNode.Parse(File.ReadAllText(Path.Combine(_kiln, "regmap", "common", registry + ".json")))!;
        var table = _ids[registry]?.AsObject();
        if (table is null) { Log.Info($"registry-proof-test: unproven: {registry}: no id table yet"); return; }
        var entries = new List<(GameDataEntry E, string Id)>();
        var seen = 0;
        foreach (var e in GameDataOf(registry))
        {
            if (e.IsClone) continue;
            if (registry == "abilities" && e.Id != Fnv1a(e.Guid.ToByteArray())) continue;  // a later part of a sequence (kiln.gamedata's sub_id)
            ++seen;
            var id = registry == "buffs"
                ? (string?)table["#" + e.Id.ToString(CultureInfo.InvariantCulture)]
                : (string?)table[BytesText(e.Guid)] ?? (string?)table[e.Guid.ToString()];
            if (id != null) entries.Add((e, id));
        }
        Log.Info($"registry-proof-test: {registry}: {seen} game entries, {entries.Count} with a Kiln id (of {table.Count})");
        var rows = map["rows"]!.AsObject();
        foreach (var (field, rowNode) in rows)
        {
            var row = rowNode!.AsObject();
            var paths = row["paths"]?.AsArray().Select(p => (string)p!).ToList() ?? new List<string>();
            if ((string?)row["state"] == "unmapped" || paths.Count == 0) continue;
            if ((string?)row["conv"] == "configMap")
            {
                var configs = GameDataPath(registry, paths[0]);
                _kinds[$"{registry}.{field}"] = CountMapKinds(registry, field, configs, entries, table);
                foreach (var mode in new[] { "sint32", "sint32-refusal", "uint32", "uint32-refusal", "float", "time", "bool", "enum" })
                    if (SampleMapKey(registry, field, configs, entries, mode) is { } m) _samples.Add(m);
                continue;
            }
            if ((string?)row["conv"] == "impactConfig")
            {
                _kinds[$"{registry}.{field}"] = CountGameDataKinds(registry, field, row, rows, paths, entries, table);
                foreach (var mode in ConfigModes())  // dev.32 J1c: the scaled kinds too
                    if (SampleGameDataRow(registry, field, row, rows, paths, entries, mode) is { } m) _samples.Add(m);
                continue;
            }
            if (SampleGameDataRow(registry, field, row, rows, paths, entries) is { } s) _samples.Add(s);
        }
    }

    /// <summary>The coarse kind of a raw config as kiln.gamedata reads it (a whole number, a number, a time, a bool, an enum's
    /// name, a reference): what a raw map key's kind must agree with. Null when it is none of these.</summary>
    internal static string? RawKindOf(ContentValue v) => v.Type switch
    {
        ContentValueType.Int when v.Name is not null => "enum",
        ContentValueType.Int => "whole",
        ContentValueType.Float => "float",
        ContentValueType.Time => "time",
        ContentValueType.Bool => "bool",
        ContentValueType.Guid => "reference",
        _ => null,
    };

    /// <summary>Whether a raw map key's kind (the registry's) is the raw config's (kiln.gamedata's): sint32 and uint32 are whole
    /// numbers; a scaled or another read-only kind is read as Kiln can.</summary>
    internal static bool KindsAgree(string mapKind, string? rawKind) => mapKind switch
    {
        "sint32" or "uint32" => rawKind == "whole",
        "scaled" or "other" => true,
        _ => mapKind == rawKind,
    };

    /// <summary>The probe of a raw map key of one kind: a whole number one more (one less at its storage's top), its fractional
    /// refusal (a half more), a float a quarter more (fractional), a time a quarter second more, a bool the other one, an enum
    /// another of its own names. Null when there is none.</summary>
    internal static JsonNode? MapKindProbe(string mode, JsonNode? read, JsonArray? values)
    {
        double d = 0;
        var number = read is JsonValue v && v.TryGetValue(out d);
        switch (mode)
        {
            case "sint32" when number: return JsonValue.Create(d + (d < int.MaxValue ? 1 : -1));
            case "uint32" when number: return JsonValue.Create(d + (d < uint.MaxValue ? 1 : -1));
            case "sint32-refusal" or "uint32-refusal" when number: return JsonValue.Create(Math.Floor(d) + 0.5);
            case "float" when number:
                var f = Math.Round(d + 0.25, 6);
                return JsonValue.Create(f == Math.Floor(f) ? f + 0.125 : f);
            case "time" when number: return JsonValue.Create(Math.Round(d + 0.25, 6));
            case "bool" when read is JsonValue b && b.TryGetValue<bool>(out var on): return JsonValue.Create(!on);
            case "enum": return values?.Select(x => (string?)x).FirstOrDefault(n => n is not null && n != (string?)read) is { } other ? JsonValue.Create(other) : null;
            default: return null;
        }
    }

    /// <summary>Every key of the raw map of every id-table entry the lab's world holds, by its kind (the registry's, agreeing with
    /// the raw config's type, else "unknown"); an entry Content.Buffs does not list is "notInWorld" (named).</summary>
    private JsonObject CountMapKinds(string registry, string field, string configs, List<(GameDataEntry E, string Id)> entries, JsonObject table)
    {
        string[] kinds = { "sint32", "uint32", "float", "time", "bool", "enum", "reference", "scaled", "other" };
        var counts = new SortedDictionary<string, int>(StringComparer.Ordinal);
        foreach (var k in kinds) counts[k] = 0;
        counts["unknown"] = 0;
        counts["notInWorld"] = 0;
        var outside = new JsonArray();
        var byId = new Dictionary<string, GameDataEntry>(StringComparer.Ordinal);
        foreach (var (e, id) in entries) byId[id] = e;
        foreach (var (_, idNode) in table)
        {
            if ((string?)idNode is not { } id) continue;
            if (!byId.TryGetValue(id, out var e)) { counts["notInWorld"]++; outside.Add(id); continue; }
            var text = Read(registry, id, field);
            if (text is null || JsonNode.Parse(text) is not JsonObject map) { counts["unknown"]++; continue; }
            foreach (var (key, cell) in map)
            {
                var kind = (string?)cell?["kind"] ?? "";
                string? raw, why = null;
                try { raw = RawKindOf(e.Get(configs + "." + key)); }
                catch (Exception x) { raw = null; why = x.Message; }
                if (Array.IndexOf(kinds, kind) >= 0 && KindsAgree(kind, raw)) counts[kind]++;
                else
                {
                    counts["unknown"]++;
                    // attr-gear: each key the lab cannot agree is named (the first 40), with what kiln.gamedata reads there
                    if (counts["unknown"] <= 40)
                        Log.Info($"registry-proof-test: {registry}.{field}: {id} key {key}: the registry's kind {kind}, kiln.gamedata's " +
                                 $"{raw ?? "none"}{(why is null ? "" : " (" + why + ")")}");
                }
            }
        }
        _notInWorld[$"{registry}.{field}"] = outside;
        Log.Info($"registry-proof-test: {registry}.{field}: raw map keys by kind over {table.Count} entries: " + string.Join(", ", counts.Select(p => $"{p.Key} {p.Value}")));
        var o = new JsonObject();
        foreach (var (k, v) in counts) o[k] = v;
        return o;
    }

    /// <summary>One sample of a raw map's writable kind: a key of that kind on an entry the world holds, written through the key's
    /// place ("configs.0x..."), read back through it and raw by kiln.gamedata's path, reverted, the resource's bytes equal after.</summary>
    private JsonObject? SampleMapKey(string registry, string field, string configs, List<(GameDataEntry E, string Id)> entries, string mode,
                                     int scan = 600)
    {
        var q = $"{registry}.{field}";
        var kind = mode.Replace("-refusal", "", StringComparison.Ordinal);
        var why = new SortedDictionary<string, int>(StringComparer.Ordinal);
        void Skip(string reason) => why[reason] = why.GetValueOrDefault(reason) + 1;
        var tries = 0;
        foreach (var (e, id) in entries.Take(scan))
        {
            if (Read(registry, id, field) is not { } text || JsonNode.Parse(text) is not JsonObject map) continue;
            foreach (var (key, cell) in map)
            {
                if ((string?)cell?["kind"] != kind) continue;
                var place = field + "." + key;
                JsonArray Raw() { try { return new JsonArray(RawValue(e.Get(configs + "." + key))); } catch (Exception) { return new JsonArray((JsonNode?)null); } }
                var readText = Read(registry, id, place);
                if (readText is null || JsonNode.Parse(readText) is not { } read) { Skip("read failed"); continue; }
                var s = new JsonObject { ["field"] = q, ["key"] = key, ["entry"] = id, ["element"] = null, ["read"] = read.DeepClone(), ["configKind"] = kind };
                var resource = GameDataResourceOf(registry, e);
                s["rawBefore"] = Raw();
                if (s["rawBefore"] is JsonArray rb && rb.Any(x => x is null)) { Skip("raw member unreadable"); continue; }
                s["bytesBefore"] = BytesSha(resource);
                var probe = MapKindProbe(mode, read, cell?["values"] as JsonArray);
                if (probe is null || JsonNode.DeepEquals(probe, read)) { Skip("no probe"); continue; }
                var (ok, refusal, exact) = Change(registry, id, place, probe, out var handle);
                s["probe"] = probe.DeepClone();
                if (mode.EndsWith("-refusal", StringComparison.Ordinal))
                {
                    s["expectRefused"] = true;
                    s["refused"] = !ok && exact;
                    s["refusalCode"] = exact ? "not_exact" : "";
                    s["refusalReason"] = refusal;
                    s["readBack"] = JsonNode.Parse(Read(registry, id, place) ?? "null");
                    s["rawAfter"] = Raw();
                    if (ok) s["reverted"] = Finish(handle, true).Outcome == Reverted;
                    s["bytesAfter"] = BytesSha(resource);
                    return s;
                }
                if (!ok && IsDisagreement(refusal)) { s["error"] = "the live back-end refused the probe: " + refusal; return s; }
                if (!ok)
                {
                    Skip("probe refused: " + refusal);
                    if (++tries >= 20) goto done;
                    continue;
                }
                var back = Read(registry, id, place);
                s["readBack"] = back is null ? null : JsonNode.Parse(back);
                s["rawAfter"] = Raw();
                s["reverted"] = Finish(handle, true).Outcome == Reverted;
                s["bytesAfter"] = BytesSha(resource);
                return s;
            }
        }
    done:
        Log.Info($"registry-proof-test: no sample of {q} ({kind} key, {entries.Count} entries): " + (why.Count == 0 ? "no key of this kind" : string.Join(", ", why.Select(p => $"{p.Key} x{p.Value}"))));
        return null;
    }

    /// <summary>The kind ("sint32", "float", "time") and raw value of an impactConfig row's config on one gamedata entry: the
    /// entry's one whole or fractional config ("shown"); the config its Impact program reads ("program": the row's "programs" by
    /// the program's GUID the entry holds); a named "0x" id. Null when the entry has none (no guess).</summary>
    internal static (string Kind, JsonNode? Raw)? GameDataConfigOf(string registry, GameDataEntry e, JsonObject row, List<string> paths)
    {
        try
        {
            var configs = GameDataPath(registry, paths[0]);
            if ((string?)row["config"] == "shown")
                return ShownEntry(e.GetJson(configs)) is { } x ? (x.Type == ContentValueType.Int ? "sint32" : "float", x.Value?.DeepClone()) : null;
            string? id = (string?)row["config"];
            if (id == "program")
            {
                if (paths.Count < 2) return null;
                var prog = e.Get(GameDataPath(registry, paths[1]));
                id = prog.Type == ContentValueType.Guid ? (string?)row["programs"]?[prog.Guid.ToString()] : null;
            }
            if (id is null || !id.StartsWith("0x", StringComparison.Ordinal)) return null;
            var v = e.Get(configs + "." + id);
            JsonNode? json = null;
            try { json = e.GetJson(configs + "." + id); }
            catch (Exception) { }
            // TM2: a member of the config ("0x<id>.<member>") is the kind of its own storage, not its config's type
            var kind = id.Contains('.', StringComparison.Ordinal) ? MemberKindOf(json is JsonObject o ? (string?)o["type"] : null) : GameDataKindOf(json, v);
            return kind is null ? null : (kind, RawValue(v));
        }
        catch (Exception) { return null; }
    }

    /// <summary>dev.32 J1c: the kind of a gamedata entry's config by its own type (kiln.gamedata's JSON of the config: configType)
    /// and its value (an enum config's value has a name: impacts.pushBack). Review of J1c: a core without configType (before
    /// 0.2.0-dev.32) gives none, so the entry counts unknown and the row stays unproven, as kiln.content's items do
    /// (<see cref="ConfigOf"/>); never a guess from the value's storage, which counts a scaled config as a plain one (P115).</summary>
    internal static string? GameDataKindOf(JsonNode? configJson, ContentValue v) => KindOfConfigType(ConfigTypeIn(configJson), v.Name is not null);

    /// <summary>The probe of an impactConfig row's sample of one config kind: a Sint32 whole round trip (one more), its fractional
    /// refusal (a half more: the binder must refuse it, never round it), an enum config another of the row's Kiln names. Null when
    /// there is none (no guess).</summary>
    internal static JsonNode? ConfigKindProbe(string mode, JsonNode? read, JsonObject row) => mode switch
    {
        // a whole-number kind (Sint32, Uint32, their scaled kinds: dev.32 J1c), its refusal and an unsigned kind's negative (TM2)
        _ when IsWholeKind(KindOfMode(mode)) => ConfigModeProbe(mode, read),
        "enum" => (row["values"] as JsonObject)?.Select(p => p.Key).FirstOrDefault(k => k != (string?)read) is { } other ? JsonValue.Create(other) : null,
        _ => null,
    };

    /// <summary>Configs by kind over the id table (as <see cref="CountKinds"/> for kiln.content): one per non-null event leaf,
    /// not one per ability. An entry Content.Buffs / Sequences does not list is "notInWorld" (named by its parent id), a value
    /// whose kind cannot be read "unknown".</summary>
    private JsonObject CountGameDataKinds(string registry, string field, JsonObject row, JsonObject rows, List<string> paths, List<(GameDataEntry E, string Id)> entries, JsonObject table)
    {
        var counts = new SortedDictionary<string, int>(StringComparer.Ordinal) { ["sint32"] = 0, ["float"] = 0, ["time"] = 0, ["enum"] = 0, ["unknown"] = 0, ["notInWorld"] = 0 };
        var outside = new JsonArray();
        var byId = new Dictionary<string, GameDataEntry>(StringComparer.Ordinal);
        foreach (var (e, id) in entries) byId[id] = e;
        foreach (var id in table.Select(p => (string?)p.Value).OfType<string>().Distinct(StringComparer.Ordinal))
        {
            var text = Read(registry, id, GameDataRoot(field));
            var read = text is null ? null : JsonNode.Parse(text);
            var places = GameDataPlaces(registry, field, rows, paths, read);
            var inWorld = byId.TryGetValue(id, out var e);
            var entryCounts = GameDataKindCounts(read, field, inWorld,
                i => places is not null ? GameDataConfigOf(registry, e, row, places[i].Paths)?.Kind : null);
            foreach (var (kind, count) in entryCounts) counts[kind] = counts.GetValueOrDefault(kind) + count;
            if (entryCounts.ContainsKey("notInWorld")) outside.Add(id);
        }
        _notInWorld[$"{registry}.{field}"] = outside;
        Log.Info($"registry-proof-test: {registry}.{field}: config kinds over {table.Count} entries: " + string.Join(", ", counts.Select(p => $"{p.Key} {p.Value}")));
        var o = new JsonObject();
        foreach (var (k, v) in counts) o[k] = v;
        return o;
    }

    private JsonObject? SampleGameDataRow(string registry, string field, JsonObject row, JsonObject rows, List<string> paths, List<(GameDataEntry E, string Id)> entries,
                                          string mode = "")
    {
        var q = $"{registry}.{field}";
        var conv = (string?)row["conv"] ?? "";
        var backend = (string?)row["backend"] ?? "";
        var why = new SortedDictionary<string, int>(StringComparer.Ordinal);
        void Skip(string reason) => why[reason] = why.GetValueOrDefault(reason) + 1;
        // an impactConfig row's raw value is its config's on that entry, for each of its paths (kilnctl compares the first)
        // a structured value (impacts.kind: the component the template holds) is no member: its raw view is the entry's resource
        JsonArray RawOf(GameDataEntry e, List<string> rawPaths) => conv == "impactConfig"
            ? new(rawPaths.Select(_ => GameDataConfigOf(registry, e, row, rawPaths)?.Raw?.DeepClone()).ToArray())
            : !Compared.Contains(conv) && conv != "eventTime"
                ? new(rawPaths.Select(_ => (JsonNode?)JsonValue.Create("resource:" + BytesSha(GameDataResourceOf(registry, e)))).ToArray())
                : new(rawPaths.Select(p => FlagsRaw(conv, GameDataRaw(registry, e, p))).ToArray());
        var kindOf = KindOfMode(mode);
        var tries = 0;
        // attr-gear R4: a reference leaf's probe takes another id of its table (RefIds: skills for a release's skill references)
        var refIds = conv == "ref" ? RefIds(_ids, field[(field.LastIndexOf('.') + 1)..]) : Array.Empty<string>();
        var candidates = backend != "live" && conv == "bool" ? entries.OrderByDescending(x => Read(registry, x.Id, field) == "true").ToList() : entries;
        // An event's own cost is rare and may occur beyond the first 600 abilities; search every entry and element for it.
        foreach (var (e, id) in candidates.Take(field.Contains("[].", StringComparison.Ordinal) ? int.MaxValue : 600))
        {
            var readText = Read(registry, id, GameDataRoot(field), out var rc);
            if (readText is null) { Skip($"read rc={rc}"); continue; }
            var snapshot = JsonNode.Parse(readText);
            var places = GameDataPlaces(registry, field, rows, paths, snapshot);
            if (places is null) { Skip("list or parent mapping unreadable"); continue; }
            foreach (var place in places)
            {
                // a reference's null is none, a value of its own (most releases need no skill): probed like any other
                var read = place.Read;
                if (read is null && conv != "ref") { Skip("null or empty"); continue; }
                if (mode.Length > 0 && GameDataConfigOf(registry, e, row, place.Paths)?.Kind != kindOf) continue;
                var s = new JsonObject { ["field"] = q, ["entry"] = id, ["element"] = place.Element, ["read"] = read?.DeepClone() };
                var key = GameDataResourceOf(registry, e);
                s["rawBefore"] = RawOf(e, place.Paths);
                if (s["rawBefore"] is JsonArray rb && rb.Any(x => x is null)) { Skip("raw member unreadable"); continue; }
                s["bytesBefore"] = BytesSha(key);
                if (backend != "live") return s;  // read-only: read only
                var probe = conv == "ref" ? GameDataRefProbe(read, refIds)
                    : GameDataProbe(field, row, read!, s["rawBefore"] as JsonArray, mode, snapshot as JsonArray, place.Element);
                if (probe is null || JsonNode.DeepEquals(probe, read)) { Skip("no probe"); continue; }
                if (mode.Length > 0) s["configKind"] = kindOf;
                var (ok, refusal, exact) = Change(GameDataProbeEdits(registry, id, place.Place, read, probe), out var handle);
                s["probe"] = probe.DeepClone();
                if (IsRefusalMode(mode))
                {
                    var negative = mode.EndsWith("-negative", StringComparison.Ordinal);
                    var negativeCode = negative && !ok ? NegativeRefusalCode(refusal) : "";
                    s["expectRefused"] = true;
                    s["refused"] = !ok && (negative ? negativeCode.Length > 0 : exact);
                    s["refusalCode"] = negative ? negativeCode : exact ? "not_exact" : "";
                    s["refusalReason"] = refusal;
                    s["readBack"] = JsonNode.Parse(Read(registry, id, place.Place) ?? "null");
                    s["rawAfter"] = RawOf(e, place.Paths);
                    if (ok) s["reverted"] = Finish(handle, true).Outcome == Reverted;
                    s["bytesAfter"] = BytesSha(key);
                    return s;  // accepting a fraction on a whole-number config is changed, never a pass
                }
                if (!ok && IsDisagreement(refusal))
                {
                    s["error"] = "the live back-end refused the probe: " + refusal;
                    return s;
                }
                if (!ok)
                {
                    Skip("probe refused: " + refusal);
                    if (++tries >= 20) goto done;
                    continue;
                }
                var back = Read(registry, id, place.Place);
                s["readBack"] = back is null ? null : JsonNode.Parse(back);
                s["rawAfter"] = RawOf(e, place.Paths);
                var revert = Finish(handle, true);
                s["reverted"] = revert.Outcome == Reverted;
                s["bytesAfter"] = BytesSha(key);
                return s;
            }
        }
    done:
        Log.Info($"registry-proof-test: no sample of {q} ({entries.Count} entries): " + (why.Count == 0 ? "no entry" : string.Join(", ", why.Select(p => $"{p.Key} x{p.Value}"))));
        return null;
    }
}
