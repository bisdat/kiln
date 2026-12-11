// SPDX-License-Identifier: MIT
// The glider boost strength (since 0.2.0-dev.32.17): how much Creative's Glider boost speeds the glider up, x1 (the boost
// as before) to x50, picked with a slider on the creative menu's Glider boost panel.
//  - Server (Creative): the strength rides on Creative's own rule set (GlideBoostRule.Strength), held to the creative
//    preset's glideBoost.maxStrength (50 by default); RulesLimits.Hold multiplies the boost by it, and also holds it to an
//    explicit rules.json maxGlideSpeed (RulesLimits.GlideStrengthCap: the lower of the two is the server's cap), so the
//    native glide step on the server and the player's prediction (kiln:rules carries the multiplied values and the
//    GLIDE_STRENGTH flag) fly the same.
//  - Client (CreativeBoost): like the map reveal, the pick is the player's own setting, kept per world and character in
//    the game client's config folder (creative-map.json's "glider" section; never in a save) and sent to the server
//    whenever the server's strength differs from it (a join, creative mode turned on, a world load). An older server
//    (no strength in its glider boost state) shows no slider and is never asked.
using System.Globalization;

namespace Kiln;

public static partial class Creative
{
    // The strength each player picked (CreativeAsk.Boost): whole numbers 2..50, none = 1. For the session: the player's
    // game keeps the pick and sends it again after a join.
    private static readonly Dictionary<EntityId, double> BoostWanted = new();

    // The strength Creative's rule set carries for the player: what they picked, held to the preset's maxStrength (1 when
    // the preset leaves the boost out). RulesLimits.Hold holds it further to rules.json, which can change at any time.
    private static double BoostApplied(EntityId player, PlayerRules restore) =>
        Math.Min(BoostWanted.GetValueOrDefault(player, 1), restore.GlideBoost?.StrengthCap ?? 1);

    // The server's cap on Creative's boost strength: the preset's maxStrength, and never past what rules.json limits
    // (no boost allowed: 1; an explicit maxGlideSpeed: the strength that keeps Creative's boost within it).
    private static double BoostCap(PlayerRules restore) =>
        Math.Min(restore.GlideBoost?.StrengthCap ?? 1, RulesRuntime.Limits.GlideStrengthCap(restore.GlideBoost));

    // The strength Creative's boost flies at for the player: the pick, held to the server's cap.
    private static double BoostInUse(EntityId player, PlayerRules restore) =>
        Math.Min(BoostWanted.GetValueOrDefault(player, 1), BoostCap(restore));

    private static PlayerRules WithBoostStrength(PlayerRules rules, double strength) =>
        rules.GlideBoost is { } g && g.Strength != strength ? rules with { GlideBoost = g with { Strength = strength } } : rules;

    /// <summary>Sets how strongly Creative's glider boost pushes for <paramref name="player"/>: x1 (the boost as the preset
    /// gives it) to x50, held to the server's cap (the creative preset's <c>glideBoost.maxStrength</c>, and an explicit
    /// <c>maxGlideSpeed</c> in rules.json). Refused unless they are in creative mode. Kept for the session (also while the
    /// boost is switched off); the player's game asks for it again after a join.</summary>
    [TickThreadOnly]
    internal static CreativeResult SetBoostStrength(EntityId player, double strength)
    {
        Game.AssertTickThread();
        if (!double.IsFinite(strength) || strength < 1 || strength > GlideBoostRule.StrengthLimit)
            return new(false, IsOn(player), $"The glider boost strength is 1 to {GlideBoostRule.StrengthLimit:0}.");
        if (!Sets.TryGetValue(player, out var set) || !set.Active)
            return new(false, false, "Creative mode must be on before changing the glider boost strength.");
        var wanted = GlideBoostRule.CleanStrength(strength);
        var before = BoostWanted.GetValueOrDefault(player, 1);
        if (wanted == 1) BoostWanted.Remove(player);
        else BoostWanted[player] = wanted;
        var restore = Defaults.GetValueOrDefault(player) ?? set.Rules;
        var applied = BoostApplied(player, restore);
        Defaults[player] = WithBoostStrength(restore, applied);
        var next = WithBoostStrength(set.Rules, applied);
        if (next != set.Rules) Update(set, next);
        var used = BoostInUse(player, restore);
        if (wanted != before)  // a resync of the same pick is not news
            RulesRuntime.Log(LogLevel.Info, $"creative: glider boost strength for {NameOf(player)}: x{used:0}" +
                                            (used < wanted ? $" (picked x{wanted:0}; the server's cap holds it)" : ""));
        if (restore.GlideBoost is null) return new(true, true, "Kept; the creative preset leaves the glider boost out on this server.");
        return new(true, true, used < wanted
            ? $"Glider boost strength x{used:0}: this server allows up to x{used:0}."
            : $"Glider boost strength x{used:0}.");
    }

    // /creative status: the players in creative mode whose boost strength is over x1, with what they picked
    private static List<(string Name, double Picked, double Applied)> BoostRows()
    {
        var rows = new List<(string, double, double)>();
        foreach (var (player, picked) in BoostWanted.OrderBy(kv => kv.Key.Value))
        {
            if (!Sets.TryGetValue(player, out var set) || !set.Active) continue;
            var used = BoostInUse(player, Defaults.GetValueOrDefault(player) ?? set.Rules);
            if (used > 1 || picked > used) rows.Add((NameOf(player), picked, used));
        }
        return rows;
    }

    // The glider boost's strength and cap, for its row in the menu's state ("; strength=N, maxStrength=M": CreativeText reads
    // them; an older server sends neither, and the menu then shows no slider).
    internal static string BoostState(EntityId player, bool active, PlayerRules restore)
    {
        var cap = active ? BoostCap(restore) : GlideBoostRule.StrengthLimit;
        var strength = active ? BoostInUse(player, restore) : 1;
        return string.Create(CultureInfo.InvariantCulture, $"; strength={strength:0}, maxStrength={cap:0}");
    }
}

/// <summary>The glider boost strength the player picked (game client): what the creative menu's slider shows and sends.</summary>
internal static class CreativeBoost
{
    /// <summary>A strength already asked for is asked again after this long when the server still says otherwise.</summary>
    internal const long RetryMs = 3000;

    private static readonly object Lock = new();
    private static double _want = 1;              // the pick for this world and character (or this session)
    private static CreativePlace? _place;         // where the server says this game is (null: not known: kept for the session)
    private static (double Strength, double Cap)? _server;  // the last state's glider boost (null: no strength there)
    private static bool _active;                  // creative mode on, by the last state
    private static double _sent = double.NaN;     // the strength last asked for, and when
    private static long _sentAt;
    private static int _bookRevision = -1;

    // seams (tests)
    internal static Func<long> Clock = static () => Environment.TickCount64;
    /// <summary>Sends a request: null when it went, else why not (CreativeNet.Send).</summary>
    internal static Func<CreativeRequest, string?> Send = static r => CreativeNet.Send(r, out _);
    private static CreativeMapBook Book => CreativeMap.Book;

    /// <summary>The player's pick (a whole number 1..50), for this world and character.</summary>
    public static double Want
    {
        get
        {
            lock (Lock)
            {
                RefreshBook();
                return _want;
            }
        }
    }

    /// <summary>Whether the pick is kept for this world and character (false: for this session only).</summary>
    public static bool KeptHere
    {
        get
        {
            lock (Lock) return _place is not null;
        }
    }

    /// <summary>The server's glider boost strength and cap from its last state; null when it says nothing of a strength
    /// (an older server, or no state yet): then there is no slider.</summary>
    public static (double Strength, double Cap)? Server
    {
        get
        {
            lock (Lock) return _server;
        }
    }

    /// <summary>The request a pick sends (<paramref name="answer"/>: the menu's slider, which shows the server's answer;
    /// false: a quiet resync).</summary>
    internal static CreativeRequest Request(double strength, bool answer) =>
        new(CreativeAsk.Boost, Count: answer ? 1 : 0, Value: GlideBoostRule.CleanStrength(strength));

    /// <summary>The player picks a strength on the slider; null on success, else why it is not kept or not sent (a send
    /// the server half or the link refused: the pick stays kept, and the game asks again when the server's state differs).
    /// In a game hosting its world whose world is stopped (the pause menu), the request waits and runs on resume: that is
    /// no refusal.</summary>
    public static string? Set(double strength)
    {
        if (!double.IsFinite(strength)) return "unknown strength";
        var s = GlideBoostRule.CleanStrength(strength);
        string? saveError;
        lock (Lock)
        {
            RefreshBook();
            if (_place is not null && !Book.Ready) return KilnText.T("creative.asking");
            _want = s;
            saveError = _place is { } p ? Book.PutBoost(p, s) : null;
        }
        return Sync(answer: true) ?? saveError;
    }

    /// <summary>The server said where this game is (the world, the character): the pick kept there.</summary>
    public static void OnPlace(CreativePlace place)
    {
        if (!place.Known) return;
        lock (Lock)
        {
            if (_place == place) return;
            var session = _place is null ? _want : 1;
            _place = place;
            _bookRevision = Book.Revision;
            var kept = Book.GetBoost(place);
            // a pick made before the server said where this is (it comes with the first state) is kept for here
            if (kept == 1 && session != 1) Book.PutBoost(place, kept = session);
            _want = kept;
            _sent = double.NaN;
        }
        Sync(answer: false);
    }

    /// <summary>A state from the server: the glider boost's strength and cap (CreativeText.Boost), creative mode on or off.</summary>
    public static void OnState(CreativeStateMsg m)
    {
        var row = m.Effects?.FirstOrDefault(e => e.Name == "glider-boost");
        lock (Lock)
        {
            _server = row is null ? null : CreativeText.Boost(row.Effective);
            _active = (m.Access & CreativeAccess.On) != 0;
        }
        Sync(answer: false);
    }

    /// <summary>The world left: what is kept stays kept for the next load.</summary>
    public static void Reset()
    {
        lock (Lock)
        {
            _place = null;
            _server = null;
            _active = false;
            _want = 1;
            _sent = double.NaN;
            _bookRevision = -1;
        }
    }

    // The game's thread, with CreativeMap's: a pick the book loaded late, or a strength the server did not take yet.
    internal static void Tick()
    {
        lock (Lock)
            if (_server is null) return;  // no client world with a strength (including a dedicated server)
        Sync(answer: false);
    }

    private static void RefreshBook()
    {
        var revision = Book.Revision;
        if (_bookRevision == revision) return;
        _bookRevision = revision;
        if (_place is { } p && Book.Ready) _want = Book.GetBoost(p);
    }

    // Asks the server for the pick when its state says otherwise (a pick over its cap counts as the cap). Answers why a
    // request did not go (null: it went, or there was nothing to ask).
    private static string? Sync(bool answer)
    {
        CreativeRequest? ask = null;
        lock (Lock)
        {
            RefreshBook();
            if (!_active || _server is not { } sv || _place is not null && !Book.Ready) return null;
            // A host's slider moved away and back before the tick answered still has an older pick in flight. Send the
            // final pick even when it matches the last state, so it replaces that waiting request instead of applying both.
            // Joined clients retain their existing send/retry behavior.
            if (sv.Strength == Math.Min(_want, sv.Cap) && (!answer || double.IsNaN(_sent) || _sent == _want || !CreativeNet.Hosting(out _)))
            {
                _sent = double.NaN;
                return null;
            }
            var now = Clock();
            if (!answer && _sent == _want && now - _sentAt < RetryMs) return null;  // asked: its state is on the way
            _sent = _want;
            _sentAt = now;
            ask = Request(_want, answer);
        }
        string? why;
        try
        {
            why = Send(ask.Value);
        }
        catch (Exception e)
        {
            why = e.Message;  // a test's seam: the game's own never throws
        }
        return why;  // not asked: the tick asks again after RetryMs while the server's state still differs
    }
}
