// SPDX-License-Identifier: MIT
// The per-base production speed (since 0.2.0-dev.32.37, netjunk's Recruitment Rewards): each mod's factor per base, every
// mod's multiplied, on top of the world's factoryProductionSpeedFactor. kiln.stations applies it (set_base_speed,
// native/core/abi/services/kiln_stations.h): it moves a station's recipeStart once when the game starts a cycle in the base,
// so the game's own end, its station rows to the clients and the save follow. docs/kiln/services/stations.md
// "Production speed per base"; evidence docs/re/stations.md section 17.
namespace Kiln;

public static partial class Bases
{
    /// <summary>
    /// Sets this mod's production speed factor for a base (since 0.2.0-dev.32.37, mod API 0.2.56): every production station
    /// standing in the base runs its cycles <paramref name="factor"/> times as fast (2.0: half the time; 0.5: twice the
    /// time), on top of the world's <c>factoryProductionSpeedFactor</c>, which stays the player's own (read and written by the
    /// game; do not change it for this). Several mods' factors for one base multiply. 1.0 removes this mod's value
    /// (<see cref="ClearProductionSpeedFactor"/>); a mod's values go when it unloads.
    /// </summary>
    /// <param name="id">The base: <see cref="BaseInfo.Id"/>, or the id of one of its altars (<see cref="BaseInfo.Altars"/>:
    /// an altar's id stays when an overlapping altar comes or goes, a base's id does not). With values under both, the base's
    /// own id counts first, then its altars' in the base's order (one value per mod).</param>
    /// <param name="factor">Greater than 0 and finite. No other limit: a very large factor ends a cycle in the next step, a
    /// very small one puts its end far away (about 73 years at most).</param>
    /// <remarks>
    /// <para>How it works: Kiln moves the station's own <c>recipeStart</c> once when the game starts a cycle in the base (and
    /// once more when the factor of a cycle it scaled changes: the time left is scaled, the share done stays), from the
    /// server's step, after the game's station program. The game then ends the cycle itself, and its station rows carry the
    /// moved start to every client, so the station screen and the HUD of any client, vanilla too, show the cycle's time left
    /// (from the game's code; not seen in a game client). A client's share done and its count of the crafts loaded after the
    /// cycle in progress use the world's speed (the game's arithmetic). The cycle's time goes into the game's autosaves with
    /// the station; on a server stop the mods unload before the shutdown save, so the cycles get the world's speed back (share
    /// done kept) and the save holds that. A cycle that was running when the world loaded keeps the time it has
    /// (<see cref="StationInfo.TimeLeft"/> reads it), and the next one gets the factor. Cost: one read per server step of each station of a base with a factor,
    /// one write per cycle.</para>
    /// <para>The values are this session's: set them again when a world loads. A server, or a hosting player's game; a joined
    /// client keeps them but has no server world to apply them in. Tick thread (the value is the calling mod's); no disk
    /// access, nothing is written to the game here.</para>
    /// </remarks>
    /// <exception cref="ArgumentException"><paramref name="id"/> is <see cref="BaseId.None"/>.</exception>
    /// <exception cref="ArgumentOutOfRangeException"><paramref name="factor"/> is not finite or not greater than 0.</exception>
    /// <exception cref="KilnUnavailableException">stations.speed is off on this build, or this Kiln's kiln.stations has no
    /// per-base speed.</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread.</exception>
    [ServerOnly, TickThreadOnly, RequiresCapability(Stations.SpeedCapability)]
    public static void SetProductionSpeedFactor(BaseId id, double factor) => BaseSpeedState.Set(id, factor, "Bases.SetProductionSpeedFactor");

    /// <summary>Removes this mod's production speed factor for a base (as <see cref="SetProductionSpeedFactor"/> with 1.0);
    /// nothing happens when it has none. Since 0.2.0-dev.32.37.</summary>
    /// <exception cref="ArgumentException"><paramref name="id"/> is <see cref="BaseId.None"/>.</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread.</exception>
    [ServerOnly, TickThreadOnly]
    public static void ClearProductionSpeedFactor(BaseId id) => BaseSpeedState.Set(id, 1.0, "Bases.ClearProductionSpeedFactor");

    /// <summary>Removes every production speed factor of this mod. Since 0.2.0-dev.32.37.</summary>
    /// <exception cref="InvalidOperationException">Not on the tick thread.</exception>
    [ServerOnly, TickThreadOnly]
    public static void ClearProductionSpeedFactors() => BaseSpeedState.ClearMine();

    /// <summary>
    /// The production speed factor Kiln gives a base now: every mod's value multiplied (<see cref="SetProductionSpeedFactor"/>),
    /// 1.0 when none. The world's <c>factoryProductionSpeedFactor</c> is not in it: a station runs at both. Since
    /// 0.2.0-dev.32.37.
    /// </summary>
    /// <param name="id">The base's id or one of its altars' ids. The base is known as of the last server step with a value
    /// set; a key that names no base now answers the values set under that key alone.</param>
    /// <returns>The factor; 1.0 where stations.speed is off or this Kiln has no per-base speed (nothing applies then).</returns>
    [ServerOnly, AnyThread]
    public static double ProductionSpeedFactor(BaseId id)
    {
        if (id.IsNone) return 1.0;
        var b = StationsCore.Backend;
        return b.HasBaseSpeed && b.BaseSpeed(id.Value, out var f) == StationsNative.Ok && f > 0 && double.IsFinite(f) ? f : 1.0;
    }
}

public static partial class Stations
{
    /// <summary>The per-base production speed (<see cref="Bases.SetProductionSpeedFactor"/>, sigdb feature; since
    /// 0.2.0-dev.32.37).</summary>
    public const string SpeedCapability = "stations.speed";
}

/// <summary>Each mod's per-base speed values: which owner they went under, and their removal when the mod unloads.</summary>
internal static class BaseSpeedState
{
    private static readonly object Gate = new();
    private static readonly HashSet<ModContext> Watched = new(ReferenceEqualityComparer.Instance);
    // the owners Kiln.Blocks set values under (a mod's owner; 0 outside any mod's code)
    private static readonly HashSet<ulong> Owners = [];

    internal static void Set(BaseId id, double factor, string api)
    {
        if (id.IsNone) throw new ArgumentException($"{api}: no base (BaseId.None)", nameof(id));
        if (!double.IsFinite(factor) || factor <= 0)
            throw new ArgumentOutOfRangeException(nameof(factor), factor, $"{api}: a factor is greater than 0 and finite (1.0 is the game's speed)");
        Services.RequireTickThread(api);
        var mod = ModContext.CurrentMod;
        if (mod is { Alive: false }) throw new InvalidOperationException($"{api}: the mod is unloading");
        var owner = mod?.Owner ?? 0;
        var b = StationsCore.Backend;
        if (!b.HasBaseSpeed)
        {
            if (factor == 1.0) return;  // nothing of this mod can be set: nothing to remove
            throw new KilnUnavailableException(Stations.SpeedCapability, "this Kiln's kiln.stations has no per-base production speed (update Kiln)");
        }
        var rc = b.SetBaseSpeed(owner, id.Value, factor);
        switch (rc)
        {
            case StationsNative.Ok:
                break;
            case StationsNative.Unavailable:
                if (factor == 1.0) return;
                throw new KilnUnavailableException(Stations.SpeedCapability, WhyOff(b));
            case StationsNative.BufferTooSmall:
                throw new InvalidOperationException($"{api}: 4096 per-base speed values are held already");
            default:
                throw new ArgumentException($"{api}: kiln.stations refused the base or the factor (code {rc})");
        }
        lock (Gate)
        {
            Owners.Add(owner);
            if (mod is not null && Watched.Add(mod)) mod.Retiring += () => Retire(mod);
        }
    }

    internal static void ClearMine()
    {
        Services.RequireTickThread("Bases.ClearProductionSpeedFactors");
        var mod = ModContext.CurrentMod;
        var owner = mod?.Owner ?? 0;
        var b = StationsCore.Backend;
        if (b.HasBaseSpeed) b.ClearBaseSpeeds(owner);
        lock (Gate) Owners.Remove(owner);
    }

    /// <summary>A mod unloads: its values go (its cycles in progress get their time left back at the remaining mods'
    /// factor in the server's next steps).</summary>
    internal static void Retire(ModContext mod)
    {
        lock (Gate)
        {
            Watched.Remove(mod);
            if (!Owners.Remove(mod.Owner)) return;
        }
        var b = StationsCore.Backend;
        if (b.HasBaseSpeed) b.ClearBaseSpeeds(mod.Owner);
    }

    private static string WhyOff(IStationsBackend b)
    {
        var s = b.Status();
        return s is null ? "kiln.stations is not loaded"
            : s.Value.Detail.Length > 0 ? $"stations.speed is off: {s.Value.Detail}" : "stations.speed is off on this build";
    }

    internal static void ResetForTests()
    {
        lock (Gate)
        {
            Watched.Clear();
            Owners.Clear();
        }
    }
}
