// SPDX-License-Identifier: MIT
// Map reveal (game client): how much of the map the fog of war uncovers around the player, through kiln.rules'
// map_reveal (a hook on the fog's per-frame discover call; docs/re/creative-mode-146.md Part 3, section 1).
// Like Creative Mode's (docs/re/creative-mode-146.md section 8): the choice is the player's own setting, kept per world
// and per character in the game client's config folder (creative-map.json, CreativeMapBook; never in a save), and used
// again each time that world and character load, whether creative mode is on or not. The server says which world and
// character this is (CreativePlaceMsg); an older server says nothing, and the choice then lasts for the session.
// Who may use it: the creative menu's rule, checked again with every state the server sends (at each world load too):
// the creative permission (an admin, a hosted world's host) or creative mode on. Without it a kept choice is not used, and
// the player is told why. Before the first reveal ever, a one-time warning (global, as Creative Mode's "don't show
// again"): what is uncovered stays uncovered for the character (the game saves it).
// The same file keeps the glider boost strength the player picked (CreativeBoost; since 0.2.0-dev.32.17), in its own
// "glider" section by world and character; it is left out while nothing is kept (an earlier Kiln drops it on a write).
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Kiln;

/// <summary>Which world and character a game client plays, as its server says (the world's id, the game's CharacterId).
/// An empty part: not known (yet).</summary>
internal readonly record struct CreativePlace(string World, Guid Character)
{
    public const int MaxWorld = 128;

    internal static bool ValidWorld(string? world) => world is { Length: > 0 and <= MaxWorld } && !world.Any(char.IsControl);
    public bool Known => ValidWorld(World) && Character != Guid.Empty;

    public string CharacterKey => Character.ToString("N");
}

/// <summary>Cached client preferences (the map reveal; the glider boost strength). Disk work is serialized on a
/// worker; callers never wait for it. A profile change invalidates the cache immediately. Writes capture their profile and
/// are coalesced per path.</summary>
internal sealed class CreativeMapBook(Func<string?> pathOf)
{
    public const string FileName = "creative-map.json";
    internal Action? BeforeRead;  // tests: observe/block disk work, never the game thread

    private sealed record Snapshot(bool Warned, Dictionary<string, Dictionary<string, string>> Worlds,
        Dictionary<string, Dictionary<string, double>> Glider);
    private static readonly JsonSerializerOptions Indented = new() { WriteIndented = true };
    private readonly object _lock = new();
    private bool _loaded, _ready, _warned, _writeQueued;
    private string? _path;
    private int _generation, _revision, _entries, _gliderEntries;
    private Task _io = Task.CompletedTask;
    private readonly Dictionary<string, Dictionary<string, string>> _worlds = new(StringComparer.Ordinal);
    private readonly Dictionary<string, Dictionary<string, double>> _glider = new(StringComparer.Ordinal);  // world > character > strength
    private readonly Dictionary<string, Snapshot> _writes = new(StringComparer.Ordinal);

    internal Task Pending { get { lock (_lock) { Load(); return _io; } } }  // tests only: drain before inspecting disk
    public bool Ready { get { lock (_lock) { Load(); return _ready; } } }
    public int Revision { get { lock (_lock) { Load(); return _revision; } } }
    public bool Warned { get { lock (_lock) { Load(); return _warned; } } }

    /// <summary>Records the confirmed warning in memory and queues its write; errors writing are logged.</summary>
    public string? MarkWarned()
    {
        lock (_lock)
        {
            Load();
            if (!_ready) return "map preferences are still loading";
            if (_warned) return null;
            _warned = true;
            return Save();
        }
    }

    public int Get(CreativePlace place)
    {
        if (!place.Known) return 0;
        lock (_lock)
        {
            Load();
            return _worlds.TryGetValue(place.World, out var chars) && chars.TryGetValue(place.CharacterKey, out var id)
                ? Math.Max(0, Array.IndexOf(CreativeMap.Ids, id)) : 0;
        }
    }

    /// <summary>Keeps a choice in memory (0 removes it), then queues an atomic write for this profile.</summary>
    public string? Put(CreativePlace place, int choice)
    {
        if (!place.Known || choice < 0 || choice >= CreativeMap.Ids.Length) return "unknown world, character or choice";
        lock (_lock)
        {
            Load();
            if (!_ready) return "map preferences are still loading";
            var key = place.CharacterKey;
            if (choice == 0)
            {
                if (!_worlds.TryGetValue(place.World, out var chars) || !chars.Remove(key)) return null;
                _entries--;
                if (chars.Count == 0) _worlds.Remove(place.World);
            }
            else
            {
                var exists = _worlds.TryGetValue(place.World, out var chars) && chars.ContainsKey(key);
                if (chars is null) _worlds[place.World] = chars = new(StringComparer.Ordinal);
                if (exists && chars[key] == CreativeMap.Ids[choice]) return null;
                chars[key] = CreativeMap.Ids[choice];
                if (!exists) _entries++;
            }
            return Save();
        }
    }

    /// <summary>The glider boost strength kept for this world and character: a whole number 2..50, or 1 (none kept).</summary>
    public double GetBoost(CreativePlace place)
    {
        if (!place.Known) return 1;
        lock (_lock)
        {
            Load();
            return _glider.TryGetValue(place.World, out var chars) && chars.TryGetValue(place.CharacterKey, out var s) ? s : 1;
        }
    }

    /// <summary>Keeps a glider boost strength in memory (1 removes it), then queues an atomic write for this profile.</summary>
    public string? PutBoost(CreativePlace place, double strength)
    {
        if (!place.Known || !double.IsFinite(strength)) return "unknown world, character or strength";
        var s = GlideBoostRule.CleanStrength(strength);
        lock (_lock)
        {
            Load();
            if (!_ready) return "map preferences are still loading";
            var key = place.CharacterKey;
            if (s == 1)
            {
                if (!_glider.TryGetValue(place.World, out var chars) || !chars.Remove(key)) return null;
                _gliderEntries--;
                if (chars.Count == 0) _glider.Remove(place.World);
            }
            else
            {
                var exists = _glider.TryGetValue(place.World, out var chars) && chars.ContainsKey(key);
                if (chars is null) _glider[place.World] = chars = new(StringComparer.Ordinal);
                if (exists && chars[key] == s) return null;
                chars[key] = s;
                if (!exists) _gliderEntries++;
            }
            return Save();
        }
    }

    // Called under _lock. Only resolving the config path and copying bounded cache data happen on the caller.
    private void Load()
    {
        string? path;
        try { path = pathOf(); }
        catch (Exception) { path = null; }
        if (_loaded && path == _path) return;
        _loaded = true;
        _ready = _warned = false;
        _path = path;
        _entries = _gliderEntries = 0;
        _worlds.Clear();
        _glider.Clear();
        var generation = ++_generation;
        _revision++;
        Queue(() =>
        {
            var data = Read(path);
            lock (_lock)
            {
                if (generation != _generation) return;  // the old profile finished loading after a switch
                _warned = data.Warned;
                foreach (var (world, chars) in data.Worlds) _worlds[world] = chars;
                _entries = _worlds.Sum(w => w.Value.Count);
                foreach (var (world, chars) in data.Glider) _glider[world] = chars;
                _gliderEntries = _glider.Sum(w => w.Value.Count);
                _ready = true;
                _revision++;
            }
        });
    }

    private Snapshot Read(string? path)
    {
        try
        {
            BeforeRead?.Invoke();
            if (path is null || !File.Exists(path)) return new(false, new(StringComparer.Ordinal), new(StringComparer.Ordinal));
            using var stream = File.OpenRead(path);
            var root = JsonNode.Parse(stream, documentOptions: new JsonDocumentOptions
            {
                CommentHandling = JsonCommentHandling.Skip,
                AllowTrailingCommas = true,
            }) as JsonObject ?? throw new InvalidDataException("map preferences must be an object");
            var warned = root["warned"] is JsonValue w && w.TryGetValue<bool>(out var b) && b;
            var into = new Dictionary<string, Dictionary<string, string>>(StringComparer.Ordinal);
            if (root["worlds"] is JsonObject worlds)
                foreach (var (world, node) in worlds)
                {
                    if (node is not JsonObject chars || !CreativePlace.ValidWorld(world)) continue;
                    var valid = new Dictionary<string, string>(StringComparer.Ordinal);
                    foreach (var (character, v) in chars)
                        if (Guid.TryParseExact(character, "N", out var guid) && guid != Guid.Empty && v is JsonValue jv &&
                            jv.TryGetValue<string>(out var id) && Array.IndexOf(CreativeMap.Ids, id) > 0)
                        {
                            valid[guid.ToString("N")] = id;
                        }
                    if (valid.Count > 0) into[world] = valid;
                }
            // the glider boost strengths: whole numbers 2..50 (1 is not kept; anything else is dropped)
            var glider = new Dictionary<string, Dictionary<string, double>>(StringComparer.Ordinal);
            if (root["glider"] is JsonObject boosts)
                foreach (var (world, node) in boosts)
                {
                    if (node is not JsonObject chars || !CreativePlace.ValidWorld(world)) continue;
                    var valid = new Dictionary<string, double>(StringComparer.Ordinal);
                    foreach (var (character, v) in chars)
                        if (Guid.TryParseExact(character, "N", out var guid) && guid != Guid.Empty && v is JsonValue jv &&
                            jv.TryGetValue<double>(out var strength) && double.IsFinite(strength) && strength > 1 &&
                            strength <= GlideBoostRule.StrengthLimit && GlideBoostRule.CleanStrength(strength) == strength)
                        {
                            valid[guid.ToString("N")] = strength;
                        }
                    if (valid.Count > 0) glider[world] = valid;
                }
            return new(warned, into, glider);
        }
        catch (Exception e)
        {
            CreativeMap.Log(LogLevel.Warn, $"{path}: {e.Message} (map reveal starts from nothing kept)");
            return new(false, new(StringComparer.Ordinal), new(StringComparer.Ordinal));  // no partial choices or warning from a corrupt file
        }
    }

    private void Queue(Action action) => _io = _io.ContinueWith(_ => action(), CancellationToken.None,
        TaskContinuationOptions.None, TaskScheduler.Default);

    private string? Save()
    {
        if (_path is not { } file) return "no config folder";
        _writes[file] = new(_warned, _worlds.ToDictionary(w => w.Key,
            w => new Dictionary<string, string>(w.Value, StringComparer.Ordinal), StringComparer.Ordinal),
            _glider.ToDictionary(w => w.Key, w => new Dictionary<string, double>(w.Value, StringComparer.Ordinal), StringComparer.Ordinal));
        if (_writeQueued) return null;
        _writeQueued = true;
        Queue(() =>
        {
            while (true)
            {
                KeyValuePair<string, Snapshot> next;
                lock (_lock)
                {
                    if (_writes.Count == 0) { _writeQueued = false; return; }
                    next = _writes.First();
                    _writes.Remove(next.Key);
                }
                Write(next.Key, next.Value);
            }
        });
        return null;
    }

    private static void Write(string file, Snapshot data)
    {
        var tmp = file + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            var worlds = new JsonObject();
            foreach (var (world, chars) in data.Worlds.OrderBy(w => w.Key, StringComparer.Ordinal))
            {
                var o = new JsonObject();
                foreach (var (c, id) in chars.OrderBy(c => c.Key, StringComparer.Ordinal)) o[c] = id;
                worlds[world] = o;
            }
            var root = new JsonObject { ["warned"] = data.Warned, ["worlds"] = worlds };
            if (data.Glider.Count > 0)
            {
                var glider = new JsonObject();
                foreach (var (world, chars) in data.Glider.OrderBy(w => w.Key, StringComparer.Ordinal))
                {
                    var o = new JsonObject();
                    foreach (var (c, strength) in chars.OrderBy(c => c.Key, StringComparer.Ordinal)) o[c] = strength;
                    glider[world] = o;
                }
                root["glider"] = glider;
            }
            var bytes = System.Text.Encoding.UTF8.GetBytes(root.ToJsonString(Indented) + "\n");
            Directory.CreateDirectory(Path.GetDirectoryName(file)!);
            using (var stream = new FileStream(tmp, FileMode.CreateNew, FileAccess.Write, FileShare.None))
            {
                stream.Write(bytes);
                stream.Flush(flushToDisk: true);
            }
            File.Move(tmp, file, overwrite: true);
        }
        catch (Exception e)
        {
            CreativeMap.Log(LogLevel.Warn, $"{file}: {e.Message} (map reveal not kept)");
        }
        finally
        {
            try { File.Delete(tmp); }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        }
    }
}

internal static unsafe class CreativeMap
{
    public static readonly (string Name, uint Mode, float Radius)[] Choices =
    [
        ("The game's", RulesNative.MapDefault, 0f), ("200 m", RulesNative.MapRadius, 200f), ("400 m", RulesNative.MapRadius, 400f),
        ("Whole map", RulesNative.MapWhole, 0f),
    ];
    public static readonly string[] Names = Choices.Select(c => c.Name).ToArray();

    /// <summary>The choices as creative-map.json keeps them (stable words, not indexes).</summary>
    public static readonly string[] Ids = ["game", "r200", "r400", "whole"];

    /// <summary>Why a kept choice is not in use.</summary>
    internal enum HeldReason
    {
        None,
        /// <summary>No creative permission in this world (and creative mode off).</summary>
        Permission,
        /// <summary>This game build has no map reveal hook.</summary>
        Unavailable,
        /// <summary>The one-time warning was not confirmed (creative-map.json edited by hand).</summary>
        Warning,
    }

    private static readonly object Lock = new();
    private static int _choice;            // in effect (an index into Choices)
    private static int _want;              // the player's setting for this world and character (or this session)
    private static CreativePlace? _place;  // where the server says this game is (null: not known)
    private static bool? _allowed;         // the creative menu's rule from the last state (null: no state: not in a world)
    private static HeldReason _held;
    private static int _bookRevision = -1, _context;
    internal static int Context { get { lock (Lock) return _context; } }
    internal static bool Ready => Book.Ready;
    private static (int Kept, int Applied) _reported;
    private static string? _toldFor;       // the place whose "not used" note was shown

    // seams (tests): the book, the hook, the player's note
    internal static CreativeMapBook Book = new(() => Path.Combine(KilnPaths.Config, CreativeMapBook.FileName));
    internal static Func<bool>? HookProbe;
    internal static Func<uint, float, int>? HookCall;
    internal static Action<string>? NoteSink;
    internal static Action<int, int>? ReportSink;

    /// <summary>The choice in effect (an index into <see cref="Choices"/>).</summary>
    public static int Choice => Volatile.Read(ref _choice);

    /// <summary>The player's choice for this world and character (in effect or not).</summary>
    public static int Kept
    {
        get
        {
            lock (Lock) return _want;
        }
    }

    /// <summary>Whether the choice is kept for this world and character (false: for this session only, the server did not
    /// say where this game is).</summary>
    public static bool KeptHere
    {
        get
        {
            lock (Lock) return _place is not null;
        }
    }

    /// <summary>Why <see cref="Kept"/> is not in effect (<see cref="HeldReason.None"/>: it is, or nothing is kept).</summary>
    public static HeldReason Held
    {
        get
        {
            lock (Lock) return _held;
        }
    }

    /// <summary>The player may use map reveal here (the last state said so).</summary>
    public static bool Allowed
    {
        get
        {
            lock (Lock) return _allowed == true;
        }
    }

    /// <summary>This game client has the hook (kiln.rules from 0.2.0-dev.16 on, a known build).</summary>
    public static bool Available
    {
        get
        {
            if (HookProbe is { } p) return p();
            try
            {
                return RulesNative.HasCreative && (RulesNative.Hooks & RulesNative.HookMap) != 0;
            }
            catch (Exception)
            {
                return false;
            }
        }
    }

    /// <summary>True when picking <paramref name="choice"/> must first show the one-time warning.</summary>
    public static bool NeedsWarning(int choice) => choice > 0 && choice < Choices.Length && !Book.Warned;

    /// <summary>The player confirmed the warning (once for every world and character).</summary>
    public static void ConfirmWarning()
    {
        Book.MarkWarned();  // confirmation alone must not apply a different saved choice
    }

    /// <summary>The player picks a reveal; null on success, else why not.</summary>
    public static string? Set(int choice, int? context = null, bool confirm = false)
    {
        if (choice < 0 || choice >= Choices.Length) return "unknown choice";
        // since 0.2.0-dev.32.37 also while Creative Mode (Flame) runs: two reveals only uncover more; the player's choice
        if (!Available) return "this game build has no map reveal hook";
        string? saveError;
        lock (Lock)
        {
            RefreshBook();
            if (!Book.Ready || context is { } c && c != _context) return KilnText.T("creative.asking");
            if (_allowed != true) return KilnText.T("creative.map.needs_permission");
            if (confirm) Book.MarkWarned();
            if (NeedsWarning(choice)) return KilnText.T("creative.map.warning");
            _want = choice;
            saveError = _place is { } p ? Book.Put(p, choice) : null;
        }
        return Sync() ?? saveError;
    }

    /// <summary>The server said where this game is (the world, the character).</summary>
    public static void OnPlace(CreativePlace place)
    {
        if (!place.Known) return;
        lock (Lock)
        {
            if (_place == place) return;
            var session = _place is null ? _want : 0;
            // Place travels before State. Never apply the new identity using the old identity's access.
            if (_place is not null) _allowed = null;
            _place = place;
            _context++;
            _toldFor = null;
            var kept = Book.Get(place);
            // a pick made before the server said where this is (it comes with the first state) is kept for here
            if (kept == 0 && session != 0) Book.Put(place, kept = session);
            _want = kept;
        }
        Sync();
    }

    /// <summary>A state from the server: <paramref name="allowed"/> is the creative menu's rule (the creative permission,
    /// or creative mode on). Checked again with every state, so a world load where the player lost it uses nothing.</summary>
    public static void OnAccess(bool allowed)
    {
        lock (Lock) _allowed = allowed;
        Sync();
    }

    /// <summary>Back to the game's range for now (the world left): what is kept stays kept for the next load.</summary>
    public static void Reset()
    {
        lock (Lock)
        {
            _place = null;
            _allowed = null;
            _want = 0;
            _held = HeldReason.None;
            _toldFor = null;
            _reported = (0, 0);
            _bookRevision = -1;
            _context++;
            if (Interlocked.Exchange(ref _choice, 0) == 0) return;
            try
            {
                if (Available) Call(RulesNative.MapDefault, 0);
            }
            catch (Exception)
            {
                // the world closed under it
            }
        }
    }

    // The worker only updates the book. Apply it here on the game's thread, never from an I/O completion.
    internal static void Tick()
    {
        lock (Lock)
            if (_allowed is null && _place is null) return;  // no client world (including a dedicated server)
        Sync();
    }

    private static void RefreshBook()
    {
        var revision = Book.Revision;
        if (_bookRevision == revision) return;
        _bookRevision = revision;
        _want = _place is { } p && Book.Ready ? Book.Get(p) : 0;
        _toldFor = null;
        _context++;  // pending warning clicks belong to a specific profile and identity
    }

    // Puts what should be in effect into effect; null, or why the hook refused.
    private static string? Sync()
    {
        string? error = null, note = null;
        (int Kept, int Applied)? report = null;
        lock (Lock)
        {
            RefreshBook();
            var available = Available;
            var held = _want == 0 ? HeldReason.None
                : _allowed is null ? HeldReason.None  // not in a world: nothing to say yet
                : _allowed != true ? HeldReason.Permission
                : !available ? HeldReason.Unavailable
                : !Book.Warned ? HeldReason.Warning
                : HeldReason.None;
            var desired = _allowed == true && held == HeldReason.None ? _want : 0;
            if (desired != _choice && (available || desired != 0))
            {
                var c = Choices[desired];
                var r = available ? Call(c.Mode, c.Radius) : 0;
                if (r != 0) error = $"kiln.rules refused ({r})";
                else
                {
                    Volatile.Write(ref _choice, desired);
                    Log(LogLevel.Info, $"creative map reveal: {c.Name}" + (_place is { } pl ? $" (kept for world {pl.World}, character {pl.CharacterKey})" : ""));
                }
            }
            _held = held;
            if (held == HeldReason.Permission && _place is { } p && _toldFor != p.World + "/" + p.CharacterKey)
            {
                _toldFor = p.World + "/" + p.CharacterKey;
                note = KilnText.T("creative.map.held_permission", ("choice", ChoiceName(_want)));
                Log(LogLevel.Info, $"creative map reveal: {Choices[_want].Name} kept for world {p.World}, character {p.CharacterKey}, " +
                                   "not used: no creative permission there");
            }
            if (_allowed is not null && (_want, _choice) != _reported)
            {
                _reported = (_want, _choice);
                report = _reported;
            }
        }
        if (note is not null) Note(note);
        if (report is { } rep) Report(rep.Kept, rep.Applied);
        return error;
    }

    internal static string ChoiceName(int choice)
    {
        var keys = new[] { "creative.map.game", "creative.map.r200", "creative.map.r400", "creative.map.whole" };
        return choice >= 0 && choice < keys.Length ? KilnText.T(keys[choice]) : "?";
    }

    private static int Call(uint mode, float radius) => HookCall is { } h ? h(mode, radius) : RulesNative.C->MapReveal(mode, radius);

    private static void Note(string text)
    {
        if (NoteSink is { } s)
        {
            s(text);
            return;
        }
        try
        {
            Hud.Toast(text, ToastKind.Warning, 8);
        }
        catch (Exception)
        {
            // no UI: the log line says it
        }
    }

    // Tells the server (for /creative status): what is kept, what is in effect. An older server drops the request.
    private static void Report(int kept, int applied)
    {
        if (ReportSink is { } s)
        {
            s(kept, applied);
            return;
        }
        try
        {
            CreativeNet.Ask(new CreativeRequest(CreativeAsk.Map, Item: (uint)kept, Count: applied));
        }
        catch (Exception)
        {
            // no channel
        }
    }

    internal static void Log(LogLevel level, string text)
    {
        try
        {
            RulesRuntime.Log(level, text);
        }
        catch (Exception)
        {
            // no host (unit tests)
        }
    }
}
