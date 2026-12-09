// SPDX-License-Identifier: MIT
// Compact binary protocol for the internal kiln:visuals v1 replication channel (Server -> Client).
// Every decode validates lengths, version, flags, slots, modes, and bounds before returning so malformed,
// truncated, or oversized frames never throw unhandled exceptions or leave partial state.
using System.Buffers.Binary;

namespace Kiln;

internal readonly record struct VisualsWireSlot(byte Slot, byte Mode, byte SyncFlags, uint ItemId, uint DyeItemId);

internal readonly record struct VisualsWireEntity(uint EntityId, byte SlotMask, VisualsWireSlot[] Slots);

internal readonly record struct VisualsWireChange(uint EntityId, byte Slot, byte Mode, byte SyncFlags, uint ItemId, uint DyeItemId);

internal static class VisualsWire
{
    public const string ChannelName = "kiln:visuals";
    public const string ChannelVersion = "1";

    public const ushort MsgSnapshot = 1;
    public const ushort MsgDelta = 2;
    public const ushort MsgClearEntity = 3;

    public const byte FormatVersion = 1;
    public const byte SnapshotFlagReset = 1;

    public const int MaxMessageBytes = 64 * 1024;
    public const int MaxEntitiesPerMessage = 512;
    public const int MaxChangesPerDelta = 512;
    public const int HeaderBytes = 4;

    private const int MaxSlotBytes = 2 + 4 + 4; // mode(1) + flags(1) + itemId(4) + dyeItemId(4)
    private const int MaxEntityBytes = 4 + 1 + VisualsNative.SlotCount * MaxSlotBytes;
    private const int MaxChangeBytes = 4 + 1 + 1 + 1 + 4 + 4;

    /// <summary>Static 4-byte empty reset snapshot (zero allocations when a client joins with no overrides active).</summary>
    public static readonly byte[] EmptyResetSnapshot = [FormatVersion, SnapshotFlagReset, 0, 0];

    /// <summary>True when the message body ends at <paramref name="end"/> or only kiln.net's 4-byte zero padding follows.</summary>
    public static bool EndsAt(ReadOnlySpan<byte> body, int end)
    {
        if (end < 0 || end > body.Length) return false;
        if (end == body.Length) return true;
        return body.Length % 4 == 0 && body.Length - end <= 3 && body[end..].IndexOfAnyExcept((byte)0) < 0;
    }

    private static int Padded(int limit) => (limit + 3) & ~3;

    private static int SlotPayloadBytes(byte mode, byte flags)
    {
        if (mode == VisualsNative.ModeHide) return 2;
        if (mode == VisualsNative.ModeItem) return (flags & VisualsNative.FlagOverrideDye) != 0 ? 10 : 6;
        return 2;
    }

    private static int ChangePayloadBytes(byte mode, byte flags)
    {
        if (mode == VisualsNative.ModeNone || mode == VisualsNative.ModeHide) return 7;
        return (flags & VisualsNative.FlagOverrideDye) != 0 ? 15 : 11;
    }

    private static bool ValidSyncFlags(byte mode, byte flags)
    {
        if ((flags & ~VisualsNative.SyncFlagsMask) != 0) return false;
        if (mode == VisualsNative.ModeNone) return flags == 0;
        if (mode == VisualsNative.ModeHide) return (flags & VisualsNative.FlagOverrideDye) == 0;
        if (mode == VisualsNative.ModeItem)
        {
            if ((flags & VisualsNative.FlagClearDye) != 0 && (flags & VisualsNative.FlagOverrideDye) != 0) return false;
            return true;
        }
        return false;
    }

    // ---- Encoding ----

    public static List<byte[]> EncodeSnapshotChunks(IReadOnlyList<VisualsWireEntity> entities, int maxMessageBytes = MaxMessageBytes)
    {
        var limit = Math.Clamp(maxMessageBytes, HeaderBytes + MaxEntityBytes, MaxMessageBytes);
        var chunks = new List<byte[]>(1);
        if (entities.Count == 0)
        {
            chunks.Add(EmptyResetSnapshot);
            return chunks;
        }

        var index = 0;
        var first = true;
        while (index < entities.Count)
        {
            var start = index;
            var bytes = HeaderBytes;
            var count = 0;
            while (index < entities.Count && count < MaxEntitiesPerMessage)
            {
                var e = entities[index];
                var entitySize = 5;
                for (var i = 0; i < e.Slots.Length; i++)
                    entitySize += SlotPayloadBytes(e.Slots[i].Mode, e.Slots[i].SyncFlags);
                if (count > 0 && bytes + entitySize > limit) break;
                bytes += entitySize;
                count++;
                index++;
            }

            var buf = new byte[bytes];
            buf[0] = FormatVersion;
            buf[1] = first ? SnapshotFlagReset : (byte)0;
            BinaryPrimitives.WriteUInt16LittleEndian(buf.AsSpan(2, 2), (ushort)count);
            var at = HeaderBytes;
            for (var i = start; i < start + count; i++)
            {
                var e = entities[i];
                BinaryPrimitives.WriteUInt32LittleEndian(buf.AsSpan(at, 4), e.EntityId);
                at += 4;
                buf[at++] = e.SlotMask;
                for (var s = 0; s < e.Slots.Length; s++)
                {
                    var slot = e.Slots[s];
                    buf[at++] = slot.Mode;
                    buf[at++] = slot.SyncFlags;
                    if (slot.Mode == VisualsNative.ModeItem)
                    {
                        BinaryPrimitives.WriteUInt32LittleEndian(buf.AsSpan(at, 4), slot.ItemId);
                        at += 4;
                        if ((slot.SyncFlags & VisualsNative.FlagOverrideDye) != 0)
                        {
                            BinaryPrimitives.WriteUInt32LittleEndian(buf.AsSpan(at, 4), slot.DyeItemId);
                            at += 4;
                        }
                    }
                }
            }
            chunks.Add(buf);
            first = false;
        }
        return chunks;
    }

    public static List<byte[]> EncodeDeltaChunks(IReadOnlyList<VisualsWireChange> changes, int maxMessageBytes = MaxMessageBytes)
    {
        var limit = Math.Clamp(maxMessageBytes, HeaderBytes + MaxChangeBytes, MaxMessageBytes);
        var chunks = new List<byte[]>(1);
        if (changes.Count == 0) return chunks;

        var index = 0;
        while (index < changes.Count)
        {
            var start = index;
            var bytes = HeaderBytes;
            var count = 0;
            while (index < changes.Count && count < MaxChangesPerDelta)
            {
                var c = changes[index];
                var size = ChangePayloadBytes(c.Mode, c.SyncFlags);
                if (count > 0 && bytes + size > limit) break;
                bytes += size;
                count++;
                index++;
            }

            var buf = new byte[bytes];
            buf[0] = FormatVersion;
            buf[1] = 0;
            BinaryPrimitives.WriteUInt16LittleEndian(buf.AsSpan(2, 2), (ushort)count);
            var at = HeaderBytes;
            for (var i = start; i < start + count; i++)
            {
                var c = changes[i];
                BinaryPrimitives.WriteUInt32LittleEndian(buf.AsSpan(at, 4), c.EntityId);
                at += 4;
                buf[at++] = c.Slot;
                buf[at++] = c.Mode;
                buf[at++] = c.SyncFlags;
                if (c.Mode == VisualsNative.ModeItem)
                {
                    BinaryPrimitives.WriteUInt32LittleEndian(buf.AsSpan(at, 4), c.ItemId);
                    at += 4;
                    if ((c.SyncFlags & VisualsNative.FlagOverrideDye) != 0)
                    {
                        BinaryPrimitives.WriteUInt32LittleEndian(buf.AsSpan(at, 4), c.DyeItemId);
                        at += 4;
                    }
                }
            }
            chunks.Add(buf);
        }
        return chunks;
    }

    public static List<byte[]> EncodeClearEntityChunks(ReadOnlySpan<uint> entityIds, int maxMessageBytes = MaxMessageBytes)
    {
        var limit = Math.Clamp(maxMessageBytes, HeaderBytes + 4, MaxMessageBytes);
        var maxPerChunk = Math.Min(MaxEntitiesPerMessage, (limit - HeaderBytes) / 4);
        var chunks = new List<byte[]>(1);
        if (entityIds.IsEmpty) return chunks;

        var index = 0;
        while (index < entityIds.Length)
        {
            var count = Math.Min(maxPerChunk, entityIds.Length - index);
            var buf = new byte[HeaderBytes + count * 4];
            buf[0] = FormatVersion;
            buf[1] = 0;
            BinaryPrimitives.WriteUInt16LittleEndian(buf.AsSpan(2, 2), (ushort)count);
            var at = HeaderBytes;
            for (var i = 0; i < count; i++)
            {
                BinaryPrimitives.WriteUInt32LittleEndian(buf.AsSpan(at, 4), entityIds[index + i]);
                at += 4;
            }
            chunks.Add(buf);
            index += count;
        }
        return chunks;
    }

    // ---- Hardened Decoding (atomic validation before allocation / apply) ----

    public static bool TryDecodeSnapshot(ReadOnlySpan<byte> body, int maxMessageBytes, out bool reset,
        out List<VisualsNative.OverrideEntry>? entries)
    {
        reset = false;
        entries = null;
        var limit = Math.Min(maxMessageBytes, MaxMessageBytes);
        if (body.Length < HeaderBytes || body.Length > Padded(limit)) return false;
        if (body[0] != FormatVersion) return false;
        var flags = body[1];
        if ((flags & ~SnapshotFlagReset) != 0) return false;
        var entityCount = BinaryPrimitives.ReadUInt16LittleEndian(body.Slice(2, 2));
        if (entityCount > MaxEntitiesPerMessage) return false;

        reset = (flags & SnapshotFlagReset) != 0;
        if (entityCount == 0)
            return reset && EndsAt(body, HeaderBytes);

        // Pass 1: validate every byte and count total slot entries without allocating on bad frames.
        var at = HeaderBytes;
        var totalSlots = 0;
        for (var e = 0; e < entityCount; e++)
        {
            if (body.Length - at < 5) return false;
            var entityId = BinaryPrimitives.ReadUInt32LittleEndian(body.Slice(at, 4));
            at += 4;
            var mask = body[at++];
            if (entityId == 0 || mask == 0) return false;

            for (var slot = 0; slot < VisualsNative.SlotCount; slot++)
            {
                if ((mask & (1 << slot)) == 0) continue;
                if (body.Length - at < 2) return false;
                var mode = body[at++];
                var sFlags = body[at++];
                if (mode is not ((byte)VisualsNative.ModeItem or (byte)VisualsNative.ModeHide)) return false;
                if (!ValidSyncFlags(mode, sFlags)) return false;
                if (mode == VisualsNative.ModeItem)
                {
                    if (body.Length - at < 4) return false;
                    var itemId = BinaryPrimitives.ReadUInt32LittleEndian(body.Slice(at, 4));
                    at += 4;
                    if (itemId == 0) return false;
                    if ((sFlags & VisualsNative.FlagOverrideDye) != 0)
                    {
                        if (body.Length - at < 4) return false;
                        var dyeId = BinaryPrimitives.ReadUInt32LittleEndian(body.Slice(at, 4));
                        at += 4;
                        if (dyeId == 0) return false;
                    }
                }
                totalSlots++;
            }
        }
        if (!EndsAt(body, at)) return false;

        // Pass 2: materialize validated entries (check duplicate entity ids in the same frame).
        var seen = new HashSet<uint>(entityCount);
        var list = new List<VisualsNative.OverrideEntry>(totalSlots);
        at = HeaderBytes;
        for (var e = 0; e < entityCount; e++)
        {
            var entityId = BinaryPrimitives.ReadUInt32LittleEndian(body.Slice(at, 4));
            at += 4;
            if (!seen.Add(entityId)) return false;
            var mask = body[at++];
            for (var slot = 0; slot < VisualsNative.SlotCount; slot++)
            {
                if ((mask & (1 << slot)) == 0) continue;
                var mode = body[at++];
                var sFlags = body[at++];
                uint itemId = 0;
                uint dyeId = 0;
                if (mode == VisualsNative.ModeItem)
                {
                    itemId = BinaryPrimitives.ReadUInt32LittleEndian(body.Slice(at, 4));
                    at += 4;
                    if ((sFlags & VisualsNative.FlagOverrideDye) != 0)
                    {
                        dyeId = BinaryPrimitives.ReadUInt32LittleEndian(body.Slice(at, 4));
                        at += 4;
                    }
                }
                unsafe
                {
                    list.Add(new VisualsNative.OverrideEntry
                    {
                        Size = (uint)sizeof(VisualsNative.OverrideEntry),
                        EntityId = entityId,
                        Slot = (uint)slot,
                        Mode = mode,
                        ItemId = itemId,
                        DyeItemId = dyeId,
                        Flags = sFlags,
                        Priority = 0,
                    });
                }
            }
        }

        entries = list;
        return true;
    }

    public static bool TryDecodeDelta(ReadOnlySpan<byte> body, int maxMessageBytes, out List<VisualsNative.OverrideEntry>? entries)
    {
        entries = null;
        var limit = Math.Min(maxMessageBytes, MaxMessageBytes);
        if (body.Length < HeaderBytes || body.Length > Padded(limit)) return false;
        if (body[0] != FormatVersion || body[1] != 0) return false;
        var count = BinaryPrimitives.ReadUInt16LittleEndian(body.Slice(2, 2));
        if (count == 0 || count > MaxChangesPerDelta) return false;

        // Pass 1: validate every record before allocating.
        var at = HeaderBytes;
        for (var i = 0; i < count; i++)
        {
            if (body.Length - at < 7) return false;
            var entityId = BinaryPrimitives.ReadUInt32LittleEndian(body.Slice(at, 4));
            at += 4;
            var slot = body[at++];
            var mode = body[at++];
            var sFlags = body[at++];
            if (entityId == 0 || slot >= VisualsNative.SlotCount || mode > VisualsNative.ModeHide) return false;
            if (!ValidSyncFlags(mode, sFlags)) return false;
            if (mode == VisualsNative.ModeItem)
            {
                if (body.Length - at < 4) return false;
                var itemId = BinaryPrimitives.ReadUInt32LittleEndian(body.Slice(at, 4));
                at += 4;
                if (itemId == 0) return false;
                if ((sFlags & VisualsNative.FlagOverrideDye) != 0)
                {
                    if (body.Length - at < 4) return false;
                    var dyeId = BinaryPrimitives.ReadUInt32LittleEndian(body.Slice(at, 4));
                    at += 4;
                    if (dyeId == 0) return false;
                }
            }
        }
        if (!EndsAt(body, at)) return false;

        // Pass 2: materialize.
        var list = new List<VisualsNative.OverrideEntry>(count);
        at = HeaderBytes;
        for (var i = 0; i < count; i++)
        {
            var entityId = BinaryPrimitives.ReadUInt32LittleEndian(body.Slice(at, 4));
            at += 4;
            var slot = body[at++];
            var mode = body[at++];
            var sFlags = body[at++];
            uint itemId = 0;
            uint dyeId = 0;
            if (mode == VisualsNative.ModeItem)
            {
                itemId = BinaryPrimitives.ReadUInt32LittleEndian(body.Slice(at, 4));
                at += 4;
                if ((sFlags & VisualsNative.FlagOverrideDye) != 0)
                {
                    dyeId = BinaryPrimitives.ReadUInt32LittleEndian(body.Slice(at, 4));
                    at += 4;
                }
            }
            unsafe
            {
                list.Add(new VisualsNative.OverrideEntry
                {
                    Size = (uint)sizeof(VisualsNative.OverrideEntry),
                    EntityId = entityId,
                    Slot = slot,
                    Mode = mode,
                    ItemId = itemId,
                    DyeItemId = dyeId,
                    Flags = sFlags,
                    Priority = 0,
                });
            }
        }
        entries = list;
        return true;
    }

    public static bool TryDecodeClearEntity(ReadOnlySpan<byte> body, int maxMessageBytes, out uint[]? entityIds)
    {
        entityIds = null;
        var limit = Math.Min(maxMessageBytes, MaxMessageBytes);
        if (body.Length < HeaderBytes || body.Length > Padded(limit)) return false;
        if (body[0] != FormatVersion || body[1] != 0) return false;
        var count = BinaryPrimitives.ReadUInt16LittleEndian(body.Slice(2, 2));
        if (count == 0 || count > MaxEntitiesPerMessage) return false;

        var end = HeaderBytes + count * 4;
        if (!EndsAt(body, end)) return false;

        for (var i = 0; i < count; i++)
        {
            if (BinaryPrimitives.ReadUInt32LittleEndian(body.Slice(HeaderBytes + i * 4, 4)) == 0)
                return false;
        }

        var ids = new uint[count];
        for (var i = 0; i < count; i++)
            ids[i] = BinaryPrimitives.ReadUInt32LittleEndian(body.Slice(HeaderBytes + i * 4, 4));
        entityIds = ids;
        return true;
    }
}
