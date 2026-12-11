// SPDX-License-Identifier: MIT
// The native kiln.combat.release table (native/core/abi/services/kiln_combat_release.h) and the dispatcher that runs
// Combat.OnRelease's handlers on the game's worker thread, once per spawn event of a shot. Field order and types must
// match the header.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Kiln;

internal static unsafe class ReleaseNative
{
    public const string Name = "kiln.combat.release";
    public const uint Version = 1;
    /// <summary>The capability row (reported by kiln-combat.dll at its load).</summary>
    public const string Row = "combat.release";
    public const int Ok = 0, ErrUnavailable = 3, ErrWrongThread = 4;
    public const int MaxCount = 255;
    public const float DefaultSpread = 5f;
    // KILN_RELEASE_*: kiln.combat.release's own flags (kiln_combat_release.h), not the game's
    public const uint FlagOwnProjectile = 1u << 0, FlagEventConsumes = 1u << 1, FlagProjectile = 1u << 2, FlagIndexKnown = 1u << 3;
    public const int DetailSize = 168;

    /// <summary>KilnReleaseEvent (56 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Event
    {
        public uint Size, Flags, Shooter, Weapon, Ammo, Sequence, RequiredSkill;
        public int EventIndex, GameCount, Count;
        public float Spread, Chance;
        public byte Consume;
        public fixed byte Reserved[7];
    }

    /// <summary>KilnReleaseStatus (232 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Status
    {
        public uint Size, Available, Installed, Dispatcher;
        public ulong Dispatched, Changed, Extras, OtherWorld, Faults, Slow;
        public fixed byte Detail[DetailSize];
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct Table
    {
        public ServiceHeader Header;
        public delegate* unmanaged[Cdecl]<delegate* unmanaged[Cdecl]<Event*, void*, void>, void*, int> SetDispatcher;
        public delegate* unmanaged[Cdecl]<Status*, int> GetStatus;
    }

    static ReleaseNative()
    {
        // kiln-game-value: not a game value: the sizes of Kiln's own ABI records (kiln_combat_release.h static_asserts)
        if (sizeof(Event) != 56) throw new InvalidOperationException($"Kiln.Combat: release event is {sizeof(Event)} bytes, expected 56");
        // kiln-game-value: not a game value: the sizes of Kiln's own ABI records (kiln_combat_release.h static_asserts)
        if (sizeof(Status) != 232) throw new InvalidOperationException($"Kiln.Combat: release status is {sizeof(Status)} bytes, expected 232");
    }

    private static Table* _t;

    /// <summary>The table, or null when kiln.combat.release is not there (a kiln-combat.dll older than 0.2.0-dev.32.37, or
    /// none).</summary>
    public static Table* T => _t != null ? _t : _t = Services.Get<Table>(Name, Version);

    public static Status? Read()
    {
        var t = T;
        if (t == null || t->GetStatus == null) return null;
        var s = new Status { Size = (uint)sizeof(Status) };
        return t->GetStatus(&s) == Ok ? s : null;
    }

    public static string Detail(Status s)
    {
        var p = s.Detail;
        var n = 0;
        while (n < DetailSize && p[n] != 0) n++;
        return System.Text.Encoding.UTF8.GetString(p, n);
    }

    /// <summary>Why <see cref="Combat.OnRelease"/> refuses here.</summary>
    public static string Why()
    {
        if (T == null) return "kiln.combat.release is not loaded (a kiln-combat.dll older than 0.2.0-dev.32.37, or none)";
        if (Read() is not { } s) return "kiln.combat.release gave no status";
        var d = Detail(s);
        return d.Length > 0 ? d : "items/ActorSpawnUpdate's spawn sites did not resolve on this build";
    }
}

/// <summary>Combat.OnRelease's handlers and the one native dispatcher that runs them.</summary>
internal static unsafe class ReleaseDispatch
{
    internal sealed class Entry : IDisposable
    {
        public required ReleaseHandler Handler;
        public required int Priority;
        public required long Order;
        public required ModContext? Mod;
        public int Faults;
        public volatile bool Active = true;

        public void Dispose() => Remove(this);
    }

    private static readonly object Gate = new();
    private static readonly HashSet<ModContext> Watched = new(ReferenceEqualityComparer.Instance);
    private static Entry[] _handlers = [];  // sorted: priority high first, then order; replaced whole (read without a lock)
    private static long _order;
    private static bool _nativeSet;

    internal static int Count => Volatile.Read(ref _handlers).Length;

    // the contract tests: every handler and the native dispatcher forgotten (the fake table is a new one per test)
    internal static void Reset()
    {
        lock (Gate)
        {
            foreach (var h in _handlers) h.Active = false;
            Volatile.Write(ref _handlers, []);
            Watched.Clear();
            _nativeSet = false;
        }
    }

    internal static delegate* unmanaged[Cdecl]<ReleaseNative.Event*, void*, void> Dispatcher => &Dispatch;

    // tick thread
    internal static Entry Add(ReleaseHandler handler, int priority, ModContext? mod)
    {
        var t = ReleaseNative.T;
        if (t == null || t->SetDispatcher == null) throw CombatCaps.Off(ReleaseNative.Row, "Combat.OnRelease: " + ReleaseNative.Why());
        var e = new Entry { Handler = handler, Priority = priority, Order = Interlocked.Increment(ref _order), Mod = mod };
        lock (Gate)
        {
            // a joined client runs no server world: the handler is kept, the links are not installed there
            if (!_nativeSet && !ActionSpeedState.IsJoinedClient())
            {
                var rc = t->SetDispatcher(Dispatcher, null);
                if (rc == ReleaseNative.ErrWrongThread) throw new InvalidOperationException("Combat.OnRelease must be called on the tick thread");
                if (rc != ReleaseNative.Ok) throw CombatCaps.Off(ReleaseNative.Row, "Combat.OnRelease: " + ReleaseNative.Why());
                _nativeSet = true;
            }
            var list = new List<Entry>(_handlers) { e };
            list.Sort((a, b) => a.Priority != b.Priority ? b.Priority.CompareTo(a.Priority) : a.Order.CompareTo(b.Order));
            Volatile.Write(ref _handlers, list.ToArray());
            if (mod != null && Watched.Add(mod)) mod.Retiring += () => RemoveMod(mod);
        }
        return e;
    }

    // any thread: off at once (an event that comes now does not run it); the native dispatcher goes when the last handler
    // leaves on the tick thread (elsewhere it stays and finds no handler)
    internal static void Remove(Entry e)
    {
        e.Active = false;
        lock (Gate)
        {
            Volatile.Write(ref _handlers, _handlers.Where(h => !ReferenceEquals(h, e)).ToArray());
            ClearNativeIfIdle();
        }
    }

    private static void RemoveMod(ModContext mod)
    {
        lock (Gate)
        {
            Watched.Remove(mod);
            foreach (var h in _handlers)
                if (ReferenceEquals(h.Mod, mod)) h.Active = false;
            Volatile.Write(ref _handlers, _handlers.Where(h => !ReferenceEquals(h.Mod, mod)).ToArray());
            ClearNativeIfIdle();
        }
    }

    private static void ClearNativeIfIdle()
    {
        if (_handlers.Length != 0 || !_nativeSet || !Game.IsTickThread) return;
        var t = ReleaseNative.T;
        if (t != null && t->SetDispatcher != null && t->SetDispatcher(null, null) == ReleaseNative.Ok) _nativeSet = false;
    }

    /// <summary>Runs the handlers on one event (the native dispatcher; the tests call it with their own record).</summary>
    internal static void Run(ReleaseNative.Event* ev)
    {
        var handlers = Volatile.Read(ref _handlers);
        if (handlers.Length == 0) return;
        var outer = ModContext.CurrentMod;
        try
        {
            foreach (var e in handlers)
            {
                if (!e.Active || e.Mod is { Alive: false }) continue;
                ModContext.CurrentMod = e.Mod;
                var count = ev->Count;
                var spread = ev->Spread;
                var consume = ev->Consume;
                try
                {
                    var release = new ReleaseEvent(ev);
                    e.Handler(ref release);
                }
                catch (Exception ex)
                {
                    ev->Count = count;
                    ev->Spread = spread;
                    ev->Consume = consume;
                    if (Interlocked.Increment(ref e.Faults) <= 3)
                    {
                        var text = $"combat: an OnRelease handler threw: {ex.GetType().Name}: {ex.Message}";
                        if (e.Mod != null) e.Mod.Log.Error(text);
                        else Backend.Current.Log(0, LogLevel.Error, text);
                    }
                }
            }
        }
        finally
        {
            ModContext.CurrentMod = outer;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void Dispatch(ReleaseNative.Event* ev, void* user)
    {
        try
        {
            Run(ev);
        }
        catch
        {
            // never throw into native code
        }
    }
}

/// <summary>The capability row's managed side: lowered when kiln-combat.dll has no kiln.combat.release table.</summary>
internal static unsafe class ReleaseCaps
{
    internal static readonly ServiceCapRows Rows = new(ReleaseNative.Name, Report);

    private static void Report()
    {
        if (ReleaseNative.T != null) return;  // the native row stands
        var (reason, text) = ServiceCaps.Cause(CapabilityReason.ServiceOlder,
            "kiln.combat.release is not loaded (a kiln-combat.dll older than 0.2.0-dev.32.37, or none)", CombatNative.Name);
        ServiceCaps.Lower(ReleaseNative.Row, reason, text);
    }
}
