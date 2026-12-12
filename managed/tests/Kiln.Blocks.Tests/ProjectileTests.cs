// SPDX-License-Identifier: MIT
using System.Text.Json.Nodes;
using Xunit;

namespace Kiln.BlockTests;

public sealed class ProjectileTests
{
    [Fact]
    public void A_killed_target_still_consumes_a_pierce_and_repeated_collisions_do_not_hit_twice()
    {
        var vm = Flight(2, [1, 1], [1, 2, 2], [3]);
        vm.Run();
        Assert.True(vm.Destroyed);
        Assert.Equal(new uint[] { 1, 2, 3 }, vm.Hits);
        Assert.Equal(2, vm.Impacts); // the two impact templates, only where the flight stops
    }

    [Fact]
    public void A_world_touch_stops_a_piercing_projectile_before_the_next_step()
    {
        var vm = Flight(8, [1, 0], [2]); // zero: world geometry, not a combat target
        vm.Run();
        Assert.True(vm.Destroyed);
        Assert.Equal(new uint[] { 1 }, vm.Hits);
        Assert.Equal(At(0, 1), vm.BurstAt);
    }

    // The 32.37 More Spells blocker: a creature's outer body shape (Solid) wider than its Combat shape came first in the stream, and the
    // flight burst on it, struck nothing and was gone before the Combat shape was read.
    [Fact]
    public void A_creature_whose_outer_shape_comes_first_in_the_step_is_struck()
    {
        var vm = Flight(0, [Outer(5), 5]);
        vm.Run();
        Assert.True(vm.Destroyed);
        Assert.Equal(new uint[] { 5 }, vm.Hits);
        Assert.Equal(At(0, 1), vm.BurstAt);
        Assert.Equal(2, vm.Impacts);
    }

    [Fact]
    public void A_creature_after_a_world_touch_in_the_same_step_is_struck()
    {
        var vm = Flight(0, [0, 0, 7]);
        vm.Run();
        Assert.Equal(new uint[] { 7 }, vm.Hits);
        Assert.Equal(At(0, 2), vm.BurstAt);
    }

    [Fact]
    public void Without_a_creature_in_the_step_the_first_touch_stops_it_there()
    {
        var vm = Flight(0, [], [0, Outer(4), 0]);
        vm.Run();
        Assert.True(vm.Destroyed);
        Assert.Empty(vm.Hits);
        Assert.Equal(At(1, 0), vm.BurstAt);
        Assert.Equal(2, vm.Impacts);
    }

    [Fact]
    public void A_piercing_projectile_strikes_every_creature_of_the_step_before_a_world_touch_stops_it()
    {
        var vm = Flight(8, [1, 0, 2]);
        vm.Run();
        Assert.True(vm.Destroyed);
        Assert.Equal(new uint[] { 1, 2 }, vm.Hits);
        Assert.Equal(At(0, 1), vm.BurstAt);
    }

    // a homing flight (the game's homing template, which never checked Solid) keeps the old order: its first touch stops it
    [Fact]
    public void A_homing_flight_still_stops_at_its_first_touch()
    {
        var vm = Flight(0, creaturesFirst: false, [0, 7]);
        vm.Run();
        Assert.True(vm.Destroyed);
        Assert.Empty(vm.Hits);
        Assert.Equal(At(0, 0), vm.BurstAt);
        var hit = Flight(0, creaturesFirst: false, [7, 0]);
        hit.Run();
        Assert.Equal(new uint[] { 7 }, hit.Hits);
        Assert.Equal(At(0, 0), hit.BurstAt);
    }

    [Fact]
    public void A_flight_that_strikes_creatures_checks_what_the_game_s_direct_hits_check()
    {
        var fields = FlightFields("""{ "type": "projectile", "onHit": [ { "damage": { "ice": 20 } } ] }""", out var baseName);
        Assert.Equal("Projectile_Player_Staff_IceBolt_1", baseName);
        foreach (var at in new[] { "dataArray[0].flags", "combinedFlags", "joltObjects[0].flags" })
            Assert.Equal(new[] { "World", "Fluid", "Combat" }, fields[$"ColliderResourceComponent.colliders[0].{at}.checkAgainst"]!.AsArray().Select(n => (string)n!).ToArray());
        // its own Jolt hash: not Ice Bolt's (2813651968), whose cached object has Solid and BlockCamera
        var hash = (double)fields["ColliderResourceComponent.colliders[0].joltObjects[0].hash"]!;
        Assert.NotEqual(2813651968d, hash);
        Assert.Equal(hash, (double)FlightFields("""{ "type": "projectile", "onHit": [ { "damage": { "ice": 20 } } ] }""", out _)["ColliderResourceComponent.colliders[0].joltObjects[0].hash"]!);
        // the fireball look and a piercing one too
        Assert.NotNull(FlightFields("""{ "type": "projectile", "look": "fireball", "pierce": 2, "onHit": [ { "damage": { "fire": 5 } } ] }""", out _)
            ["ColliderResourceComponent.colliders[0].combinedFlags.checkAgainst"]);
    }

    [Fact]
    public void A_bursting_or_homing_flight_keeps_its_template_s_collisions()
    {
        // only onImpact: the look's own bolt, bursting on a creature's outer shape as the game's Ice Bolt and Fireball do
        var burst = FlightFields("""{ "type": "projectile", "onImpact": [ { "area": { "radius": 3, "effects": [ { "damage": { "ice": 8 } } ] } } ] }""", out _);
        Assert.DoesNotContain(burst, f => f.Key.StartsWith("ColliderResourceComponent.", StringComparison.Ordinal));
        // homing: the game's homing template, whose collisions are the direct-hit ones already
        var homing = FlightFields("""{ "type": "projectile", "homing": { }, "onHit": [ { "damage": { "ice": 8 } } ] }""", out var homingBase);
        Assert.Equal("Projectile_Player_Staff_Bone_Channel_Homing", homingBase);
        Assert.DoesNotContain(homing, f => f.Key.StartsWith("ColliderResourceComponent.", StringComparison.Ordinal));
    }

    [Fact]
    public void Water_in_the_step_neither_stops_it_nor_hides_a_creature_behind_it()
    {
        var vm = Flight(0, [Water, 6]);
        vm.Run();
        Assert.Equal(new uint[] { 6 }, vm.Hits);
        Assert.Equal(At(0, 1), vm.BurstAt);
        // water alone: it flies on, and bursts on the ground of the next step
        var on = Flight(0, [Water], [Water, 0]);
        on.Run();
        Assert.True(on.Destroyed);
        Assert.Empty(on.Hits);
        Assert.Equal(At(1, 1), on.BurstAt);
    }

    [Fact]
    public void Of_several_touches_in_a_step_it_bursts_once_and_strikes_each_creature_once()
    {
        var vm = Flight(0, [0, 0, Outer(3), 3, 3]);
        vm.Run();
        Assert.Equal(new uint[] { 3 }, vm.Hits);
        Assert.Equal(2, vm.Impacts);  // one burst
        // with pierce, the creature's second shape in the step is the same creature, and the burst is where the world was first touched
        var pierce = Flight(2, [0, 3, Outer(3), 3, 0]);
        pierce.Run();
        Assert.Equal(new uint[] { 3 }, pierce.Hits);
        Assert.Equal(At(0, 0), pierce.BurstAt);
        Assert.Equal(2, pierce.Impacts);
    }

    [Fact]
    public void Only_a_flight_that_strikes_creatures_without_homing_reads_its_creatures_first()
    {
        // creatures first: the stream is read again for where the remembered touch was
        Assert.Equal(2, Reads(FlightListing("""{ "type": "projectile", "onHit": [ { "damage": { "ice": 20 } } ] }""")));
        // onImpact with the spell's onCast: a program of Kiln's, but it bursts where the look's bolt does, on the first touch
        Assert.Equal(1, Reads(FlightListing("""{ "type": "projectile", "onImpact": [ { "area": { "radius": 3, "effects": [ { "damage": { "ice": 8 } } ] } } ] }""",
            onCast: """[ { "heal": 2 } ]""")));
        Assert.Equal(1, Reads(FlightListing("""{ "type": "projectile", "homing": { }, "onHit": [ { "damage": { "ice": 8 } } ] }""")));
        // a homing one with pierce reads a creature again for its slot
        Assert.Equal(2, Reads(FlightListing("""{ "type": "projectile", "homing": { }, "pierce": 1, "onHit": [ { "damage": { "ice": 8 } } ] }""")));
        static int Reads(string listing) => listing.Split('\n').Count(l => l.Contains("forEachCollisionInStream(", StringComparison.Ordinal));
    }

    [Fact]
    public void A_flight_s_own_collider_hash_follows_its_spell_and_its_collider_only()
    {
        const string Hash = "ColliderResourceComponent.colliders[0].joltObjects[0].hash";
        const string Shard = """{ "type": "projectile", "onHit": [ { "damage": { "ice": 20 } } ] }""";
        var hash = (double)FlightFields(Shard, out _)[Hash]!;
        // the game's: Ice Bolt's and Fireball's, the direct-hit 0.3 m sphere's, the wand bolts'
        Assert.DoesNotContain(hash, new[] { 2813651968d, 720655210d, 3112698126d, 3606040066d });
        // another spell, another hash; another mod, another hash
        Assert.NotEqual(hash, (double)FlightFields(Shard, out _, name: "spark")[Hash]!);
        Assert.NotEqual(hash, (double)FlightFields(Shard, out _, mod: "other-mod")[Hash]!);
        // a tweak of its collider (a wider bolt) is another shape: another hash; a tweak of something else is not
        const string Radius = "ColliderResourceComponent.colliders[0].dataArray[0].shape.radius";
        var wide = FlightFields($$"""{ "type": "projectile", "onHit": [ { "damage": { "ice": 20 } } ], "tweak": { "{{Radius}}": 0.6 } }""", out _);
        Assert.NotEqual(hash, (double)wide[Hash]!);
        Assert.Equal(hash, (double)FlightFields("""{ "type": "projectile", "onHit": [ { "damage": { "ice": 20 } } ], "tweak": { "LifeTime.lifeTime": 3 } }""", out _)[Hash]!);
        // a bursting flight with a tweaked collider gets one of its own too; untweaked it keeps the look's
        var burst = FlightFields($$"""{ "type": "projectile", "onImpact": [ { "area": { "radius": 3, "effects": [ { "damage": { "ice": 8 } } ] } } ], "tweak": { "{{Radius}}": 0.6 } }""", out _);
        Assert.NotNull(burst[Hash]);
        Assert.Null(burst["ColliderResourceComponent.colliders[0].combinedFlags.checkAgainst"]);
    }

    private static JsonObject FlightFields(string delivery, out string baseName, string name = "shard", string mod = "flight-test")
    {
        var spell = BlockJson.Parse<SpellBlock>($$"""{ "name": "Shard", "cast": { "manaCost": 10 }, "delivery": {{delivery}} }""");
        var json = Compiler.Lower(new ModBlocks(mod, 1) { ManifestClients = "mod" }, name, spell).Low.Json;
        var flight = json["templates"]!.AsArray().Single(t => ((string)t!["name"]!).EndsWith(".projectile", StringComparison.Ordinal))!;
        baseName = (string)flight["base"]!;
        return flight["fields"]!.AsObject();
    }

    private static string FlightListing(string delivery, string? onCast = null)
    {
        var spell = BlockJson.Parse<SpellBlock>($$"""{ "name": "Shard", "cast": { "manaCost": 10 }, "delivery": {{delivery}}{{(onCast != null ? $", \"onCast\": {onCast}" : "")}} }""");
        var mod = new ModBlocks("flight-test", 1) { ManifestClients = "mod" };
        Compiler.Lower(mod, "shard", spell);
        return mod.Programs.Values.Single(p => p.Key == "shard.projectile").Listing;
    }

    // A collision on a creature that is not a combat target: its outer body shape (Solid, BlockCamera).
    private static uint Outer(uint entity) => entity | OuterBit;
    private const uint OuterBit = 0x8000_0000;
    // A collision with water (the game's water material): the flight goes on through it.
    private const uint Water = 0xffff_ffff, MaterialWater = 0x69ff9049;
    // Where a collision is, as the VM writes it into the position: its step and its index in that step's stream.
    private static uint At(int frame, int index) => (uint)(frame << 8 | index) + 1;

    private static FlightVm Flight(int pierce, params uint[][] collisions) => Flight(pierce, true, collisions);

    private static FlightVm Flight(int pierce, bool creaturesFirst, params uint[][] collisions)
    {
        var ctx = new BlockContext(new ModBlocks("pierce-test", 1), "spell shard");
        var (_, bytes, _, _) = EffectEmitter.ProjectileProgram(ctx, "shard", null, "onCast", [new EffectBlock { Heal = 1 }], "onHit", false, pierce, creaturesFirst);
        return new FlightVm(bytes, collisions);
    }

    // Execute the generated Impact bytecode, stubbing collision and effect natives. Killing every hit target exercises the
    // persistent slot state across yields, rather than checking a textual listing of the implementation.
    private sealed class FlightVm
    {
        private readonly uint[] _code;
        private readonly uint[] _values;
        private readonly Stack<uint> _stack = new();
        private readonly uint[][] _frames;
        private readonly HashSet<uint> _dead = [];
        private int _frame, _pc;
        public bool Destroyed;
        public int Impacts;
        public uint BurstAt;
        public readonly List<uint> Hits = [];
        public FlightVm(byte[] bytes, uint[][] frames)
        {
            uint Word(int at) => BitConverter.ToUInt32(bytes, at);
            var start = 0x18 + (int)Word(0x18);
            _code = Enumerable.Range(0, (int)Word(0x1c)).Select(i => Word(start + i * 4)).ToArray();
            var layout = 0x28 + (int)Word(0x28);
            var data = 0x30 + (int)Word(0x30);
            _values = Enumerable.Range(0, (int)Word(0x2c)).Select(i =>
            {
                var entry = layout + 24 * i;
                var offset = BitConverter.ToUInt16(bytes, entry + 14);
                var size = BitConverter.ToUInt16(bytes, entry + 12);
                return size == 1 ? bytes[data + offset] : Word(data + offset);
            }).ToArray();
            _frames = frames;
        }
        private uint Get(uint handle) => handle == 0 ? 0 : _values[(int)(handle & 0xffff)];
        private void Put(uint handle, uint value) { if (handle != 0) _values[(int)(handle & 0xffff)] = value; }
        public void Run()
        {
            for (var steps = 0; steps < 10000; steps++)
            {
                var op = _code[_pc++];
                switch (op)
                {
                    case 8: _pc = (int)_code[_pc]; break;
                    case 9:
                    case 10:
                        var at = (int)_code[_pc++];
                        if ((_stack.Pop() != 0) == (op == 9)) _pc = at;
                        break;
                    case 11: _stack.Push(_code[_pc++]); break;
                    case 12: _stack.Push(0); break;
                    case 19:
                        _pc++; // call site
                        _stack.Push(Call(_code[_pc++]));
                        break;
                    case 22: _stack.Push(Get(_code[_pc++])); break;
                    case 24: Put(_code[_pc++], _stack.Pop()); break;
                    case 27: _stack.Pop(); break;
                    case 28:
                        if (++_frame >= _frames.Length) return;
                        break;
                    case 29: Destroyed = true; break;
                    case 30: return;
                    default: throw new InvalidOperationException($"unexpected opcode {op}");
                }
            }
            throw new InvalidOperationException("flight did not yield or stop");
        }
        private uint Call(uint hash)
        {
            var count = hash switch
            {
                0xbf5ad13b or 0xcf3810a6 => 1,
                0x45dbf538 or 0x530b5054 or 0xd471249f => 2,
                0x0294c6df => 3,
                0xd6bb2b78 or 0xf52a5619 => 4,
                0x044e4187 => 6,
                0xad415283 => 8,
                0xd0a532b0 => 11,
                0x61b11b03 => 13,
                _ => throw new InvalidOperationException($"unexpected native {hash:x8}"),
            };
            var args = Enumerable.Range(0, count).Select(_ => _stack.Pop()).ToArray();
            switch (hash)
            {
                case 0xd0a532b0:
                    var index = Get(args[9]);
                    if (index >= _frames[_frame].Length) return 0;
                    var raw = _frames[_frame][index];
                    var entity = raw == Water ? 0 : raw & ~OuterBit;
                    Put(args[1], entity);
                    Put(args[2], At(_frame, (int)index));
                    Put(args[5], raw == Water ? MaterialWater : 1); // water, or a material other than water
                    Put(args[7], entity == 0 || (raw & OuterBit) != 0 ? 0u : 1u);
                    Put(args[9], index + 1);
                    return 1;
                case 0x530b5054: return Get(args[0]) == Get(args[1]) ? 1u : 0u;
                case 0xcf3810a6: return Get(args[0]) != 0 && !_dead.Contains(Get(args[0])) ? 1u : 0u;
                case 0x0294c6df: return Get(args[1]) == Get(args[2]) ? 1u : 0u;
                case 0x044e4187:
                    Hits.Add(Get(args[3]));
                    _dead.Add(Get(args[3]));
                    return 1;
                case 0x61b11b03:
                    Impacts++;
                    BurstAt = Get(args[7]);
                    return 1;
                default: return 1;
            }
        }
    }
}
