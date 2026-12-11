// SPDX-License-Identifier: MIT
// The native kiln.combat.cast table (native/core/abi/services/kiln_combat_cast.h, kiln-combat.dll): the start and ready
// phases of a ranged cast and the release of SpawnImpact events, for SpellEvents (SpellEvents.cs). Field order and types must match
// the header.
using System.Runtime.InteropServices;

namespace Kiln;

internal static unsafe class SpellsNative
{
    public const string Name = "kiln.combat.cast";
    public const uint Version = 1;
    /// <summary>The capability rows kiln-combat.dll reports at its load.</summary>
    public const string RowPhases = "combat.cast", RowRelease = "combat.cast_release", RowRefund = "combat.cast_refund";
    public const int Ok = 0, ErrUnavailable = 3, ErrWrongThread = 4;
    public const uint PhaseStart = 1, PhaseReady = 2;
    public const uint DecisionGo = 0, DecisionCancel = 1, DecisionAbort = 2;
    public const byte InputAim = 1, InputCharge = 2, InputFire = 4, InputSpecial = 8;
    public const uint ReleaseIndexKnown = 1u << 0, ReleaseTargeting = 1u << 1;
    public const int DetailSize = 168;

    /// <summary>KilnCastPhase (64 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Phase
    {
        public uint Size, Kind, Caster, Weapon, Ammo;
        public byte WeaponType, OldState, NewState, Channeling, Input;
        public fixed byte Reserved0[3];
        public uint Decision;
        public long Now, StateStart, ChargeNs, FireNs;
    }

    /// <summary>KilnCastRelease (56 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Release
    {
        public uint Size, Flags, Shooter, Weapon, Ammo, Sequence;
        public int EventIndex, GameCount, Count;
        public byte SpawnTransform, Refund;
        public fixed byte Reserved0[2];
        public fixed byte Program[16];
    }

    /// <summary>KilnCastStatus (280 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Status
    {
        public uint Size, PhasesAvailable, PhasesInstalled, ReleaseAvailable, ReleaseInstalled, RefundsAvailable, RefundsInstalled, Reserved;
        public ulong Phases, Canceled, Releases, ReleasesChanged, OtherWorld, Faults, Slow, Refunds, PaymentsSkipped, RefundsLost;
        public fixed byte Detail[DetailSize];
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct Table
    {
        public ServiceHeader Header;
        public delegate* unmanaged[Cdecl]<delegate* unmanaged[Cdecl]<Phase*, void*, void>, void*, uint, int> SetPhaseDispatcher;
        public delegate* unmanaged[Cdecl]<delegate* unmanaged[Cdecl]<Release*, void*, void>, void*, int> SetReleaseDispatcher;
        public delegate* unmanaged[Cdecl]<Status*, int> GetStatus;
    }

    static SpellsNative()
    {
        // kiln-game-value: not a game value: the sizes of Kiln's own ABI records (kiln_combat_cast.h static_asserts)
        if (sizeof(Phase) != 64) throw new InvalidOperationException($"Kiln.Abilities: cast phase is {sizeof(Phase)} bytes, expected 64");
        // kiln-game-value: not a game value: the sizes of Kiln's own ABI records (kiln_combat_cast.h static_asserts)
        if (sizeof(Release) != 56) throw new InvalidOperationException($"Kiln.Abilities: cast release is {sizeof(Release)} bytes, expected 56");
        // kiln-game-value: not a game value: the sizes of Kiln's own ABI records (kiln_combat_cast.h static_asserts)
        if (sizeof(Status) != 280) throw new InvalidOperationException($"Kiln.Abilities: cast status is {sizeof(Status)} bytes, expected 280");
    }

    private static Table* _t;

    /// <summary>The table, or null when kiln.combat.cast is not there (a kiln-combat.dll older than 0.2.0-dev.32.37, or none).</summary>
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

    /// <summary>Why a part refuses here.</summary>
    public static string Why()
    {
        if (T == null) return "kiln.combat.cast is not loaded (a kiln-combat.dll older than 0.2.0-dev.32.37, or none)";
        if (Read() is not { } s) return "kiln.combat.cast gave no status";
        var d = Detail(s);
        return d.Length > 0 ? d : "the ranged weapon's sites did not resolve on this build";
    }
}
