// SPDX-License-Identifier: MIT
// Server-locked mod settings (Pawz, owner go 2026-12-10): a server owner locks every mod setting, then unlocks specific
// ones, per mod, per config and per entry, in Kiln's own config "locked-settings" (kiln/config/locked-settings.json).
// The values of locked entries reach every joined Kiln client (Kiln.Network's config sync, message LOCKS) and run there
// while connected, read-only, in configs of every kind: [Synced] or not, client configs too. The author's [Synced] and
// [Personal] are the defaults and hints; the server's rules win. This file: the rules, the decision for one entry, the
// configs a server can send (registered ones and, for configs only clients register, their schema snapshots), the
// values to send and the admin's view. Usage: docs/kiln/server-locked-settings.md.
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Kiln;

/// <summary><c>kiln/config/locked-settings.json</c>: which mod settings a server sends to its Kiln players and locks
/// while they are connected (docs/kiln/server-locked-settings.md). Kiln's own config, read by the server.</summary>
internal sealed class LockedSettings
{
    [Comment("Lock every mod setting: joined Kiln players use this server's values while connected (their own come back\n" +
             "when they leave), in every config of every mod, client configs too. \"unlock\" makes exceptions. Kiln's own\n" +
             "settings (menus, window looks) only when \"lock\" names them; sync and this file never.")]
    public bool LockAll { get; set; }

    [Comment("Locked even without lockAll. Each item is \"mod:<mod id>\" (all of a mod's configs), \"<config id>\" (one\n" +
             "file, e.g. \"kiln-auto-loot-client\"), or \"<config id>:<entry or section>\" (e.g. \"my-mod:pvp\"). The most\n" +
             "specific item wins; an item in both lists is unlocked.")]
    public List<string> Lock { get; set; } = [];

    [Comment("Not locked, whatever lockAll, \"lock\" or the mod's own [Synced] say. Same items as \"lock\".")]
    public List<string> Unlock { get; set; } = [];
}

/// <summary>Why an entry is locked or not (<see cref="ConfigLocks.Decide"/>).</summary>
internal enum LockBy
{
    /// <summary>No rule: the entry is the player's.</summary>
    None,
    /// <summary>No rule: the author marked it [Synced] (a server or common config).</summary>
    Synced,
    /// <summary><c>lockAll</c>.</summary>
    LockAll,
    /// <summary>A <c>mod:&lt;id&gt;</c> rule.</summary>
    Mod,
    /// <summary>A <c>&lt;config id&gt;</c> rule.</summary>
    Config,
    /// <summary>A <c>&lt;config id&gt;:&lt;path&gt;</c> rule (an entry or a section around it).</summary>
    Entry,
    /// <summary>Kiln's own <c>sync</c> and <c>locked-settings</c>: never sent.</summary>
    Never,
}

/// <summary>The rules of <see cref="LockedSettings"/>, as read.</summary>
internal sealed record LockRules(bool LockAll, IReadOnlyList<string> Lock, IReadOnlyList<string> Unlock)
{
    public static readonly LockRules None = new(false, [], []);

    /// <summary>No rule at all: only the authors' [Synced] entries go out, as before locked settings.</summary>
    public bool IsEmpty => !LockAll && Lock.Count == 0 && Unlock.Count == 0;
}

/// <summary>One config a server can send although nothing registers it there: a client config of a mod (a dedicated
/// server never runs the mod's client part), known from its schema snapshot <c>&lt;configDir&gt;/.schema/&lt;id&gt;.json</c>,
/// with the values of <c>&lt;configDir&gt;/&lt;id&gt;.json</c> where that file holds them, else the snapshot's defaults.</summary>
internal sealed record OfflineConfig(string Id, string ModId, ConfigKind Kind, bool HasFile, IReadOnlyList<OfflineEntry> Entries,
    IReadOnlyList<OfflineSection> Sections, JsonObject? FileValues, string? Error);

internal sealed record OfflineEntry(string Path, string Type, string? Comment, bool Synced, string? Personal, JsonNode? Default);

internal sealed record OfflineSection(string Path, string? Comment, bool Synced, string? Personal);

/// <summary>The values a server sends for one config's locked entries (message LOCKS of <c>kiln:config</c>).</summary>
internal sealed record LockedItem(string Id, string ModId, ConfigKind Kind, string Values, int Entries);

internal static class ConfigLocks
{
    /// <summary>The config id and file name (<c>kiln/config/locked-settings.json</c>).</summary>
    public const string Id = "locked-settings";

    /// <summary>Snapshots larger than this are not read.</summary>
    private const int MaxSnapshotBytes = 1 << 20;
    private const int MaxOffline = 512;

    private static ModConfig<LockedSettings>? _file;

    /// <summary>Never locked: Kiln's sync switches and this file.</summary>
    public static bool IsNever(string configId) =>
        string.Equals(configId, "sync", StringComparison.OrdinalIgnoreCase) || string.Equals(configId, Id, StringComparison.OrdinalIgnoreCase);

    /// <summary>The registered lock file (registered at the first use on the tick thread; null elsewhere before that or when
    /// it cannot be).</summary>
    public static ModConfig<LockedSettings>? File
    {
        get
        {
            if (_file is { } f && ReferenceEquals(Config.Find(Id), f)) return f;
            _file = null;
            if (!Game.IsTickThread) return null;
            var prev = ModContext.CurrentMod;
            ModContext.CurrentMod = null;  // Kiln's own config, not the calling mod's
            try
            {
                _file = Config.Find(Id) as ModConfig<LockedSettings> ?? Config.Register<LockedSettings>(ConfigKind.Common, Id);
            }
            catch (Exception e)
            {
                Backend.Current.Log(0, LogLevel.Warn, $"locked settings: kiln/config/{Id}.json unavailable ({e.Message}); nothing is locked");
                _file = null;
            }
            finally
            {
                ModContext.CurrentMod = prev;
            }
            return _file;
        }
    }

    /// <summary>The rules now (none when the file is not registered).</summary>
    public static LockRules Rules => File?.Value is { } v ? new LockRules(v.LockAll, [.. v.Lock ?? []], [.. v.Unlock ?? []]) : LockRules.None;

    // ------------------------------------------------------------------------------------------- the decision ------

    /// <summary>Whether a server with <paramref name="rules"/> locks one entry. The most specific rule wins: an entry or
    /// section rule (the longest path first), then a config rule, then a mod rule; the same target in both lists is
    /// unlocked. Without a rule: <c>lockAll</c> (mods' configs only, not Kiln's own), then the author's [Synced]
    /// (<paramref name="synced"/>; pass false for a client config, which is never synced by itself).</summary>
    public static (bool Locked, LockBy By) Decide(LockRules rules, string modId, string configId, string path, bool synced)
    {
        if (IsNever(configId)) return (false, LockBy.Never);
        var kiln = string.Equals(modId, "kiln", StringComparison.OrdinalIgnoreCase);
        int bestSpec = 0;
        var bestLock = false;
        foreach (var (list, isLock) in new[] { (rules.Unlock, false), (rules.Lock, true) })
            foreach (var raw in list)
            {
                var spec = Specificity(raw, modId, kiln, configId, path);
                if (spec > bestSpec)
                {
                    bestSpec = spec;
                    bestLock = isLock;
                }
            }
        if (bestSpec > 0) return (bestLock, bestSpec >= 3 ? LockBy.Entry : bestSpec == 2 ? LockBy.Config : LockBy.Mod);
        if (rules.LockAll && !kiln) return (true, LockBy.LockAll);
        return synced ? (true, LockBy.Synced) : (false, LockBy.None);
    }

    /// <summary>0 when <paramref name="raw"/> does not match; 1 a mod rule, 2 a config rule, 3 + the path's segments an
    /// entry or section rule.</summary>
    private static int Specificity(string? raw, string modId, bool kiln, string configId, string path)
    {
        var r = raw?.Trim();
        if (string.IsNullOrEmpty(r)) return 0;
        if (r.StartsWith("mod:", StringComparison.OrdinalIgnoreCase))
            return !kiln && string.Equals(r[4..].Trim(), modId, StringComparison.OrdinalIgnoreCase) ? 1 : 0;
        var colon = r.IndexOf(':');
        if (colon < 0) return string.Equals(r, configId, StringComparison.OrdinalIgnoreCase) ? 2 : 0;
        if (!string.Equals(r[..colon].Trim(), configId, StringComparison.OrdinalIgnoreCase)) return 0;
        var p = r[(colon + 1)..].Trim();
        if (p.Length == 0) return 0;
        var covers = string.Equals(path, p, StringComparison.OrdinalIgnoreCase) ||
                     (path.Length > p.Length && path[p.Length] == '.' && path.StartsWith(p, StringComparison.OrdinalIgnoreCase));
        return covers ? 3 + p.Split('.').Length : 0;
    }

    /// <summary>The name of a <see cref="LockBy"/> in the admin's view.</summary>
    public static string Name(LockBy by) => by switch
    {
        LockBy.LockAll => "lockAll",
        _ => by.ToString().ToLowerInvariant(),
    };

    // -------------------------------------------------------------------------------- what a server sends ------

    /// <summary>The values to send for every config with at least one locked entry: registered configs with their running
    /// values, then the snapshot-only ones (<paramref name="offline"/>) the registry does not have.</summary>
    public static List<LockedItem> Build(LockRules rules, IEnumerable<ConfigFile> registered, IEnumerable<OfflineConfig> offline)
    {
        var items = new List<LockedItem>();
        var ids = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var f in registered)
        {
            ids.Add(f.Id);
            if (IsNever(f.Id)) continue;
            var client = f.Kind == ConfigKind.Client;
            var n = 0;
            string values;
            try
            {
                values = f.ValuesJson((path, synced) =>
                {
                    var locked = Decide(rules, f.ModId, f.Id, path, synced && !client).Locked;
                    if (locked) n++;
                    return locked;
                });
            }
            catch (Exception e)
            {
                Backend.Current.Log(0, LogLevel.Warn, $"locked settings: {f.Id}: values unavailable ({e.Message})");
                continue;
            }
            if (n > 0) items.Add(new LockedItem(f.Id, f.ModId, f.Kind, values, n));
        }
        foreach (var o in offline)
        {
            if (!ids.Add(o.Id) || IsNever(o.Id) || o.Error is not null || !ModOnServer(o.ModId)) continue;
            var root = new JsonObject();
            var n = 0;
            foreach (var e in o.Entries)
            {
                if (!Decide(rules, o.ModId, o.Id, e.Path, e.Synced && o.Kind != ConfigKind.Client).Locked) continue;
                var value = Find(o.FileValues, e.Path) ?? e.Default;
                if (value is null) continue;
                Put(root, e.Path, value.DeepClone());
                n++;
            }
            if (n > 0) items.Add(new LockedItem(o.Id, o.ModId, o.Kind, root.ToJsonString(), n));
        }
        return items;
    }

    /// <summary>A snapshot-only config counts while its mod is in the server's mods (loaded or skipped as a client mod): a
    /// snapshot left behind by a removed mod is not sent. Without Kiln's mod list (tests) every mod counts.</summary>
    internal static bool ModOnServer(string modId)
    {
        var all = Mods.All;
        return all.Count == 0 || all.Any(m => string.Equals(m.Id, modId, StringComparison.OrdinalIgnoreCase));
    }

    private static JsonNode? Find(JsonObject? root, string path)
    {
        JsonNode? cur = root;
        foreach (var part in path.Split('.'))
        {
            if (cur is not JsonObject o) return null;
            JsonNode? next = null;
            if (!o.TryGetPropertyValue(part, out next))
                foreach (var kv in o)
                    if (string.Equals(kv.Key, part, StringComparison.OrdinalIgnoreCase))
                    {
                        next = kv.Value;
                        break;
                    }
            cur = next;
        }
        return cur;
    }

    private static void Put(JsonObject root, string path, JsonNode value)
    {
        var parts = path.Split('.');
        var o = root;
        foreach (var part in parts[..^1])
        {
            if (o[part] is not JsonObject child) o[part] = child = new JsonObject();
            o = child;
        }
        o[parts[^1]] = value;
    }

    // ------------------------------------------------------------------------ snapshot-only configs (off tick) ------

    /// <summary>Reads every Kiln schema snapshot in <c>&lt;configDir&gt;/.schema/</c> (not EMF's) with its values file.
    /// Plain I/O, any thread; never throws for a bad or missing file (the config gets an <c>Error</c> or is left out).</summary>
    public static List<OfflineConfig> ReadOffline(string configDir)
    {
        var list = new List<OfflineConfig>();
        string[] snaps;
        try
        {
            snaps = Directory.GetFiles(Path.Combine(configDir, ".schema"), "*.json");
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            return list;
        }
        Array.Sort(snaps, StringComparer.Ordinal);
        foreach (var snap in snaps.Take(MaxOffline))
            if (ReadOne(configDir, snap) is { } c) list.Add(c);
        return list;
    }

    private static OfflineConfig? ReadOne(string configDir, string snapPath)
    {
        JsonObject s;
        try
        {
            if (new FileInfo(snapPath).Length > MaxSnapshotBytes) return null;
            if (JsonNode.Parse(System.IO.File.ReadAllText(snapPath)) is not JsonObject o) return null;
            s = o;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException)
        {
            return null;
        }
        var id = Str(s, "id");
        var mod = Str(s, "mod");
        if (Str(s, "source") != "kiln" || id is null || mod is null || Str(s, "file") != id + ".json") return null;
        if (!string.Equals(Path.GetFileNameWithoutExtension(snapPath), id, StringComparison.Ordinal)) return null;
        if (id.Length is 0 or > 64 || !id.All(c => char.IsAsciiLetterLower(c) || char.IsAsciiDigit(c) || c is '_' or '.' or '-')) return null;
        ConfigKind kind;
        switch (Str(s, "kind"))
        {
            case "common": kind = ConfigKind.Common; break;
            case "server": kind = ConfigKind.Server; break;
            case "client": kind = ConfigKind.Client; break;
            default: return null;
        }
        var entries = new List<OfflineEntry>();
        if (s["entries"] is JsonArray ea)
            foreach (var n in ea)
                if (n is JsonObject e && Str(e, "path") is { Length: > 0 } path)
                    entries.Add(new OfflineEntry(path, Str(e, "type") ?? "string", Str(e, "comment"), Bool(e, "synced"), Str(e, "personal"),
                        e["default"]?.DeepClone()));
        var sections = new List<OfflineSection>();
        if (s["sections"] is JsonArray sa)
            foreach (var n in sa)
                if (n is JsonObject e && Str(e, "path") is { Length: > 0 } path)
                    sections.Add(new OfflineSection(path, Str(e, "comment"), Bool(e, "synced"), Str(e, "personal")));
        var valuesPath = Path.Combine(configDir, id + ".json");
        JsonObject? values = null;
        string? error = null;
        var hasFile = System.IO.File.Exists(valuesPath);
        if (hasFile)
        {
            try
            {
                if (new FileInfo(valuesPath).Length > MaxSnapshotBytes) error = $"{id}.json is larger than 1 MiB";
                else if (JsonNode.Parse(System.IO.File.ReadAllText(valuesPath), documentOptions: ConfigSchema.ReadOptions) is JsonObject v) values = v;
                else error = $"{id}.json does not hold one {{ ... }} object";
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException)
            {
                error = $"{id}.json cannot be read: {e.Message}";
            }
        }
        return new OfflineConfig(id, mod, kind, hasFile, entries, sections, values, error);
    }

    private static string? Str(JsonObject o, string key) =>
        o[key] is JsonValue v && v.TryGetValue<string>(out var s) ? s : null;

    private static bool Bool(JsonObject o, string key) =>
        o[key] is JsonValue v && v.TryGetValue<bool>(out var b) && b;

    private static OffTickPoller? _poller;
    private static volatile IReadOnlyList<OfflineConfig> _offline = [];
    private static string _signature = "";
    private static int _offlineVersion;

    /// <summary>The snapshot-only configs as of the last look (off the tick, every 5 s once <see cref="Look"/> started it).</summary>
    public static IReadOnlyList<OfflineConfig> Offline => _offline;

    /// <summary>Raised by a look that found the snapshots or their values changed.</summary>
    public static int OfflineVersion => Volatile.Read(ref _offlineVersion);

    /// <summary>The tick's part: starts the off-tick look at the first call (with <see cref="OffTickPoller.InlineForTests"/>
    /// the look runs here).</summary>
    public static void Look()
    {
        if (_poller is null)
        {
            var dir = KilnPaths.Config;
            _poller = new OffTickPoller("locked settings", 5000, () => LookAt(dir));
            if (!OffTickPoller.InlineForTests) ThreadPool.QueueUserWorkItem(static p => ((OffTickPoller)p!).LookNow(), _poller);
        }
        _poller.TickLook();
    }

    /// <summary>One look at <paramref name="dir"/>: reads the snapshots again only when a file's time or size changed.</summary>
    internal static void LookAt(string dir)
    {
        var sig = new System.Text.StringBuilder();
        try
        {
            var snaps = Directory.GetFiles(Path.Combine(dir, ".schema"), "*.json");
            Array.Sort(snaps, StringComparer.Ordinal);
            foreach (var p in snaps.Take(MaxOffline))
            {
                var fi = new FileInfo(p);
                var vi = new FileInfo(Path.Combine(dir, Path.GetFileName(p)));
                sig.Append(fi.Name).Append('|').Append(fi.LastWriteTimeUtc.Ticks).Append('|').Append(fi.Length)
                    .Append('|').Append(vi.Exists ? vi.LastWriteTimeUtc.Ticks : 0).Append('|').Append(vi.Exists ? vi.Length : -1).Append('\n');
            }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            // no .schema folder: nothing to read
        }
        var s = sig.ToString();
        if (s == _signature) return;
        _offline = ReadOffline(dir);
        _signature = s;
        Interlocked.Increment(ref _offlineVersion);
    }

    /// <summary>Tests and <see cref="Config.Reset"/>: forget the file, the looks and what they found.</summary>
    internal static void Reset()
    {
        _file = null;
        _poller?.Dispose();
        _poller = null;
        _offline = [];
        _signature = "";
        Serving = null;
    }

    // -------------------------------------------------------------------------------------- the admin's view ------

    /// <summary>What the server sends now (Kiln.Network's config sync sets it): the LOCKS state id, the configs in it and the
    /// configs left out for the message size.</summary>
    internal static (uint StateId, int Configs, IReadOnlyList<string> Skipped)? Serving { get; set; }

    /// <summary>Kiln.Admin's <c>config_locks</c>: the rules, every config this server can lock with its entries, hints and
    /// decisions, and what is being sent (docs/kiln/launcher/admin-protocol.md). Tick thread.</summary>
    public static JsonObject View()
    {
        Look();  // the first view starts the look at the snapshots; a later view shows them
        var file = File;
        var rules = Rules;
        var configs = new List<(string Mod, string Id, JsonObject Json)>();
        var ids = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var f in Config.All)
        {
            ids.Add(f.Id);
            if (IsNever(f.Id)) continue;
            var client = f.Kind == ConfigKind.Client;
            var entries = new JsonArray();
            foreach (var e in f.Entries)
            {
                var (locked, by) = Decide(rules, f.ModId, f.Id, e.Path, e.Synced && !client);
                entries.Add(EntryJson(e.Path, e.Type, e.Comment, e.Synced, e.Personal, locked, by));
            }
            var sections = f.Schema()["sections"]?.DeepClone() as JsonArray ?? new JsonArray();
            configs.Add((f.ModId, f.Id, ConfigJson(f.Id, f.ModId, f.Owner?.Info.Name, f.Kind, "running", f.PerWorld, sections, entries, null)));
        }
        foreach (var o in Offline)
        {
            if (!ids.Add(o.Id) || IsNever(o.Id) || !ModOnServer(o.ModId)) continue;
            var entries = new JsonArray();
            foreach (var e in o.Entries)
            {
                var (locked, by) = Decide(rules, o.ModId, o.Id, e.Path, e.Synced && o.Kind != ConfigKind.Client);
                entries.Add(EntryJson(e.Path, e.Type, e.Comment, e.Synced, e.Personal, locked, by));
            }
            var sections = new JsonArray();
            foreach (var sec in o.Sections)
            {
                var so = new JsonObject { ["path"] = sec.Path, ["comment"] = sec.Comment, ["synced"] = sec.Synced };
                if (sec.Personal is not null) so["personal"] = sec.Personal;
                sections.Add(so);
            }
            configs.Add((o.ModId, o.Id, ConfigJson(o.Id, o.ModId, Mods.Get(o.ModId)?.Name, o.Kind, o.HasFile ? "file" : "defaults", false, sections, entries, o.Error)));
        }
        configs.Sort((a, b) =>
        {
            var m = string.Compare(a.Mod, b.Mod, StringComparison.OrdinalIgnoreCase);
            return m != 0 ? m : string.Compare(a.Id, b.Id, StringComparison.OrdinalIgnoreCase);
        });
        JsonNode? serving = Serving is { } sv
            ? new JsonObject
            {
                ["stateId"] = sv.StateId, ["configs"] = sv.Configs,
                ["skipped"] = new JsonArray([.. sv.Skipped.Select(x => (JsonNode)x)]),
            }
            : null;
        return new JsonObject
        {
            ["config"] = Id,
            ["file"] = file?.FilePath ?? "",
            ["error"] = file?.LastError,
            ["lockAll"] = rules.LockAll,
            ["lock"] = new JsonArray([.. rules.Lock.Select(x => (JsonNode)x)]),
            ["unlock"] = new JsonArray([.. rules.Unlock.Select(x => (JsonNode)x)]),
            ["configs"] = new JsonArray([.. configs.Select(c => (JsonNode)c.Json)]),
            ["serving"] = serving,
        };
    }

    private static JsonObject EntryJson(string path, string type, string? comment, bool synced, string? personal, bool locked, LockBy by)
    {
        var o = new JsonObject
        {
            ["path"] = path, ["type"] = type, ["comment"] = comment, ["synced"] = synced, ["personal"] = personal,
            ["locked"] = locked, ["by"] = Name(by),
        };
        return o;
    }

    private static JsonObject ConfigJson(string id, string mod, string? modName, ConfigKind kind, string source, bool perWorld,
        JsonArray sections, JsonArray entries, string? error)
    {
        foreach (var s in sections.OfType<JsonObject>())
            if (!s.ContainsKey("personal")) s["personal"] = null;
        var o = new JsonObject
        {
            ["id"] = id, ["mod"] = mod, ["modName"] = modName, ["kind"] = kind.ToString().ToLowerInvariant(), ["source"] = source,
            ["sections"] = sections, ["entries"] = entries,
        };
        if (perWorld) o["perWorld"] = true;
        if (error is not null) o["error"] = error;
        return o;
    }
}
