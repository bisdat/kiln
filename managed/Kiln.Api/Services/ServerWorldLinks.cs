// SPDX-License-Identifier: MIT
// The native links behind event subscriptions, installed on the server world's thread (0.2.0-dev.32.37). A game client
// loads the mods in the main menu, on its UI thread, before any world: a subscription made in OnLoad there keeps its
// handler and its link waits here for the server world's next step (a hosted world's first one).
namespace Kiln;

/// <summary>
/// Where an event subscription's native link goes in. Combat.OnRelease, OnCost, OnRegen and OnDamageCalculated, SpellEvents
/// and Kiln.Abilities' native attachments (Natives.Attach, Natives.Wrap, Abilities.OnDamage) hand a dispatcher or an
/// attachment to a native service, which takes it only on the server world's thread (the core's tick thread,
/// <see cref="IKilnBackend.OnServerWorldThread"/>). A dedicated server runs a mod's OnLoad and ticks there. A game client
/// does not: it loads the mods in the main menu (the UI thread, no world yet) and, while it is not hosting, steps them from
/// the client world (the main thread). A subscription made there is not refused: the handler is in at once, and the link
/// waits here until Kiln's service tick runs on the server world's thread (the first step of a world the client hosts,
/// before any mod's Pre of that step). A joined game steps no server world: its links wait, harmlessly, until the player
/// hosts one. A link that cannot go in then is logged under the API's name (the service's status says why).
/// </summary>
internal static class ServerWorldLinks
{
    private static readonly object Gate = new();
    private static List<(string Api, Action Install)> _waiting = [];
    private static volatile int _count;

    /// <summary>True on the server world's thread: a native service takes a link here.</summary>
    internal static bool Here => Backend.Current.OnServerWorldThread;

    /// <summary>True where a subscription keeps its handler and leaves its link waiting: Kiln runs the mods' code on this
    /// thread (<see cref="Game.IsTickThread"/>) but the server world does not step on it (a game client's main menu, its
    /// client world's step, a joined game).</summary>
    internal static bool MustWait => Game.IsTickThread && !Here;

    /// <summary>Links waiting for the server world's thread.</summary>
    internal static int Waiting => _count;

    /// <summary>Runs <paramref name="install"/> on the server world's thread at its next step, before the mods' Pre (in the
    /// order the links waited). The caller keeps its own "waiting" mark so a link waits once; <paramref name="install"/>
    /// checks again that a handler still wants it (the last one may have left meanwhile).</summary>
    internal static void Wait(string api, Action install)
    {
        ArgumentNullException.ThrowIfNull(install);
        lock (Gate)
        {
            _waiting.Add((api, install));
            _count = _waiting.Count;
        }
    }

    /// <summary>Kiln's service tick, every step: on the server world's thread, the waiting links go in. Elsewhere (the
    /// menu's UI frame, the client world) nothing happens.</summary>
    internal static void Run()
    {
        if (_count == 0 || !Here) return;
        List<(string Api, Action Install)> run;
        lock (Gate)
        {
            run = _waiting;
            _waiting = [];
            _count = 0;
        }
        var apis = new SortedSet<string>(StringComparer.Ordinal);
        foreach (var (api, install) in run)
        {
            try
            {
                install();
                apis.Add(api);
            }
            catch (Exception e)
            {
                Backend.Current.Log(0, LogLevel.Warn, $"{api}: its link could not go in at the server world's step: {e.Message}");
            }
        }
        if (apis.Count > 0)
            Backend.Current.Log(0, LogLevel.Info, $"subscriptions: {run.Count} link(s) made off the server world's thread went in at its step ({string.Join(", ", apis)})");
    }

    /// <summary>Tests: nothing waits.</summary>
    internal static void Reset()
    {
        lock (Gate)
        {
            _waiting = [];
            _count = 0;
        }
    }
}
