// SPDX-License-Identifier: MIT
// Abilities.SpecialAbility (kiln#259): the game's own "special ability full" notification (the weapon glow and its sound):
// observe it, and fire it for an entity so the game sends its own. kiln-players.dll's kiln.special_ability; the tap is
// gameFunctions abilities.specialAbilityUpdate.chargeCheck.
using System.Runtime.InteropServices;
using System.Text;

namespace Kiln;

/// <summary>Where the game's focus update ran. Since 0.2.0-dev.32.37.</summary>
public enum SpecialAbilityWorld : byte
{
    /// <summary>The authoritative server world (a dedicated server, or a host's server world): every player. Nothing
    /// there is seen or heard; the server's notification stays in the server.</summary>
    Server = 0,

    /// <summary>A game client's prediction storage: the client's own character. This one is seen and heard (by that
    /// player only).</summary>
    Prediction = 1,
}

/// <summary>One "special ability full" notification the game sent (or was made to send by
/// <see cref="Abilities.SpecialAbility.Fire"/>). Since 0.2.0-dev.32.37.</summary>
public readonly record struct SpecialAbilityFull
{
    /// <summary>The entity whose focus filled (<see cref="EntityId.None"/> when the game reported none).</summary>
    public EntityId Entity { get; init; }

    /// <summary>Where the game's update ran.</summary>
    public SpecialAbilityWorld World { get; init; }

    /// <summary>True when a <see cref="Abilities.SpecialAbility.Fire"/> request made the game's test pass (the value
    /// stayed below the max).</summary>
    public bool Fired { get; init; }

    /// <summary>Focus at the start of the step.</summary>
    public int Previous { get; init; }

    /// <summary>Focus after the step's gains (as the game wrote it).</summary>
    public int Value { get; init; }

    /// <summary>The max the game compared with.</summary>
    public int Max { get; init; }

    /// <summary>1, 2, ... in the order the notifications were taken (<see cref="Abilities.SpecialAbility.CopyRecent"/>).</summary>
    public ulong Sequence { get; init; }

    /// <summary>A readable summary for tools and logs. Never null.</summary>
    public string DisplayName =>
        $"focus full: #{Entity.Value} {Previous}->{Value}/{Max} ({World}{(Fired ? ", fired" : "")})";
}

/// <summary>Posted on the tick thread for each <see cref="SpecialAbilityFull"/> since the last tick (observe only), while
/// anyone subscribes. Since 0.2.0-dev.32.37.</summary>
public sealed class SpecialAbilityFullEvent : KilnEvent
{
    static SpecialAbilityFullEvent() => SpecialAbilityRuntime.EnsureEvents();
    internal SpecialAbilityFullEvent(in SpecialAbilityFull full) => Full = full;

    /// <summary>The notification.</summary>
    public SpecialAbilityFull Full { get; }
}

public static partial class Abilities
{
    /// <summary>The game's own "special ability full" notification: what makes the weapon glow and play its sound when
    /// focus reaches its max. Observe it (<see cref="SpecialAbilityFullEvent"/>, <see cref="CopyRecent"/>) and fire it
    /// (<see cref="Fire"/>, <see cref="FireLocal"/>) so the game sends its own at any moment you choose. Capability
    /// <c>abilities.special_full</c>. Since 0.2.0-dev.32.37.</summary>
    /// <remarks>
    /// <para>Where it runs: the game's per-step focus update, on its job threads, in the server world (a dedicated server
    /// or a host) for every player, and in a game client's prediction storage for its own character. Only the prediction
    /// storage's notification is seen and heard, by that player; a server's is not sent to anyone.</para>
    /// <para>Firing changes no game state: it only makes the game's own test pass (the value it tests is not used
    /// afterwards). Focus, costs and the bar stay as they are. The HUD's focus-full sound is separate and follows the bar
    /// reaching its max: <see cref="Ui.PlayerBars.PlayFocusFullCue"/>.</para>
    /// </remarks>
    public static class SpecialAbility
    {
        /// <summary>The capability row: <c>abilities.special_full</c>.</summary>
        public const string Capability = "abilities.special_full";

        /// <summary>True when kiln.special_ability is here and the game's test resolved on this build. Any thread.</summary>
        [AnyThread, CapabilityGuard(Capability)]
        public static bool Available => SpecialAbilityRuntime.Available(out _);

        /// <summary>Plain-word reason why <see cref="Available"/> is false; empty when available. Any thread.</summary>
        [AnyThread]
        public static string UnavailableReason => SpecialAbilityRuntime.Available(out var why) ? "" : why;

        /// <summary>Copies the notifications after <paramref name="cursor"/> (oldest first, as many as fit; the newest 64
        /// are kept) and moves <paramref name="cursor"/> to the last one copied. Start with 0. No allocation. Any thread.</summary>
        [AnyThread]
        public static int CopyRecent(Span<SpecialAbilityFull> destination, ref ulong cursor) =>
            SpecialAbilityRuntime.CopyRecent(destination, ref cursor);

        /// <summary>Makes the game send its own notification for <paramref name="entity"/> in <paramref name="world"/> the
        /// next time its focus update runs for it (every step while its focus started the step below its max; at full
        /// focus the game has already sent it). A request not taken within 2 seconds is dropped. Any thread.</summary>
        /// <param name="entity">The entity; <see cref="EntityId.None"/> = the first one the world's update runs for.</param>
        /// <param name="world">Where: <see cref="SpecialAbilityWorld.Prediction"/> is the one a player sees and hears.</param>
        /// <exception cref="ArgumentOutOfRangeException"><paramref name="world"/> is not defined.</exception>
        /// <exception cref="KilnUnavailableException"><see cref="Available"/> is false.</exception>
        [AnyThread, RequiresCapability(Capability)]
        public static void Fire(EntityId entity, SpecialAbilityWorld world) =>
            SpecialAbilityRuntime.Fire(entity, world);

        /// <summary>On a game client: the local player's weapon glow and sound, as when focus fills
        /// (<see cref="Fire"/> on the prediction storage's character). Pair with <see cref="Ui.PlayerBars.PlayFocusFullCue"/>
        /// for the HUD's own sound. Any thread.</summary>
        /// <exception cref="KilnUnavailableException"><see cref="Available"/> is false.</exception>
        [ClientOnly, AnyThread, RequiresCapability(Capability)]
        public static void FireLocal() => SpecialAbilityRuntime.Fire(EntityId.None, SpecialAbilityWorld.Prediction);
    }
}

internal static unsafe class SpecialAbilityNative
{
    internal const string Service = "kiln.special_ability";
    internal const string NoService = "kiln-players has no kiln.special_ability (older than 0.2.0-dev.32.37)";
    internal const int Ring = 64;
    internal const int ReasonMax = 128;
    internal const int Ok = 0;
    internal const int Unavailable = 3;  // KILN_ERR_UNAVAILABLE
    internal const int Revoked = 6;      // KILN_ERR_REVOKED

    [StructLayout(LayoutKind.Sequential)]
    internal struct Record
    {
        public uint Size, Entity;
        public byte World, Flags;
        public ushort Reserved;
        public int Previous, Value, Max;
        public uint Reserved1;
        public ulong Seq;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Status
    {
        public uint Size, Available, Installed, Pending;
        public ulong Notified, Fired, Faults;
        public fixed byte Reason[ReasonMax];
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Table
    {
        public ServiceHeader Header;
        public delegate* unmanaged[Cdecl]<Status*, int> GetStatus;
        public delegate* unmanaged[Cdecl]<ulong, Record*, uint, uint*, ulong*, int> CopyRecent;
        public delegate* unmanaged[Cdecl]<ulong, uint, uint, int> Fire;
    }

    internal static Table* T
    {
        get
        {
            var t = Services.Get<Table>(Service, 1);
            return t != null && t->Header.Size >= (uint)sizeof(Table) && t->GetStatus != null && t->CopyRecent != null &&
                   t->Fire != null
                ? t
                : null;
        }
    }

    /// <summary>kiln.special_ability's v1 table is here (safe to ask from code without an unsafe context).</summary>
    internal static bool Present => T != null;

    internal static SpecialAbilityFull ToFull(in Record r) => new()
    {
        Entity = new EntityId(r.Entity),
        World = r.World == 1 ? SpecialAbilityWorld.Prediction : SpecialAbilityWorld.Server,
        Fired = (r.Flags & 1) != 0,
        Previous = r.Previous,
        Value = r.Value,
        Max = r.Max,
        Sequence = r.Seq,
    };
}

internal static unsafe class SpecialAbilityRuntime
{
    private static int _tickHooked;
    private static ulong _eventCursor;

    internal static bool Available(out string why)
    {
        var t = SpecialAbilityNative.T;
        if (t == null)
        {
            why = SpecialAbilityNative.NoService;
            return false;
        }
        if (!Capabilities.Is(Abilities.SpecialAbility.Capability))
        {
            why = Capabilities.Why(Abilities.SpecialAbility.Capability);
            if (why.Length == 0) why = "abilities.special_full is off";
            return false;
        }
        var st = new SpecialAbilityNative.Status { Size = (uint)sizeof(SpecialAbilityNative.Status) };
        if (t->GetStatus(&st) != SpecialAbilityNative.Ok || st.Installed == 0)
        {
            var n = 0;
            while (n < SpecialAbilityNative.ReasonMax && st.Reason[n] != 0) n++;
            why = n > 0 ? Encoding.UTF8.GetString(st.Reason, n) : "kiln.special_ability's tap is not installed";
            return false;
        }
        EnsureEvents();
        why = "";
        return true;
    }

    internal static int CopyRecent(Span<SpecialAbilityFull> destination, ref ulong cursor)
    {
        var t = SpecialAbilityNative.T;
        if (t == null || destination.IsEmpty) return 0;
        var buf = stackalloc SpecialAbilityNative.Record[SpecialAbilityNative.Ring];
        uint n = 0;
        ulong last = 0;
        var cap = (uint)Math.Min(destination.Length, SpecialAbilityNative.Ring);
        if (t->CopyRecent(cursor, buf, cap, &n, &last) != SpecialAbilityNative.Ok) return 0;
        for (var i = 0; i < (int)n; i++) destination[i] = SpecialAbilityNative.ToFull(buf[i]);
        if (n > 0) cursor = buf[n - 1].Seq;
        return (int)n;
    }

    internal static void Fire(EntityId entity, SpecialAbilityWorld world)
    {
        if (world is not (SpecialAbilityWorld.Server or SpecialAbilityWorld.Prediction))
            throw new ArgumentOutOfRangeException(nameof(world), world, "not a SpecialAbilityWorld");
        if (!Available(out var why)) throw new KilnUnavailableException(Abilities.SpecialAbility.Capability, why);
        var rc = SpecialAbilityNative.T!->Fire(Services.CallerOwner, entity.Value, (uint)world);
        if (rc == SpecialAbilityNative.Ok) return;
        if (rc == SpecialAbilityNative.Revoked) throw new InvalidOperationException("mod is unloading");
        throw new KilnUnavailableException(Abilities.SpecialAbility.Capability, "kiln.special_ability refused the request");
    }

    // SpecialAbilityFullEvent: each service tick, the notifications since the last one, while anyone subscribes.
    internal static void EnsureEvents()
    {
        if (Interlocked.Exchange(ref _tickHooked, 1) != 0) return;
        ServiceTick.Add("kiln.special_ability events", static (in TickInfo _) => Pump());
    }

    // Tick thread. Also called by tests.
    internal static int Pump()
    {
        var t = SpecialAbilityNative.T;
        if (t == null) return 0;
        Span<SpecialAbilityFull> batch = stackalloc SpecialAbilityFull[SpecialAbilityNative.Ring];
        var cursor = _eventCursor;
        var n = CopyRecent(batch, ref cursor);
        _eventCursor = cursor;
        if (n == 0 || !Events.HasSubscribers<SpecialAbilityFullEvent>()) return 0;
        for (var i = 0; i < n; i++) Events.Post(new SpecialAbilityFullEvent(batch[i]));
        return n;
    }
}
