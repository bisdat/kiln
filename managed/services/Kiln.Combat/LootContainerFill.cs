// SPDX-License-Identifier: MIT
// What a loot container fills from (kiln#244, docs/re/content.md section 8.4c): its Level (the item level of its fixed
// drop-table stacks, and where its random roll starts) and its scene loot node (the random-loot table whose loot tags pick
// the drop table's tagged groups, such as an enemy table's seven tier groups). The game reads both from the container when
// it fills: a container with DefaultInventory.keepOnRandomLoot fills when a player first opens it (random_loot_on_interaction),
// the others when they appear (default_inventory). EntityDropsEvent and CreatureRef.Loot change them before that.
using System.Buffers.Binary;

namespace Kiln;

/// <summary>Reads and stores a container's component bytes (the game's world; a fake in tests).</summary>
internal interface ILootComponents
{
    /// <summary>A copy of the entity's component, or null when it has none.</summary>
    byte[]? Read(EntityId entity, string component);

    /// <summary>Stores <paramref name="bytes"/> at <paramref name="offset"/> of the entity's component. False when it has
    /// none or they do not fit.</summary>
    bool Write(EntityId entity, string component, int offset, ReadOnlySpan<byte> bytes);
}

internal static class LootContainerFill
{
    /// <summary>The game's world (Kiln.World, tick thread); tests put a fake here.</summary>
    internal static ILootComponents Components { get; set; } = new WorldLootComponents();

    // Layouts: reflection of every supported build (server 41bef056, f0d824be, d6037fd6, 3eda8e4e and their clients).
    // keen::ecs::Level (UInt32Attribute, 16 B): storageOffset u16 +4, flags +6 (bit 0: initialized), dataStorage[2] +8
    // (current, max; the game reads base + storageOffset). RandomLootContainer (12 B): spawnedLootVersion +0, parentNodeId +4,
    // defaultLabelsId +8. SceneLootNodeId (4 B): id +0. DefaultInventory (20 B): keepOnRandomLoot and applied, read by name below.
    internal const string LevelComponent = "Level";
    internal const string NodeComponent = "SceneLootNodeId";
    internal const string RandomComponent = "RandomLootContainer";
    internal const string DefaultComponent = "DefaultInventory";
    private const int RandomParentNode = 4;
    // DefaultInventory's keepOnRandomLoot and applied by name from the running build (kiln.types; 0x10 and 0x11 on every
    // supported build): a build without them reads as a container without a DefaultInventory (Filled = its random roll)
    private static (int Keep, int Applied)? _defaultFields;
    private static bool _defaultResolved;

    /// <summary>Where keepOnRandomLoot and applied are in DefaultInventory (kiln.types by name), or null when this build's
    /// reflection does not have them. Tests set it.</summary>
    internal static (int Keep, int Applied)? DefaultFields
    {
        get
        {
            if (!_defaultResolved)
            {
                _defaultFields = GameTypes.Find("keen::ecs::DefaultInventory") is { } t
                    && t.Field("keepOnRandomLoot") is { } keep && t.Field("applied") is { } applied
                    ? (keep.Offset, applied.Offset) : null;
                _defaultResolved = true;
            }
            return _defaultFields;
        }
        set { _defaultFields = value; _defaultResolved = true; }
    }

    /// <summary>Resolves <see cref="DefaultFields"/> from kiln.types again at the next use (tests).</summary>
    internal static void ResetDefaultFields() { _defaultFields = null; _defaultResolved = false; }
    private const int LevelFlags = 6;

    /// <summary>Where the level's current value is in the component (its storage offset; 8 before the game set it).</summary>
    private static int LevelAt(byte[] level)
    {
        var off = BinaryPrimitives.ReadUInt16LittleEndian(level.AsSpan(4));
        return off == 0 || off + 8 > level.Length ? 8 : off;
    }

    /// <summary>The container's Level bytes when the game has initialized it (flags bit 0: the fill reads only such a level,
    /// and level_init would overwrite an earlier store), else null.</summary>
    private static byte[]? LevelBytes(EntityId container)
    {
        var b = container.IsNone ? null : Components.Read(container, LevelComponent);
        return b is { Length: >= 16 } && (b[LevelFlags] & 1) != 0 ? b : null;
    }

    /// <summary>The container's level (its Level component), 0 when it has none (or the game has not set it yet).</summary>
    internal static int Level(EntityId container) =>
        LevelBytes(container) is { } b ? (int)Math.Min(BinaryPrimitives.ReadUInt32LittleEndian(b.AsSpan(LevelAt(b))), int.MaxValue) : 0;

    /// <summary>Sets the container's level, clamped to 1 and to its level maximum (when it has one). False when it has no
    /// Level component (or the game has not set it yet).</summary>
    internal static bool SetLevel(EntityId container, int level)
    {
        if (LevelBytes(container) is not { } b) return false;
        var at = LevelAt(b);
        var max = BinaryPrimitives.ReadUInt32LittleEndian(b.AsSpan(at + 4));
        var v = (uint)Math.Max(level, 1);
        if (max != 0 && v > max) v = max;
        Span<byte> bytes = stackalloc byte[4];
        BinaryPrimitives.WriteUInt32LittleEndian(bytes, v);
        return Components.Write(container, LevelComponent, at, bytes);
    }

    /// <summary>The scene loot node the container rolls with: its SceneLootNodeId when it has one (the game prefers it),
    /// else RandomLootContainer.parentNodeId; 0 when it has neither (or no node).</summary>
    internal static uint Node(EntityId container)
    {
        if (container.IsNone) return 0;
        if (Components.Read(container, NodeComponent) is { Length: >= 4 } n) return BinaryPrimitives.ReadUInt32LittleEndian(n);
        if (Components.Read(container, RandomComponent) is { Length: >= 12 } r) return BinaryPrimitives.ReadUInt32LittleEndian(r.AsSpan(RandomParentNode));
        return 0;
    }

    /// <summary>Sets the node the container rolls with, where the game reads it (SceneLootNodeId when the container has one,
    /// else RandomLootContainer.parentNodeId). False when it has neither.</summary>
    internal static bool SetNode(EntityId container, uint node)
    {
        if (container.IsNone) return false;
        Span<byte> bytes = stackalloc byte[4];
        BinaryPrimitives.WriteUInt32LittleEndian(bytes, node);
        if (Components.Read(container, NodeComponent) is { Length: >= 4 }) return Components.Write(container, NodeComponent, 0, bytes);
        if (Components.Read(container, RandomComponent) is { Length: >= 12 }) return Components.Write(container, RandomComponent, RandomParentNode, bytes);
        return false;
    }

    /// <summary>The container has filled, or fills without waiting for a player. With a DefaultInventory that keeps it for
    /// the first open (keepOnRandomLoot), its random loot was rolled (RandomLootContainer.spawnedLootVersion: the lab shows
    /// DefaultInventory.applied already set before that open, kiln#244); without keepOnRandomLoot, default_inventory filled it
    /// as it appeared; with no DefaultInventory, its random loot was rolled.</summary>
    internal static bool Filled(EntityId container)
    {
        if (container.IsNone) return false;
        var r = Components.Read(container, RandomComponent);
        var rolled = r is { Length: >= 4 } && BinaryPrimitives.ReadUInt32LittleEndian(r) != 0;
        if (DefaultFields is var (keep, applied) && Components.Read(container, DefaultComponent) is { } d
            && d.Length > Math.Max(keep, applied))
            return d[keep] == 0 || (r is { Length: >= 4 } ? rolled : d[applied] != 0);
        return rolled;
    }

    private sealed class WorldLootComponents : ILootComponents
    {
        public byte[]? Read(EntityId entity, string component) => World.ReadBytes(entity, component);

        // A raw store: the game reads these when the container fills (a later step) and never saves them (enemy loot
        // containers are DoNotSave); nothing a client draws depends on them.
        public bool Write(EntityId entity, string component, int offset, ReadOnlySpan<byte> bytes) => bytes.Length switch
        {
            4 => World.WriteRaw(entity, component, offset, BinaryPrimitives.ReadUInt32LittleEndian(bytes)),
            _ => throw new ArgumentException("4-byte stores only", nameof(bytes)),
        };
    }
}
