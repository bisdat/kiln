// SPDX-License-Identifier: MIT
// The native kiln.combat.modattr table (native/core/abi/services/kiln_combat_modattr.h, native/services/combat/modattr.cpp).
// Field order and types must match the C header.
using System.Runtime.InteropServices;

namespace Kiln;

internal static unsafe class ModAttributeNative
{
    public const string Name = "kiln.combat.modattr";
    public const uint Version = 1;
    /// <summary>The capability row Kiln.Combat reports for mods' own attributes.</summary>
    public const string Row = "combat.mod_attributes";
    public const int Ok = 0, ErrInvalidArgument = 1, ErrNotFound = 2, ErrUnavailable = 3, ErrWrongThread = 4, ErrBufferTooSmall = 5;
    public const uint FlagWhole = 1, FlagFormula = 2, FlagReplicated = 4;
    public const uint OpAdd = 0, OpSubtract = 1, OpMultiply = 2, OpDivide = 3, OpSet = 4;
    public const int Max = 256, MaxEntities = 4096;

    /// <summary>KilnModAttrDef (36 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Def
    {
        public uint Size;
        public uint Root, Base, Multiplier, Adder;
        public float Default, Min, MaxValue;
        public uint Flags;
    }

    /// <summary>KilnModAttrValue (28 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Value
    {
        public uint Size, Own;
        public float Base, Multiplier, Adder, Inner, Effective;
    }

    /// <summary>KilnModAttrChange (16 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Change
    {
        public uint Entity, Index;
        public float Value;
        public uint Reserved;
    }

    /// <summary>KilnModAttrStatus (208 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Status
    {
        public uint Size, Defined, Attached, Entities;
        public ulong Answered, Passed, Refused, BadCalls;
        public fixed byte Detail[DetailSize];
    }

    public const int DetailSize = 160;

    [StructLayout(LayoutKind.Sequential)]
    public struct Table
    {
        public ServiceHeader Header;
        public delegate* unmanaged[Cdecl]<ulong, Def*, uint*, int> Define;
        public delegate* unmanaged[Cdecl]<uint, uint, float*, int> Get;
        public delegate* unmanaged[Cdecl]<uint, uint, Value*, int> Slots;
        public delegate* unmanaged[Cdecl]<ulong, uint, uint, uint, float, float*, int> ChangeValue;
        public delegate* unmanaged[Cdecl]<uint, uint, float, int> SetEffective;
        public delegate* unmanaged[Cdecl]<Change*, uint, uint> Changes;
        public delegate* unmanaged[Cdecl]<uint*, uint, uint> Entities;
        public delegate* unmanaged[Cdecl]<uint, int> Clear;
        public delegate* unmanaged[Cdecl]<Status*, int> GetStatus;
    }

    static ModAttributeNative()
    {
        if (sizeof(Def) != 36 || sizeof(Value) != 28 || sizeof(Change) != 16 || sizeof(Status) != 208)
            throw new InvalidOperationException("Kiln.Combat: kiln.combat.modattr's structs do not match kiln_combat_modattr.h");
    }

    private static Table* _t;

    /// <summary>The table, or null when kiln.combat.modattr is not there (a kiln-combat.dll older than 0.2.0-dev.32.37, or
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

    public const string Missing = "kiln.combat.modattr is not loaded (a kiln-combat.dll older than 0.2.0-dev.32.37, or none)";
}

/// <summary>combat.mod_attributes in the capability registry: kiln-combat.dll reports it at its load (on when the game's grant
/// paths reach mod attributes). Kiln.Combat lowers it only when the table is missing (an older or no kiln-combat.dll), so the
/// row names the cause instead of not being there.</summary>
internal static unsafe class ModAttributeCaps
{
    internal static readonly ServiceCapRows Rows = new(ModAttributeNative.Name, Report);

    private static void Report()
    {
        if (ModAttributeNative.T != null) return;  // the native row stands
        var (reason, text) = ServiceCaps.Cause(CapabilityReason.ServiceOlder, ModAttributeNative.Missing, CombatNative.Name);
        ServiceCaps.Lower(ModAttributeNative.Row, reason, text);
    }
}
