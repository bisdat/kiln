// SPDX-License-Identifier: MIT
// A station cycle's time (since 0.2.0-dev.32.37): Stations.SetTimeLeft (kiln.stations' KILN_STATION_SET_TIME_LEFT: one write of
// the station's own recipeStart, or recipePauseDuration while paused, from kiln_items_stations, as Stop and Select write),
// StationInfo.TimeLeft (the game's own end) and StationCycleStartedEvent (StationsEvents.cs). Mechanism only: a per-base or
// per-player speed is a mod's, built on these (docs/kiln/services/stations.md "A cycle's time"; evidence
// docs/re/stations.md section 17). Asked for by netjunk (Recruitment Rewards).
namespace Kiln;

public static partial class Stations
{
    /// <summary>A cycle's time: <see cref="SetTimeLeft"/> (sigdb feature: the game's own end of a cycle, its pause and its
    /// resume on this build). Since 0.2.0-dev.32.37 (mod API 0.2.56).</summary>
    public const string TimeLeftCapability = "stations.time_left";

    /// <summary>The longest time left <see cref="SetTimeLeft"/> gives a cycle (2^61 ns, about 73 years); a longer one is this.</summary>
    public static readonly TimeSpan MaxTimeLeft = TimeSpan.FromTicks((1L << 61) / 100);

    /// <summary>
    /// Gives the station's cycle in progress a time left (since 0.2.0-dev.32.37, mod API 0.2.56): it ends
    /// <paramref name="left"/> from now (zero: at the game's next step), whatever it had left. Kiln writes the one field the
    /// game keeps the cycle's time in (its start, or while paused the time it has run) from the server's step, after telling
    /// the game's station rows as a player's station action does: the game then ends the cycle itself, every client's station
    /// screen and HUD (vanilla too) show the new time left (from the game's code; not seen in a game client), and the save
    /// keeps it (lab: an autosave kept a moved time). A client's share done counts the recipe's world-speed duration.
    /// Read the time back with <see cref="StationInfo.TimeLeft"/>; learn when the game starts a cycle with
    /// <see cref="StationCycleStartedEvent"/>.
    /// </summary>
    /// <param name="station">The production station.</param>
    /// <param name="left">Zero or more; longer than <see cref="MaxTimeLeft"/> is <see cref="MaxTimeLeft"/>.</param>
    /// <returns>Done when written; <see cref="StationActionStatus.Refused"/> when no cycle is running or paused (an
    /// output-full station's time is up); <see cref="StationActionStatus.NotAStation"/> for an entity without a station.</returns>
    /// <example><code>
    /// // a per-base speed, the mod's own: every cycle the game starts in a base runs `factor` times as fast
    /// Events.On&lt;StationCycleStartedEvent&gt;(e =>
    /// {
    ///     if (myFactors.TryGetValue(e.Base, out var factor) &amp;&amp; e.TimeLeft is { } left)
    ///         _ = Stations.SetTimeLeft(e.Station, left / factor);
    /// });
    /// </code></example>
    /// <exception cref="ArgumentException">The station is none.</exception>
    /// <exception cref="ArgumentOutOfRangeException"><paramref name="left"/> is negative.</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread, or the calling mod is unloading.</exception>
    /// <exception cref="KilnUnavailableException">stations.time_left is off, or no server world here.</exception>
    [ServerOnly, TickThreadOnly, RequiresCapability(TimeLeftCapability)]
    public static Task<StationResult> SetTimeLeft(EntityId station, TimeSpan left)
    {
        if (left < TimeSpan.Zero) throw new ArgumentOutOfRangeException(nameof(left), left, "Stations.SetTimeLeft: a time left is zero or more");
        StationsCore.CheckAct(TimeLeftCapability, "Stations.SetTimeLeft");
        var r = StationsCore.Request(station, StationsNative.SetTimeLeftAction, 0);
        r.TimeLeftNs = left >= MaxTimeLeft ? 1L << 61 : left.Ticks * 100;
        return StationsCore.Send(r, [], [], StationAction.SetTimeLeft, "Stations.SetTimeLeft");
    }
}
