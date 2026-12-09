// SPDX-License-Identifier: MIT
// ABI v1 mirror of native/core/abi/services/kiln_visuals.h and conversion helpers between managed and native overrides.
using System.Runtime.InteropServices;
using System.Text;

namespace Kiln;

internal static unsafe class VisualsNative
{
    public const string Service = "kiln.visuals";
    public const uint Version = 1;

    public const int SlotCount = 8;

    public const uint ModeNone = 0;
    public const uint ModeItem = 1;
    public const uint ModeHide = 2;

    public const uint FlagNone = 0;
    public const uint FlagApplyWhenEmpty = 1u << 0;
    public const uint FlagOverrideDye = 1u << 1;
    public const uint FlagClearDye = 1u << 2;
    public const uint FlagPreserveAnimSets = 1u << 3;
    public const uint FlagLocalPreview = 1u << 4;

    public const uint PublicFlagsMask = FlagApplyWhenEmpty | FlagClearDye | FlagPreserveAnimSets;
    public const uint SyncFlagsMask = FlagApplyWhenEmpty | FlagOverrideDye | FlagClearDye | FlagPreserveAnimSets;
    public const uint AllFlagsMask = SyncFlagsMask | FlagLocalPreview;

    public const int Ok = 0;
    public const int ErrInvalidArgument = 1;
    public const int ErrNotFound = 2;
    public const int ErrUnavailable = 3;
    public const int ErrWrongThread = 4;
    public const int ErrBufferTooSmall = 5;
    public const int ErrRevoked = 6;
    public const int ErrInternal = 7;

    [StructLayout(LayoutKind.Sequential)]
    public struct OverrideEntry
    {
        public uint Size;
        public uint EntityId;
        public uint Slot;
        public uint Mode;
        public uint ItemId;
        public uint DyeItemId;
        public uint Flags;
        public int Priority;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct StatusData
    {
        public uint Size;
        public uint EquipmentHookInstalled;
        public uint GliderHookInstalled;
        public uint ActiveEntities;
        public uint ActiveEntries;
        public fixed byte Detail[128];
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct Table
    {
        public ServiceHeader Header;
        public delegate* unmanaged[Cdecl]<ulong, OverrideEntry*, int> Set;
        public delegate* unmanaged[Cdecl]<ulong, OverrideEntry*, uint, int> SetBatch;
        public delegate* unmanaged[Cdecl]<ulong, uint, uint, uint, int> ClearSlot;
        public delegate* unmanaged[Cdecl]<ulong, uint, uint, int> ClearEntity;
        public delegate* unmanaged[Cdecl]<ulong, int> ClearOwner;
        public delegate* unmanaged[Cdecl]<uint, uint, OverrideEntry*, int> GetEffective;
        public delegate* unmanaged[Cdecl]<StatusData*, int> Status;
    }

    private static Table* _table;
    private static bool _looked;

    static VisualsNative() => ServiceCaps.WhenFound(Service, Reset);

    public static Table* T
    {
        get
        {
            if (!_looked)
            {
                _table = Services.Get<Table>(Service, Version);
                _looked = true;
            }
            return _table;
        }
    }

    public static void Reset()
    {
        _table = null;
        _looked = false;
    }

    public static bool TryStatus(out StatusData status)
    {
        status = new StatusData { Size = (uint)sizeof(StatusData) };
        var t = T;
        if (t == null || t->Status == null) return false;
        fixed (StatusData* p = &status)
            return t->Status(p) == Ok;
    }

    public static string DetailText(in StatusData status)
    {
        fixed (byte* p = status.Detail)
        {
            var len = 0;
            while (len < 128 && p[len] != 0) len++;
            return len == 0 ? "" : Encoding.UTF8.GetString(p, len);
        }
    }

    public static OverrideEntry ToNative(EntityId entity, VisualOverride entry, bool localPreview, string api)
    {
        if (entity.IsNone)
            throw new ArgumentException($"{api}: entity must not be EntityId.None", nameof(entity));
        if (!Enum.IsDefined(entry.Slot))
            throw new ArgumentException($"{api}: slot {(int)entry.Slot} is not a valid VisualSlot", nameof(entry));
        var rawPublicFlags = (uint)entry.Flags;
        if ((rawPublicFlags & ~PublicFlagsMask) != 0)
            throw new ArgumentException($"{api}: flags 0x{rawPublicFlags:x} contain unsupported VisualOverrideFlags bits", nameof(entry));

        if (entry.Hidden)
        {
            if (entry.Item is not null)
                throw new ArgumentException($"{api}: a hidden override cannot also specify an Item", nameof(entry));
            var flags = rawPublicFlags | (localPreview ? FlagLocalPreview : 0u);
            return new OverrideEntry
            {
                Size = (uint)sizeof(OverrideEntry),
                EntityId = entity.Value,
                Slot = (uint)entry.Slot,
                Mode = ModeHide,
                ItemId = 0,
                DyeItemId = 0,
                Flags = flags,
                Priority = entry.Priority,
            };
        }

        if (entry.Item is null)
        {
            return new OverrideEntry
            {
                Size = (uint)sizeof(OverrideEntry),
                EntityId = entity.Value,
                Slot = (uint)entry.Slot,
                Mode = ModeNone,
                ItemId = 0,
                DyeItemId = 0,
                Flags = localPreview ? FlagLocalPreview : 0u,
                Priority = 0,
            };
        }

        var item = entry.Item.Value;
        if (item.IsNone)
            throw new ArgumentException($"{api}: item must not be ItemId.None (use VisualOverride.Clear to remove an override)", nameof(entry));

        uint dyeId = 0;
        var nativeFlags = rawPublicFlags | (localPreview ? FlagLocalPreview : 0u);
        if (entry.Dye is { } dye)
        {
            if (dye.IsNone)
                throw new ArgumentException($"{api}: dye must not be ItemId.None (pass null to keep the worn dye or set VisualOverrideFlags.ClearDye)", nameof(entry));
            if ((rawPublicFlags & FlagClearDye) == 0)
            {
                dyeId = dye.Value;
                nativeFlags |= FlagOverrideDye;
            }
        }

        return new OverrideEntry
        {
            Size = (uint)sizeof(OverrideEntry),
            EntityId = entity.Value,
            Slot = (uint)entry.Slot,
            Mode = ModeItem,
            ItemId = item.Value,
            DyeItemId = dyeId,
            Flags = nativeFlags,
            Priority = entry.Priority,
        };
    }

    public static VisualOverride? FromNative(in OverrideEntry raw)
    {
        if (raw.Slot >= SlotCount) return null;
        var slot = (VisualSlot)raw.Slot;
        var publicFlags = (VisualOverrideFlags)(raw.Flags & PublicFlagsMask);
        return raw.Mode switch
        {
            ModeHide => new VisualOverride(slot, null, true, null, publicFlags, raw.Priority),
            ModeItem when raw.ItemId != 0 => new VisualOverride(
                slot,
                new ItemId(raw.ItemId),
                false,
                (raw.Flags & FlagOverrideDye) != 0 && raw.DyeItemId != 0 ? new ItemId(raw.DyeItemId) : null,
                publicFlags,
                raw.Priority),
            _ => null,
        };
    }
}
