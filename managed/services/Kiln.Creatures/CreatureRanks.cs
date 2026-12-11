// SPDX-License-Identifier: MIT
// Which creature templates are elites: the game marks bosses with a component, but an elite only in its template's name. Usage: docs/kiln/services/creatures.md.
using System.Text.RegularExpressions;

namespace Kiln;

/// <summary>
/// Which creature templates are elites. The game marks a boss with its <c>Boss</c> component (<see cref="CreatureTemplate.IsBoss"/>) but an elite
/// nowhere except in the template's name (<c>Enemy_Skeleton_Elite_Melee01_Dungeon</c>: no component, flag or tag tells one from an ordinary
/// enemy), so Kiln reads the name, and a mod can correct it. Since 0.2.0-dev.32.37.
/// </summary>
/// <remarks>
/// <para>The rule, for a creature template only (an enemy-AI template that is not an ally, a weak spot, a summon, deprecated or work in progress; a
/// prop or an item whose name says Elite is no creature): its name has a word that starts with <c>Elite</c> after an underscore or at its start
/// (<c>Elite_Melee</c>, <c>EliteArmored01</c>), in any case. A name that only contains the letters (<c>FireElite</c>) is not matched: a miss only
/// leaves a creature stunnable, a wrong match would make an ordinary one immune. 33 of the 705 shipped templates match (nine of them <c>Base_</c> ones);
/// the five summoned beasts, the player's companion, and a deprecated and a work-in-progress template that have the word in their names do not.</para>
/// <para>A mod puts right what the rule gets wrong with <see cref="AddElite"/> (a template it misses) and <see cref="AddNotElite"/> (one it
/// catches); both beat the rule, and <see cref="AddNotElite"/> beats <see cref="AddElite"/>. A pattern is a template name, <c>*</c> stands for any
/// run of characters (<c>Enemy_Vukah_*_Elite</c>), case is ignored. What a mod adds goes with the mod when it unloads. This is what
/// <c>"stunImmune": "elite"</c> of a status block asks (<see cref="IsElite"/>).</para>
/// </remarks>
public static class CreatureRanks
{
    private sealed class Entry(string pattern, ModContext? mod)
    {
        public readonly Regex Name = Glob(pattern);
        public readonly ModContext? Mod = mod;
        public Action? OnRetire;
    }

    private static readonly object Gate = new();
    private static Entry[] _elite = [], _not = [];

    // a word that starts with Elite after an underscore or at the start; a template that is not a creature of the enemies' side
    private static readonly Regex ByName = new("(^|_)Elite", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant, TimeSpan.FromSeconds(1));
    private static readonly Regex NotOne = new("(^|_)(Summon|Summoned|DEPRECATED|WIP)(_|$)", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant, TimeSpan.FromSeconds(1));

    /// <summary>Whether <paramref name="template"/> is an elite: the mods' <see cref="AddNotElite"/> patterns say no, their <see cref="AddElite"/>
    /// patterns say yes, else the rule on the template's name (see the class remarks).</summary>
    /// <param name="template">A creature template.</param>
    [AnyThread]
    public static bool IsElite(CreatureTemplate template)
    {
        ArgumentNullException.ThrowIfNull(template);
        var name = template.Name;
        if (Matches(Volatile.Read(ref _not), name)) return false;
        if (Matches(Volatile.Read(ref _elite), name)) return true;
        return Rule(template);
    }

    /// <summary>The shipped rule alone (no mod's patterns).</summary>
    internal static bool Rule(CreatureTemplate t)
    {
        if (t.Kind != CreatureKind.Enemy || (t.Flags & (CreatureFlags.Ally | CreatureFlags.Weakspot)) != 0) return false;
        try { return ByName.IsMatch(t.Name) && !NotOne.IsMatch(t.Name); }
        catch (RegexMatchTimeoutException) { return false; }
    }

    /// <summary>Counts the templates named like <paramref name="pattern"/> as elites, until the returned handle is disposed or the mod unloads.</summary>
    /// <param name="pattern">A template name, with <c>*</c> for any run of characters; case is ignored.</param>
    /// <exception cref="ArgumentException">The pattern is empty or longer than 200 characters.</exception>
    [AnyThread]
    public static IDisposable AddElite(string pattern) => Add(true, pattern);

    /// <summary>Counts the templates named like <paramref name="pattern"/> as no elites, whatever the rule says, until the returned handle is disposed or
    /// the mod unloads.</summary>
    /// <param name="pattern">A template name, with <c>*</c> for any run of characters; case is ignored.</param>
    /// <exception cref="ArgumentException">The pattern is empty or longer than 200 characters.</exception>
    [AnyThread]
    public static IDisposable AddNotElite(string pattern) => Add(false, pattern);

    /// <summary>How many patterns mods have added (tests).</summary>
    internal static int Added => Volatile.Read(ref _elite).Length + Volatile.Read(ref _not).Length;

    private static bool Matches(Entry[] list, string name)
    {
        foreach (var e in list)
        {
            if (e.Mod is { Alive: false }) continue;
            try { if (e.Name.IsMatch(name)) return true; }
            catch (RegexMatchTimeoutException) { }
        }
        return false;
    }

    private static Regex Glob(string pattern)
    {
        if (string.IsNullOrWhiteSpace(pattern) || pattern.Length > 200)
            throw new ArgumentException("an elite pattern is a template name of 1 to 200 characters, with * for any run of characters", nameof(pattern));
        return new Regex("^" + Regex.Escape(pattern.Trim()).Replace("\\*", ".*") + "$", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant,
            TimeSpan.FromSeconds(1));
    }

    private static IDisposable Add(bool elite, string pattern)
    {
        var mod = ModContext.CurrentMod;
        var e = new Entry(pattern, mod);
        lock (Gate)
        {
            if (elite) _elite = [.. _elite, e];
            else _not = [.. _not, e];
        }
        if (mod is not null)
        {
            e.OnRetire = () => Remove(elite, e);
            mod.Retiring += e.OnRetire;
        }
        return new Handle(() => Remove(elite, e));
    }

    private static void Remove(bool elite, Entry e)
    {
        lock (Gate)
        {
            if (elite) _elite = [.. _elite.Where(x => x != e)];
            else _not = [.. _not.Where(x => x != e)];
        }
        if (e.Mod is { } mod && e.OnRetire is { } retire) mod.Retiring -= retire;
    }

    /// <summary>Tests: no mod's patterns.</summary>
    internal static void ResetForTest()
    {
        lock (Gate)
        {
            _elite = [];
            _not = [];
        }
    }

    private sealed class Handle(Action remove) : IDisposable
    {
        private Action? _remove = remove;
        public void Dispose() => Interlocked.Exchange(ref _remove, null)?.Invoke();
    }
}
