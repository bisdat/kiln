// SPDX-License-Identifier: MIT
// kiln#244: what a loot container fills with (LootContainerFill over a fake world, in the game's layouts: docs/re/content.md
// 8.4c), EntityDropsEvent's LootLevel / LootNode / Filled, and CreatureRef.Loot.Level / .Node's per-mod layers (DeathLoot)
// put on the containers a creature drops.
using System.Buffers.Binary;
using Kiln;
using Kiln.TestKit;
using Xunit;

namespace Kiln.CreaturesTests;

// Alone: the open guard posts on Kiln's event bus, which needs the tick thread of the backend another test may swap meanwhile.
[CollectionDefinition("DeathLoot", DisableParallelization = true)]
public sealed class DeathLootCollection;

[Collection("DeathLoot")]
public sealed class DeathLootTests : IDisposable
{
    private sealed class FakeWorld : ILootComponents
    {
        public readonly Dictionary<(uint, string), byte[]> Parts = [];
        public readonly HashSet<uint> Gone = [];
        public readonly Dictionary<uint, long> Born = [];  // spawn serial per id (another entity under the id: a new one)

        public byte[]? Read(EntityId entity, string component) =>
            Parts.TryGetValue((entity.Value, component), out var b) ? (byte[])b.Clone() : null;

        public bool Write(EntityId entity, string component, int offset, ReadOnlySpan<byte> bytes)
        {
            if (!Parts.TryGetValue((entity.Value, component), out var b) || offset + bytes.Length > b.Length) return false;
            bytes.CopyTo(b.AsSpan(offset));
            return true;
        }

        // keen::ecs::Level as the game keeps it once level_init ran: storageOffset 8, initialized, current and max
        public void Level(uint e, uint current, uint max, ushort storageOffset = 8, bool initialized = true)
        {
            var b = new byte[16];
            BinaryPrimitives.WriteUInt16LittleEndian(b.AsSpan(4), storageOffset);
            b[6] = initialized ? (byte)1 : (byte)0;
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
    private readonly Func<EntityId, DeathLoot.Ident?> _wasIdentity = DeathLoot.Identity;
    private readonly Action<bool> _wasListen = DeathLoot.Listen;
    private readonly List<bool> _listen = [];

    public DeathLootTests()
    {
        LootContainerFill.Components = _w;
        LootContainerFill.DefaultFields = (0x10, 0x11);  // the reflection's keepOnRandomLoot / applied on every supported build
        DeathLoot.Identity = e => _w.Gone.Contains(e.Value) ? null : new DeathLoot.Ident((ulong)_w.Born.GetValueOrDefault(e.Value, 1));
        DeathLoot.Listen = on => _listen.Add(on);
        DeathLoot.Clear();
    }

    public void Dispose()
    {
        DeathLoot.Clear();
        LootContainerFill.Components = _was;
        LootContainerFill.ResetDefaultFields();
        DeathLoot.Identity = _wasIdentity;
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
        b[6] = 1;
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
    public void Filled_is_the_rolled_random_loot_of_a_container_kept_for_the_first_open()
    {
        // the lab (kiln#244): the game sets DefaultInventory.applied before the first open; the roll is what tells
        _w.Default(Container, keepOnRandomLoot: true, applied: true);
        _w.Random(Container, 0, 1, 2);
        Assert.False(Drops().Filled);
        _w.Random(Container, 1, 1, 2);
        Assert.True(Drops().Filled);
        // no RandomLootContainer: applied tells
        _w.Default(3004, keepOnRandomLoot: true, applied: false);
        Assert.False(Drops(container: 3004).Filled);
        _w.Default(3004, keepOnRandomLoot: true, applied: true);
        Assert.True(Drops(container: 3004).Filled);

        _w.Random(3001, 0, 1, 2);
        Assert.False(Drops(container: 3001).Filled);
        _w.Random(3001, 3, 1, 2);
        Assert.True(Drops(container: 3001).Filled);
        Assert.False(Drops(container: 3002).Filled);
    }

    [Fact]
    public void A_build_whose_reflection_lacks_DefaultInventorys_fields_reads_the_random_roll_only()
    {
        // keepOnRandomLoot / applied come from kiln.types by name; without them a DefaultInventory is not read at all
        LootContainerFill.DefaultFields = null;
        _w.Default(3004, keepOnRandomLoot: false, applied: true);  // would be "filled as it appeared" with the fields
        Assert.False(Drops(container: 3004).Filled);
        _w.Default(Container, keepOnRandomLoot: true, applied: true);
        _w.Random(Container, 1, 1, 2);
        Assert.True(Drops().Filled);
    }

    [Fact]
    public void A_level_the_game_has_not_initialized_is_neither_read_nor_set()
    {
        // the fill reads only an initialized Level, and level_init would overwrite an earlier store
        _w.Level(Container, 5, 100, initialized: false);
        var ev = Drops();
        Assert.Equal(0, ev.LootLevel);
        ev.LootLevel = 50;
        Assert.Equal(5u, _w.U32(Container, "Level", 8));
        Assert.False(LootContainerFill.SetLevel(new EntityId(Container), 50));
    }

    [Fact]
    public void A_container_that_does_not_wait_for_the_first_open_counts_as_filled()
    {
        // keepOnRandomLoot clear: default_inventory filled it as it appeared, whatever its applied byte says
        _w.Default(Container, keepOnRandomLoot: false, applied: false);
        _w.Random(Container, 0, 1, 2);
        Assert.True(Drops().Filled);
    }

    // ---- CreatureRef.Loot's layers ----

    [Fact]
    public void Layers_of_an_entity_that_had_the_id_before_never_reach_the_next_one()
    {
        var c = new EntityId(Creature);
        _w.Level(Container, 5, 100);
        DeathLoot.SetLevel(ModA, c, 50);
        Assert.Equal(50, DeathLoot.Level(c));
        _w.Born[Creature] = 2;  // the creature went; the game gave its id to a new entity
        Assert.Null(DeathLoot.Level(c));
        DeathLoot.OnDrops(Drops());
        Assert.Equal(5u, _w.U32(Container, "Level", 8));
        Assert.Equal(0, DeathLoot.Count);  // forgotten
        Assert.False(_listen[^1]);

        // a serial not known yet when the layer was set (0) is taken from the first check that knows it
        var d = new EntityId(4100);
        _w.Born[4100] = 0;
        DeathLoot.SetLevel(ModA, d, 40);
        _w.Born[4100] = 7;
        Assert.Equal(40, DeathLoot.Level(d));
        _w.Born[4100] = 8;
        Assert.Null(DeathLoot.Level(d));
        DeathLoot.Drop(ModA, d);

        // a layer set on the new entity is its own (the old one's is not brought back)
        DeathLoot.SetNode(ModB, c, 9);
        Assert.Null(DeathLoot.Level(c));
        Assert.Equal(9u, DeathLoot.Node(c));
        Assert.Equal(0, DeathLoot.Drop(ModA, c));
    }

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
    public void A_corpse_gone_before_its_report_still_gets_its_layers_and_is_forgotten_after_the_watch()
    {
        long now = 1_000;
        var wasClock = DeathLoot.Clock;
        DeathLoot.Clock = () => now;
        try
        {
            DeathLoot.SetLevel(ModA, new EntityId(Creature), 50);
            DeathLoot.SetLevel(ModA, new EntityId(4001), 50);
            _w.Level(Container, 5, 100);
            // the corpse went before its container was reported (lab): its layers still go onto it
            _w.Gone.Add(Creature);
            _w.Gone.Add(4001);
            DeathLoot.OnDrops(Drops());
            Assert.Equal(50u, _w.U32(Container, "Level", 8));
            Assert.Equal(2, DeathLoot.Count);
            now += DeathLoot.GoneKeepMs;
            DeathLoot.OnDrops(Drops(container: 3020));
            Assert.Equal(2, DeathLoot.Count);
            Assert.True(_listen[^1]);
            now += 1;  // past kiln.combat's 30 s corpse watch: forgotten, and the listener goes with the last
            DeathLoot.OnDrops(Drops(container: 3020));
            Assert.Equal(0, DeathLoot.Count);
            Assert.False(_listen[^1]);
        }
        finally { DeathLoot.Clock = wasClock; }
    }
    // ---- DropsOpenGuard: EntityDropsEvent before the first open ----

    [Fact]
    public void A_drop_opened_before_its_report_is_reported_there_with_the_creatures_layers()
    {
        // on a tick thread: the guard posts EntityDropsEvent (Kiln's bus refuses other threads)
        using var kiln = new KilnHarness();
        kiln.Run(() =>
        {
            _w.Level(Container, 5, 100);
            _w.Random(Container, 0, 0x1234, 0x55);
            _w.Default(Container, keepOnRandomLoot: true, applied: false);
            DeathLoot.SetLevel(ModA, new EntityId(Creature), 50);
            var claims = new List<uint>();
            var seen = new List<(uint Container, int Level, bool Filled)>();
            DropsOpenGuard.Claim = e =>
            {
                claims.Add(e.Value);
                return e.Value == Container
                    ? new CombatNative.Event { Kind = CombatNative.Drops, Target = Creature, Part = Container, Attacker = Killer, Step = 7 }
                    : null;
            };
            using var kilnDrops = Events.On<EntityDropsEvent>(DeathLoot.OnDrops, EventPriority.Highest);
            using var mod = Events.On<EntityDropsEvent>(e => seen.Add((e.Container.Value, e.LootLevel, e.Filled)));
            try
            {
                var refused = false;
                Assert.True(DropsOpenGuard.Opening(new EntityId(Container), () => refused = true));
                Assert.False(refused);
                Assert.Equal(50u, _w.U32(Container, "Level", 8));  // before the game fills it on this open
                Assert.Equal([(Container, 50, false)], seen);

                // not a drop (a chest, a door, a drop reported already): nothing is posted; players are never asked about
                Assert.False(DropsOpenGuard.Opening(new EntityId(3005), () => refused = true));
                Assert.False(DropsOpenGuard.Opening(new EntityId(5), () => refused = true));
                Assert.False(DropsOpenGuard.Opening(EntityId.None, () => refused = true));
                Assert.Single(seen);
                Assert.Equal([Container, 3005u], claims);
            }
            finally { DropsOpenGuard.Claim = null; }
        });
    }

    [Fact]
    public void A_drop_canceled_at_its_first_open_is_destroyed_and_the_open_refused()
    {
        // on a tick thread: the guard posts EntityDropsEvent (Kiln's bus refuses other threads)
        using var kiln = new KilnHarness();
        kiln.Run(() =>
        {
            var destroyed = new List<uint>();
            var wasDestroy = DropsOpenGuard.Destroy;
            DropsOpenGuard.Claim = e => new CombatNative.Event { Kind = CombatNative.Drops, Target = Creature, Part = e.Value };
            DropsOpenGuard.Destroy = e => { destroyed.Add(e.Value); return true; };
            using var mod = Events.On<EntityDropsEvent>(e => e.Cancel());
            try
            {
                var refused = false;
                Assert.True(DropsOpenGuard.Opening(new EntityId(Container), () => refused = true));
                Assert.True(refused);
                Assert.Equal([Container], destroyed);
            }
            finally
            {
                DropsOpenGuard.Claim = null;
                DropsOpenGuard.Destroy = wasDestroy;
            }
        });
    }

    [Fact]
    public void The_open_guard_is_on_only_while_drops_are_watched()
    {
        // on a tick thread: the guard posts EntityDropsEvent (Kiln's bus refuses other threads)
        using var kiln = new KilnHarness();
        kiln.Run(() =>
        {
            DropsOpenGuard.Claim = _ => null;
            try
            {
                DropsOpenGuard.Update(false);
                Assert.False(DropsOpenGuard.On);
                DropsOpenGuard.Update(true);
                Assert.True(DropsOpenGuard.On);
                Assert.True(Events.HasSubscribers<InteractEvent>());
                Assert.True(Events.HasSubscribers<LootEvent>());
                DropsOpenGuard.Update(true);
                Assert.True(DropsOpenGuard.On);
                DropsOpenGuard.Update(false);
                Assert.False(DropsOpenGuard.On);
            }
            finally
            {
                DropsOpenGuard.Reset();
                DropsOpenGuard.Claim = null;
            }
        });
    }
    // ---- tiers: a drop table's tagged groups, and the node that picks one ----

    private static LootTierTables.Tag T3(uint id) => new(3, id);

    // as game:lootcontainer_enemy_fogger_ranger: tier 1 has three tags, the others two (group index 3)
    private static readonly LootTierTables.Tag[][] Fogger =
    [
        [T3(11), T3(12), T3(13)], [T3(21), T3(22)], [T3(31), T3(32)],
    ];

    private static LootTierTables.WorldTables World3() => new(
        [
            [T3(12), new LootTierTables.Tag(2, 99)],  // 0: tier 1
            [T3(31)],                                 // 1: tier 3
            [T3(22), T3(31)],                         // 2: tiers 2 and 3 at once: never picked for one of them
            [T3(32), new LootTierTables.Tag(1, 5)],   // 3: tier 3 again
            [T3(99)],                                 // 4: none
            [T3(21)],                                 // 5: tier 2, no node uses it
        ],
        [(0x500, 0), (0x40, 0), (0x900, 1), (0x30, 2), (0x700, 3), (0x20, 4), (0, 5), (0x10, 99)]);

    [Fact]
    public void A_tier_is_picked_by_the_first_node_whose_table_carries_its_tag_and_no_other_tiers()
    {
        var w = World3();
        Assert.Equal(0x40u, LootTierTables.NodeFor(Fogger, 1, w));
        Assert.Equal(0x700u, LootTierTables.NodeFor(Fogger, 3, w));  // 0x30's table picks tier 2 too
        Assert.Equal(0u, LootTierTables.NodeFor(Fogger, 2, w));      // only a mixed table and an unused one
        Assert.Equal(0u, LootTierTables.NodeFor(Fogger, 0, w));
        Assert.Equal(0u, LootTierTables.NodeFor(Fogger, 4, w));
        Assert.Equal(-1, w.TableOf(0x10));                           // a node of a table that is not there: none
        Assert.Equal(-1, w.TableOf(0x11));
        Assert.Equal(1, LootTierTables.TierOf(Fogger, w.Tables[w.TableOf(0x500)]));
        Assert.Equal(2, LootTierTables.TierOf(Fogger, w.Tables[w.TableOf(0x30)]));  // the first tier it picks
        Assert.Equal(0, LootTierTables.TierOf(Fogger, w.Tables[w.TableOf(0x20)]));
        Assert.False(LootTierTables.Picks([new LootTierTables.Tag(2, 12)], Fogger[0]));  // the group index counts
    }

    [Fact]
    public void LootTier_reads_and_sets_the_containers_node_by_tier()
    {
        var wasWorld = LootTierTables.World;
        var wasTiers = LootTierTables.TiersOfTable;
        var table = Guid.NewGuid();
        LootTierTables.World = World3;
        LootTierTables.TiersOfTable = g => g == table ? Fogger : null;
        try
        {
            var d = new byte[20];
            table.TryWriteBytes(d);
            d[0x10] = 1;
            _w.Parts[(Container, "DefaultInventory")] = d;
            _w.Random(Container, 0, 0x500, 0x55);
            var ev = Drops();
            Assert.Equal(3, ev.LootTiers);
            Assert.Equal(1, ev.LootTier);
            ev.LootTier = 3;
            Assert.Equal(0x700u, ev.LootNode);
            Assert.Equal(3, ev.LootTier);
            ev.LootTier = 9;  // above the table's tiers: its highest
            Assert.Equal(0x700u, ev.LootNode);
            ev.LootTier = 2;  // no node picks it alone: the node stays
            Assert.Equal(0x700u, ev.LootNode);
            ev.LootTier = -1;  // below 1: the lowest
            Assert.Equal(0x40u, ev.LootNode);

            // a container without a drop table (or one Kiln cannot read) has no tiers and ignores a tier
            _w.Random(3010, 0, 0x500, 0x55);
            var bare = Drops(container: 3010);
            Assert.Equal(0, bare.LootTiers);
            Assert.Equal(0, bare.LootTier);
            bare.LootTier = 3;
            Assert.Equal(0x500u, bare.LootNode);

            // CreatureRef.Loot: a tier and a node both pick the node, the newer one counts
            var c = new EntityId(Creature);
            DeathLoot.SetNode(ModA, c, 0x900);
            DeathLoot.SetTier(ModB, c, 1);
            DeathLoot.OnDrops(Drops());
            Assert.Equal(0x40u, _w.U32(Container, "RandomLootContainer", 4));
            DeathLoot.SetNode(ModA, c, 0x20);
            DeathLoot.OnDrops(Drops());
            Assert.Equal(0x20u, _w.U32(Container, "RandomLootContainer", 4));
            Assert.Equal(1, DeathLoot.Tier(c));
            Assert.Equal(1, DeathLoot.Drop(ModB, c));
        }
        finally
        {
            LootTierTables.World = wasWorld;
            LootTierTables.TiersOfTable = wasTiers;
        }
    }
}
