// SPDX-License-Identifier: MIT
// kiln#244: what a loot container fills with (LootContainerFill over a fake world, in the game's layouts: docs/re/content.md
// 8.4c), EntityDropsEvent's LootLevel / LootNode / Filled, and CreatureRef.Loot.Level / .Node's per-mod layers (DeathLoot)
// put on the containers a creature drops.
using System.Buffers.Binary;
using Kiln;
using Xunit;

namespace Kiln.CreaturesTests;

[Collection("DeathLoot")]
public sealed class DeathLootTests : IDisposable
{
    private sealed class FakeWorld : ILootComponents
    {
        public readonly Dictionary<(uint, string), byte[]> Parts = [];
        public readonly HashSet<uint> Gone = [];

        public byte[]? Read(EntityId entity, string component) =>
            Parts.TryGetValue((entity.Value, component), out var b) ? (byte[])b.Clone() : null;

        public bool Write(EntityId entity, string component, int offset, ReadOnlySpan<byte> bytes)
        {
            if (!Parts.TryGetValue((entity.Value, component), out var b) || offset + bytes.Length > b.Length) return false;
            bytes.CopyTo(b.AsSpan(offset));
            return true;
        }

        // keen::ecs::Level as the game keeps it once level_init ran: storageOffset 8, initialized, current and max
        public void Level(uint e, uint current, uint max, ushort storageOffset = 8)
        {
            var b = new byte[16];
            BinaryPrimitives.WriteUInt16LittleEndian(b.AsSpan(4), storageOffset);
            b[6] = 1;
            BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(8), current);
            BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(12), max);
            Parts[(e, "Level")] = b;
        }

        public void Random(uint e, uint version, uint parentNode, uint labels)
        {
            var b = new byte[12];
            BinaryPrimitives.WriteUInt32LittleEndian(b, version);
            BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(4), parentNode);
            BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(8), labels);
            Parts[(e, "RandomLootContainer")] = b;
        }

        public void SceneNode(uint e, uint node) => Parts[(e, "SceneLootNodeId")] = BitConverter.GetBytes(node);

        public void Default(uint e, bool keepOnRandomLoot, bool applied)
        {
            var b = new byte[20];
            b[0x10] = keepOnRandomLoot ? (byte)1 : (byte)0;
            b[0x11] = applied ? (byte)1 : (byte)0;
            Parts[(e, "DefaultInventory")] = b;
        }

        public uint U32(uint e, string component, int offset) => BinaryPrimitives.ReadUInt32LittleEndian(Parts[(e, component)].AsSpan(offset));
    }

    private readonly FakeWorld _w = new();
    private readonly ILootComponents _was = LootContainerFill.Components;
    private readonly Func<EntityId, bool> _wasExists = DeathLoot.Exists;
    private readonly Action<bool> _wasListen = DeathLoot.Listen;
    private readonly List<bool> _listen = [];

    public DeathLootTests()
    {
        LootContainerFill.Components = _w;
        DeathLoot.Exists = e => !_w.Gone.Contains(e.Value);
        DeathLoot.Listen = on => _listen.Add(on);
        DeathLoot.Clear();
    }

    public void Dispose()
    {
        DeathLoot.Clear();
        LootContainerFill.Components = _was;
        DeathLoot.Exists = _wasExists;
        DeathLoot.Listen = _wasListen;
    }

    private const uint Creature = 2542, Container = 2558, Killer = 2543;
    private const ulong ModA = 0x10, ModB = 0x20;

    private static EntityDropsEvent Drops(uint victim = Creature, uint container = Container) =>
        new(new CombatNative.Event { Kind = CombatNative.Drops, Target = victim, Part = container, Attacker = Killer, Step = 99 });

    // ---- the container's fill inputs ----

    [Fact]
    public void Level_reads_and_sets_the_current_value_kept_to_1_and_the_maximum()
    {
        _w.Level(Container, 5, 100);
        var ev = Drops();
        Assert.Equal(5, ev.LootLevel);
        ev.LootLevel = 50;
        Assert.Equal(50u, _w.U32(Container, "Level", 8));
        Assert.Equal(100u, _w.U32(Container, "Level", 12));  // the maximum is left alone
        ev.LootLevel = 500;
        Assert.Equal(100, ev.LootLevel);
        ev.LootLevel = -3;
        Assert.Equal(1, ev.LootLevel);
    }

    [Fact]
    public void Level_follows_the_storage_offset_and_a_container_without_one_ignores_it()
    {
        // a storage offset the game set elsewhere is where it reads (base + storageOffset): so is Kiln
        var b = new byte[24];
        BinaryPrimitives.WriteUInt16LittleEndian(b.AsSpan(4), 16);
        BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(16), 7);
        BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(20), 60);
        _w.Parts[(Container, "Level")] = b;
        Assert.Equal(7, LootContainerFill.Level(new EntityId(Container)));
        Assert.True(LootContainerFill.SetLevel(new EntityId(Container), 40));
        Assert.Equal(40u, _w.U32(Container, "Level", 16));
        Assert.Equal(0u, _w.U32(Container, "Level", 8));

        var bare = Drops(container: 3000);
        Assert.Equal(0, bare.LootLevel);
        bare.LootLevel = 50;
        Assert.Equal(0, bare.LootLevel);
        Assert.False(LootContainerFill.SetLevel(new EntityId(3000), 50));
    }

    [Fact]
    public void Node_is_the_scene_node_when_there_is_one_else_the_parent_node()
    {
        _w.Random(Container, 0, 0x1234, 0x80943338);
        var ev = Drops();
        Assert.Equal(0x1234u, ev.LootNode);
        ev.LootNode = 0xabcd;
        Assert.Equal(0xabcdu, _w.U32(Container, "RandomLootContainer", 4));
        Assert.Equal(0x80943338u, _w.U32(Container, "RandomLootContainer", 8));  // the labels stay

        // with a SceneLootNodeId the game reads that one first: Kiln writes it, not the parent node
        _w.SceneNode(Container, 0x777);
        Assert.Equal(0x777u, ev.LootNode);
        ev.LootNode = 0x999;
        Assert.Equal(0x999u, _w.U32(Container, "SceneLootNodeId", 0));
        Assert.Equal(0xabcdu, _w.U32(Container, "RandomLootContainer", 4));

        Assert.Equal(0u, Drops(container: 3000).LootNode);
        Assert.False(LootContainerFill.SetNode(new EntityId(3000), 5));
    }

    [Fact]
    public void Filled_is_the_default_inventory_applied_else_a_rolled_random_loot()
    {
        _w.Default(Container, keepOnRandomLoot: true, applied: false);
        _w.Random(Container, 0, 1, 2);
        Assert.False(Drops().Filled);
        _w.Default(Container, keepOnRandomLoot: true, applied: true);
        Assert.True(Drops().Filled);

        _w.Random(3001, 0, 1, 2);
        Assert.False(Drops(container: 3001).Filled);
        _w.Random(3001, 3, 1, 2);
        Assert.True(Drops(container: 3001).Filled);
        Assert.False(Drops(container: 3002).Filled);
    }

    // ---- CreatureRef.Loot's layers ----

    [Fact]
    public void Newest_layer_wins_per_field_and_dropping_it_brings_the_older_back()
    {
        var c = new EntityId(Creature);
        Assert.Null(DeathLoot.Level(c));
        Assert.True(DeathLoot.SetLevel(ModA, c, 30));
        Assert.True(DeathLoot.SetNode(ModA, c, 0x11));
        Assert.True(DeathLoot.SetLevel(ModB, c, 50));
        Assert.False(DeathLoot.SetLevel(ModB, c, 50));  // the same value: no change
        Assert.Equal(50, DeathLoot.Level(c));
        Assert.Equal(0x11u, DeathLoot.Node(c));       // B set no node: A's stays

        Assert.True(DeathLoot.SetLevel(ModB, c, null));
        Assert.Equal(30, DeathLoot.Level(c));
        Assert.True(DeathLoot.SetLevel(ModA, c, 35));   // A sets again: newest
        Assert.True(DeathLoot.SetLevel(ModB, c, 50));
        Assert.Equal(50, DeathLoot.Level(c));

        Assert.Equal(1, DeathLoot.Drop(ModB, c));
        Assert.Equal(35, DeathLoot.Level(c));
        Assert.Equal(2, DeathLoot.Drop(ModA, c));
        Assert.Null(DeathLoot.Level(c));
        Assert.Null(DeathLoot.Node(c));
        Assert.Equal(0, DeathLoot.Count);
        Assert.Equal(0, DeathLoot.Drop(ModA, c));
    }

    [Fact]
    public void The_drops_listener_is_on_only_while_a_creature_has_a_layer()
    {
        var c = new EntityId(Creature);
        DeathLoot.SetLevel(ModA, c, 50);
        DeathLoot.SetNode(ModB, new EntityId(4000), 7);
        Assert.Equal([true, true], _listen);
        DeathLoot.Retire(ModA);
        Assert.Equal(1, DeathLoot.Count);
        Assert.Null(DeathLoot.Level(c));
        Assert.True(_listen[^1]);
        DeathLoot.Retire(ModB);
        Assert.Equal(0, DeathLoot.Count);
        Assert.False(_listen[^1]);
    }

    [Fact]
    public void A_creatures_layers_go_onto_the_container_it_drops()
    {
        _w.Level(Container, 5, 100);
        _w.Random(Container, 0, 0x1234, 0x55);
        _w.Default(Container, keepOnRandomLoot: true, applied: false);
        DeathLoot.SetLevel(ModA, new EntityId(Creature), 50);
        DeathLoot.SetNode(ModA, new EntityId(Creature), 0x00c0ffee);

        var ev = Drops();
        DeathLoot.OnDrops(ev);
        Assert.Equal(50u, _w.U32(Container, "Level", 8));
        Assert.Equal(0x00c0ffeeu, _w.U32(Container, "RandomLootContainer", 4));
        Assert.Equal(50, ev.LootLevel);  // a mod's own handler after Kiln's sees the creature's values
        Assert.Equal(0x00c0ffeeu, ev.LootNode);

        // another creature's container, and a canceled one, are left alone
        _w.Level(3003, 5, 100);
        DeathLoot.OnDrops(Drops(victim: 9999, container: 3003));
        Assert.Equal(5u, _w.U32(3003, "Level", 8));
        var canceled = Drops(container: 3003);
        canceled.Cancel();
        DeathLoot.OnDrops(canceled);
        Assert.Equal(5u, _w.U32(3003, "Level", 8));
    }

    [Fact]
    public void Creatures_that_are_gone_are_forgotten_and_the_listener_goes_with_the_last()
    {
        DeathLoot.SetLevel(ModA, new EntityId(Creature), 50);
        DeathLoot.SetLevel(ModA, new EntityId(4001), 50);
        _w.Level(Container, 5, 100);
        _w.Gone.Add(4001);
        DeathLoot.OnDrops(Drops());
        Assert.Equal(1, DeathLoot.Count);
        Assert.True(_listen[^1]);
        _w.Gone.Add(Creature);
        DeathLoot.OnDrops(Drops());
        Assert.Equal(0, DeathLoot.Count);
        Assert.False(_listen[^1]);
    }
}
