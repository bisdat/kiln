// SPDX-License-Identifier: MIT
// kiln#244 (since 0.2.0-dev.32.37): a death container's tiers, by number instead of by raw loot node. A drop table's groups
// that carry loot tags (an enemy table's tier groups: game:lootcontainer_enemy_fogger_ranger has seven, scrap to celestium
// arrows) only drop when the random-loot table of the container's loot node carries one of their tags (docs/re/content.md
// 8.4c). Tier N is the drop table's N-th tagged group in the game's walk order (the order `drops` lists entries in); the
// node Kiln gives a container for it is the first (smallest) node of the world whose table carries a tag of that group and
// of no other tagged group of the table. Everything is read from the game's own resources through their reflection (no
// layouts in Kiln, no disk): the world's random-loot tables once, each drop table once.
using System.Buffers.Binary;

namespace Kiln;

internal static class LootTierTables
{
    /// <summary>One loot tag: its group index and id (LootTagInfo.groupIndex, tagId).</summary>
    internal readonly record struct Tag(byte Group, uint Id);

    /// <summary>The world's random-loot tables: each table's tags, and the scene loot nodes that use each one.</summary>
    internal sealed class WorldTables
    {
        /// <summary>The tags of each table.</summary>
        public readonly IReadOnlyList<Tag[]> Tables;
        // the nodes, sorted, with the table each uses (a node finds its table by binary search)
        private readonly uint[] _nodes;
        private readonly int[] _tableOf;
        // the smallest node of each table (0: none uses it)
        private readonly uint[] _first;

        public WorldTables(IReadOnlyList<Tag[]> tables, IEnumerable<(uint Node, int Table)> nodes)
        {
            Tables = tables;
            var list = nodes.Where(n => n.Table >= 0 && n.Table < tables.Count && n.Node != 0).ToArray();
            _nodes = list.Select(n => n.Node).ToArray();
            _tableOf = list.Select(n => n.Table).ToArray();
            Array.Sort(_nodes, _tableOf);
            _first = new uint[tables.Count];
            for (var i = 0; i < _nodes.Length; i++)
                if (_first[_tableOf[i]] == 0) _first[_tableOf[i]] = _nodes[i];
        }

        /// <summary>The table a node uses, or -1.</summary>
        public int TableOf(uint node)
        {
            var i = Array.BinarySearch(_nodes, node);
            return i >= 0 ? _tableOf[i] : -1;
        }

        /// <summary>The smallest node that uses the table, 0 for none.</summary>
        public uint FirstNode(int table) => table >= 0 && table < _first.Length ? _first[table] : 0;
    }

    /// <summary>A table picks a tagged group when it carries one of the group's tags (the game's own match: the node's
    /// table's tag of a group index stands in for the label table's).</summary>
    internal static bool Picks(Tag[] table, Tag[] group)
    {
        foreach (var g in group)
            foreach (var t in table)
                if (t == g) return true;
        return false;
    }

    /// <summary>The tier (1-based) a table picks among the drop table's tiers: the first tagged group it picks; 0 when it
    /// picks none.</summary>
    internal static int TierOf(IReadOnlyList<Tag[]> tiers, Tag[] table)
    {
        for (var i = 0; i < tiers.Count; i++)
            if (Picks(table, tiers[i])) return i + 1;
        return 0;
    }

    /// <summary>The node that picks tier <paramref name="tier"/> (1-based) of the drop table and no other of its tiers: the
    /// smallest such node of the world; 0 when no table of the world does.</summary>
    internal static uint NodeFor(IReadOnlyList<Tag[]> tiers, int tier, WorldTables world)
    {
        if (tier < 1 || tier > tiers.Count) return 0;
        uint best = 0;
        for (var t = 0; t < world.Tables.Count; t++)
        {
            var table = world.Tables[t];
            if (!Picks(table, tiers[tier - 1])) continue;
            var other = false;
            for (var i = 0; i < tiers.Count && !other; i++) other = i != tier - 1 && Picks(table, tiers[i]);
            if (other) continue;
            var n = world.FirstNode(t);
            if (n != 0 && (best == 0 || n < best)) best = n;
        }
        return best;
    }

    // ------------------------------------------------------------------------------------------- the game's data ----

    private static readonly object Gate = new();
    private static WorldTables? _world;
    private static bool _worldRead;
    private static readonly Dictionary<Guid, Tag[][]> ByTable = new();

    /// <summary>The world's random-loot tables (tests replace it; the game's resources otherwise, read once).</summary>
    internal static Func<WorldTables?> World { get; set; } = ReadWorld;

    /// <summary>The tiers of a drop table by its GUID (tests replace it; the game's resource otherwise, read once).</summary>
    internal static Func<Guid, Tag[][]?> TiersOfTable { get; set; } = ReadTiersCached;

    /// <summary>The tiers of the container's drop table (its DefaultInventory's), or null when it has none or Kiln cannot read
    /// it.</summary>
    internal static Tag[][]? TiersOf(EntityId container)
    {
        if (container.IsNone || LootContainerFill.Components.Read(container, LootContainerFill.DefaultComponent) is not { Length: >= 16 } d)
            return null;
        var guid = new Guid(d.AsSpan(0, 16));
        return guid == Guid.Empty ? null : TiersOfTable(guid);
    }

    /// <summary>Forgets what was read (tests).</summary>
    internal static void Clear()
    {
        lock (Gate)
        {
            _world = null;
            _worldRead = false;
            ByTable.Clear();
        }
    }

    private static Tag[][]? ReadTiersCached(Guid table)
    {
        lock (Gate)
        {
            if (ByTable.TryGetValue(table, out var known)) return known;
            var tiers = ReadTiers(table);
            if (tiers is not null) ByTable[table] = tiers;
            return tiers;
        }
    }

    private static WorldTables? ReadWorld()
    {
        lock (Gate)
        {
            if (_worldRead) return _world;
            _worldRead = true;
            try { _world = ReadWorldCore(); }
            catch (Exception e)
            {
                try { Backend.Current.Log(0, LogLevel.Warn, $"Kiln.Combat: the world's random-loot tables could not be read for loot tiers: {e.Message}"); }
                catch { }
                _world = null;
            }
            return _world;
        }
    }

    // keen::LootTagInfo {tagId u32, weight f32, groupIndex u8, guid}, by its reflection
    private sealed record TagLayout(int Size, int Id, int Group)
    {
        public static TagLayout? Of()
        {
            var t = GameTypes.Find("keen::LootTagInfo");
            if (t?.Field("tagId") is not { } id || t.Field("groupIndex") is not { } g) return null;
            return new TagLayout(t.Size, id.Offset, g.Offset);
        }

        public Tag[] Read(ReadOnlySpan<byte> d, int at)
        {
            if (!GameTextData.BlobArray(d, at, Size, out var s, out var n) || n > 256) return [];
            var tags = new Tag[n];
            for (var i = 0; i < n; i++)
            {
                var e = s + i * Size;
                tags[i] = new Tag(d[e + Group], BinaryPrimitives.ReadUInt32LittleEndian(d[(e + Id)..]));
            }
            return tags;
        }
    }

    private static WorldTables? ReadWorldCore()
    {
        if (!ReflectedResources.Available || TagLayout.Of() is not { } tag) return null;
        var scene = GameTypes.Find("keen::SceneRandomLootResource");
        var settings = GameTypes.Find("keen::LootSettingsResource");
        var user = GameTypes.Find("keen::LootContainerResource");
        if (scene?.Field("lootSettings") is not { } ls || scene.Field("lootContainer") is not { } lc || settings?.Field("tags") is not { } tags ||
            user?.Field("nodeId") is not { } nodeId || user.Field("lootSettingsIndex") is not { } index)
            return null;
        var tables = new List<Tag[]>();
        var nodes = new List<(uint, int)>();
        foreach (var r in ReflectedResources.All(scene))
        {
            var d = r.Bytes.AsSpan();
            if (!GameTextData.BlobArray(d, ls.Offset, settings.Size, out var s, out var n) ||
                !GameTextData.BlobArray(d, lc.Offset, user.Size, out var us, out var un))
                continue;
            var first = tables.Count;
            for (var i = 0; i < n; i++) tables.Add(tag.Read(d, s + i * settings.Size + tags.Offset));
            for (var i = 0; i < un; i++)
            {
                var e = us + i * user.Size;
                var at = BinaryPrimitives.ReadUInt32LittleEndian(d[(e + index.Offset)..]);
                if (at < n) nodes.Add((BinaryPrimitives.ReadUInt32LittleEndian(d[(e + nodeId.Offset)..]), first + (int)at));
            }
        }
        return tables.Count == 0 ? null : new WorldTables(tables, nodes);
    }

    // keen::ecs::DefaultInventoryResource {rootGroup}: each group {isSelector, stacks, groups, lootLabels {labels, ...}}; the
    // tagged groups in walk order (a group, then its groups)
    private static Tag[][]? ReadTiers(Guid table)
    {
        if (!ReflectedResources.Available || TagLayout.Of() is not { } tag) return null;
        var res = GameTypes.Find("keen::ecs::DefaultInventoryResource");
        var group = GameTypes.Find("keen::ecs::DefaultInventoryGroupResource");
        var labels = GameTypes.Find("keen::ItemLabelGroupResource");
        if (res?.Field("rootGroup") is not { } root || group?.Field("groups") is not { } groups || group.Field("lootLabels") is not { } lootLabels ||
            labels?.Field("labels") is not { } lab)
            return null;
        if (ReflectedResources.Get(table, res) is not { } r) return null;
        var d = r.Bytes;
        var tiers = new List<Tag[]>();
        void Walk(int at, int depth)
        {
            if (depth > 16 || tiers.Count > 64) return;
            var t = tag.Read(d, at + lootLabels.Offset + lab.Offset);
            if (t.Length > 0) tiers.Add(t);
            if (!GameTextData.BlobArray(d, at + groups.Offset, group.Size, out var s, out var n) || n > 256) return;
            for (var i = 0; i < n; i++) Walk(s + i * group.Size, depth + 1);
        }
        Walk(root.Offset, 0);
        return tiers.ToArray();
    }
}
