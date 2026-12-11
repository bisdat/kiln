// SPDX-License-Identifier: MIT
// The effects each player switched on or off in creative mode (/creative effect <name> on|off, /creative flight, the
// creative menu's switches), kept across sessions and restarts (since 0.2.0-dev.32.37). Creative mode applies them every
// time it is turned on for that player again. Kept by the player's stable identity (their character, else their Steam
// id: the same key as NoClip's return book) in <configDir>/rules/creative-choices.json, beside the server's creative
// preset. Only what the player chose is kept: an effect they never touched follows the preset.
//
// With Creative Mode (the Flame mod "creative") in the same game the player decides which mod does what: an effect they
// switch off in Kiln is left to Creative Mode, and the choice is kept like any other. The one default Kiln picks for them
// is character flight (and NoClip, the same flight): both mods would fly the character, so Kiln's flight starts off while
// Creative Mode runs unless the player turned it on themselves (Creative.FlameDefaults).
using System.Text.Json;

namespace Kiln;

/// <summary>One player's kept choices.</summary>
internal sealed class CreativeChoice
{
    /// <summary>The name the player had when they last chose (for the file's reader).</summary>
    public string Name { get; set; } = "";

    /// <summary>Effect name (<see cref="CreativeEffects"/>) to on or off.</summary>
    public Dictionary<string, bool> Effects { get; set; } = new(StringComparer.OrdinalIgnoreCase);

    /// <summary>The character flight mode last picked (/creative flight, the menu's chips); null: the preset's.</summary>
    public CharacterFlightMode? Flight { get; set; }

    /// <summary>When the player last chose (UTC).</summary>
    public DateTime At { get; set; }
}

/// <summary>The file: player key to choices.</summary>
internal sealed class CreativeChoiceBook
{
    public Dictionary<string, CreativeChoice> Players { get; set; } = new(StringComparer.Ordinal);
}

/// <summary>The book's rules (pure but for the file; unit-tested with a file the test owns). Tick thread.</summary>
internal sealed class CreativeChoices(Func<string> path)
{
    /// <summary>The file's name in the rules folder.</summary>
    public const string FileName = "creative-choices.json";

    /// <summary>At most this many players are kept (the oldest choices go first).</summary>
    public const int MaxPlayers = 4096;

    private static readonly JsonSerializerOptions Json = new(JsonSerializerDefaults.Web)
    {
        WriteIndented = true,
        Converters = { new System.Text.Json.Serialization.JsonStringEnumConverter() },
    };

    private CreativeChoiceBook? _book;
    private string? _loadedFrom;

    /// <summary>Why the file could not be read or written last (null: fine).</summary>
    public string? Problem { get; private set; }

    /// <summary>The player's kept choices, or null.</summary>
    public CreativeChoice? Get(string? key) => key is not null && Book().Players.TryGetValue(key, out var c) ? c : null;

    /// <summary>The player chose <paramref name="effect"/> on or off (and, for character flight on, <paramref name="flight"/>).
    /// Written at once. False when there is no key (the player cannot be told apart from the next one) or the file failed
    /// (<see cref="Problem"/>; the choice still holds for the session).</summary>
    public bool Put(string? key, string name, string effect, bool on, CharacterFlightMode? flight = null, DateTime? now = null)
    {
        if (key is null) return false;
        var book = Book();
        if (!book.Players.TryGetValue(key, out var c)) book.Players[key] = c = new CreativeChoice();
        c.Name = name;
        c.Effects[effect] = on;
        if (effect.Equals("character-flight", StringComparison.OrdinalIgnoreCase)) c.Flight = on ? flight ?? c.Flight : null;
        c.At = now ?? DateTime.UtcNow;
        if (book.Players.Count > MaxPlayers)
            foreach (var old in book.Players.OrderBy(kv => kv.Value.At).Take(book.Players.Count - MaxPlayers).Select(kv => kv.Key).ToList())
                book.Players.Remove(old);
        return Save(book);
    }

    private CreativeChoiceBook Book()
    {
        var file = path();
        if (_book is not null && _loadedFrom == file) return _book;
        _loadedFrom = file;
        try
        {
            _book = File.Exists(file) ? JsonSerializer.Deserialize<CreativeChoiceBook>(File.ReadAllText(file), Json) ?? new() : new();
            _book.Players = new Dictionary<string, CreativeChoice>(_book.Players.Where(kv => kv.Value is not null), StringComparer.Ordinal);
            foreach (var c in _book.Players.Values)
                c.Effects = new Dictionary<string, bool>(c.Effects ?? new(), StringComparer.OrdinalIgnoreCase);
            Problem = null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException or NotSupportedException)
        {
            Problem = $"{file}: {e.Message}";
            _book = new();
        }
        return _book;
    }

    private bool Save(CreativeChoiceBook book)
    {
        var file = path();
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(file)!);
            var tmp = file + ".tmp";
            File.WriteAllText(tmp, JsonSerializer.Serialize(book, Json));
            File.Move(tmp, file, overwrite: true);
            Problem = null;
            return true;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or NotSupportedException)
        {
            Problem = $"{file}: {e.Message}";
            return false;
        }
    }
}
