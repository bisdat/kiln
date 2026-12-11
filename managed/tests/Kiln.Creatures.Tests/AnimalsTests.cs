// SPDX-License-Identifier: MIT
// Animals (since 0.2.0-dev.32.37, kiln#257) over a fake game: the reads of a tamed animal's needs, feeders, bed and home,
// and the writes (Reset, AssignBed, UnassignBed, SetHome) as edits of the live component bytes, applied at the fake's
// step the way kiln.world's tracked writes apply them inside the game's step. The layout is server 27235125's reflection
// (docs/re/creatures.md "Tamed animals"); in a game it comes from kiln.types.
using System.Buffers.Binary;
using Kiln;
using Xunit;

namespace Kiln.CreaturesTests;

/// <summary>A world of tamed animals and their beds and feeders, as component bytes. Writes wait for <see cref="Step"/>.</summary>
internal sealed class FakeAnimalGame : IAnimalGame
{
    public AnimalLayout? LayoutValue = AnimalsTests.L;
    public string LayoutWhy = "";
    public bool Writable = true;
    public readonly Dictionary<(uint, string), byte[]> Components = new();
    public readonly Dictionary<(uint, string), byte[]> Templates = new();
    public readonly Dictionary<uint, WorldPosition> Positions = new();
    public readonly List<(EntityId Entity, string Component)> Edits = new();
    private readonly List<(EntityId Entity, string Component, int Size, AnimalEdit Edit, TaskCompletionSource<WorldWriteResult> Done)> _pending = new();

    public AnimalLayout? Layout(out string why) { why = LayoutWhy; return LayoutValue; }
    public bool CanWrite(out string why) { why = Writable ? "" : "not declared"; return Writable; }

    public IReadOnlyList<EntityId> Find(string component) =>
        Components.Keys.Where(k => k.Item2 == component).Select(k => new EntityId(k.Item1)).OrderBy(e => e.Value).ToList();

    public bool Has(EntityId entity, string component) => Components.ContainsKey((entity.Value, component));
    public byte[]? Read(EntityId entity, string component) => Components.TryGetValue((entity.Value, component), out var b) ? (byte[])b.Clone() : null;
    public byte[]? ReadTemplate(EntityId entity, string component) => Templates.TryGetValue((entity.Value, component), out var b) ? (byte[])b.Clone() : null;
    public WorldPosition? Position(EntityId entity) => Positions.TryGetValue(entity.Value, out var p) ? p : null;
    public (Guid? Template, string? TemplateName, string DisplayName, DisplayNameSource Source) Names(EntityId entity) =>
        (null, $"Animal_{entity.Value}", $"Animal {entity.Value}", DisplayNameSource.Derived);

    public Task<WorldWriteResult> Edit(EntityId entity, string component, int size, AnimalEdit edit)
    {
        var done = new TaskCompletionSource<WorldWriteResult>();
        _pending.Add((entity, component, size, edit, done));
        Edits.Add((entity, component));
        return done.Task;
    }

    /// <summary>The game's step: the waiting writes run on the live bytes, in the order they were asked.</summary>
    public void Step()
    {
        foreach (var (e, c, size, edit, done) in _pending)
        {
            if (!Components.TryGetValue((e.Value, c), out var bytes))
            {
                done.SetResult(AnimalResults.Write(e, c, WorldWriteStatus.NoComponent, "no such component"));
                continue;
            }
            var before = (byte[])bytes.Clone();
            Assert.True(bytes.Length >= size);
            edit(bytes);
            done.SetResult(AnimalResults.Write(e, c, before.AsSpan().SequenceEqual(bytes) ? WorldWriteStatus.Unchanged : WorldWriteStatus.Written));
        }
        _pending.Clear();
    }

    // ---- building the world ----

    public EntityId Animal(uint id, int kind = 11, uint bed = 0, uint target = 0, byte needs = 0, uint[]? feeders = null,
        byte state = 3, bool tame = true, (float, float, float)? home = null)
    {
        var l = AnimalsTests.L;
        var dyn = new byte[l.DynSize];
        dyn[l.State] = state;
        for (var i = 0; i < (feeders?.Length ?? 0); i++) Put(dyn, l.FoodTargets + 4 * i, feeders![i]);
        Components[(id, AnimalComponents.Dynamic)] = dyn;
        var saved = new byte[l.SavedSize];
        saved[l.Needs] = needs;
        if (home is { } h)
        {
            BinaryPrimitives.WriteSingleLittleEndian(saved.AsSpan(l.Home), h.Item1);
            BinaryPrimitives.WriteSingleLittleEndian(saved.AsSpan(l.Home + 4), h.Item2);
            BinaryPrimitives.WriteSingleLittleEndian(saved.AsSpan(l.Home + 8), h.Item3);
        }
        Components[(id, AnimalComponents.Saved)] = saved;
        var common = new byte[l.CommonSize];
        Put(common, l.BedId, bed);
        Put(common, l.TargetId, target);
        Put(common, l.CommonQueryId, 900 + id);   // a bed or target search's query that never answered
        Put(common, l.PreviousTargetId, bed);     // the last target a search found (the next search skips it)
        Components[(id, AnimalComponents.Common)] = common;
        if (tame) Components[(id, AnimalComponents.Tame)] = [1];
        var tpl = new byte[l.AnimalTplSize];
        tpl[l.Type] = (byte)kind;
        BinaryPrimitives.WriteSingleLittleEndian(tpl.AsSpan(l.TargetRadius), 20f);
        BinaryPrimitives.WriteSingleLittleEndian(tpl.AsSpan(l.BedRadius), 50f);
        Templates[(id, AnimalComponents.AnimalTemplate)] = tpl;
        return new EntityId(id);
    }

    public EntityId Target(uint id, bool bed, uint occupant = 0, ushort kinds = 0, bool available = true)
    {
        var l = AnimalsTests.L;
        var dyn = new byte[l.TargetSize];
        dyn[l.Available] = (byte)(available ? 1 : 0);
        Put(dyn, l.Occupant, occupant);
        Components[(id, AnimalComponents.Target)] = dyn;
        var tpl = new byte[l.TargetTplSize];
        tpl[l.IsBed] = (byte)(bed ? 1 : 0);
        tpl[l.IsFood] = (byte)(bed ? 0 : 1);
        BinaryPrimitives.WriteUInt16LittleEndian(tpl.AsSpan(l.Kinds), kinds);
        Templates[(id, AnimalComponents.TargetTemplate)] = tpl;
        Positions[id] = new WorldPosition(id, 10, 10);
        return new EntityId(id);
    }

    public uint U32(uint id, string component, int at) => BinaryPrimitives.ReadUInt32LittleEndian(Components[(id, component)].AsSpan(at));
    public static void Put(byte[] b, int at, uint v) => BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(at), v);
}

[Collection("Animals")]
public sealed class AnimalsTests : IDisposable
{
    /// <summary>Server 27235125's layout (its reflection; the client type dump of 5d9ef2f1 has the same offsets).</summary>
    internal static readonly AnimalLayout L = new()
    {
        DynSize = 240, State = 0, FoodTargets = 96, FoodTargetCount = 8, FoodQueryStatus = 128, FoodQueryId = 132,
        PathQueryStatus = 136, PathQueryId = 140, PathIndex = 144, Unreachable = 152, UnreachableCount = 4, UnreachableStride = 16,
        BedSearched = 216, NextBedSearch = 224,
        SavedSize = 56, Home = 0, WillEat = 32, Needs = 48,
        CommonSize = 1688, CommonQueryId = 56, TargetId = 64, BedId = 72, PreviousTargetId = 76,
        TargetSize = 8, Available = 0, Occupant = 4,
        TargetTplSize = 48, IsBed = 0, IsFood = 1, Kinds = 4,
        AnimalTplSize = 656, Type = 188, TargetRadius = 304, BedRadius = 308,
        ShelterSize = 20, Sheltered = 13, ShelterSet = 14,
        StateNames = ["Invalid", "Init", "Start", "Idle", "Roam", "Sitting", "Sleep", "Wakeup", "Eating", "Interested", "GreetPlayer",
            "AvoidBuildingCursor", "AvoidWater", "DrinkWater", "SwimInPlace", "FinishTask"],
        KindNames = ["None", "Fish", "FarmAnimal", "Bunny", "Catdeer", "Goat", "SandDigger", "Turkey", "Yak", "Capybara", "Pet", "Cat", "Dog", "Panda"],
        ShelterBit = 0, SleepBit = 1, FoodBit = 2,
    };

    private sealed class TickBackend : IKilnBackend
    {
        public string Version => "test";
        public bool IsTickThread => true;
        public bool HasFeature(string name) => false;
        public nint Service(string name, uint minVersion) => 0;
        public void Log(ulong owner, LogLevel level, string text) { }
    }

    private readonly IKilnBackend _backend = Backend.Current;
    private readonly IAnimalGame _was = AnimalCaps.Game;
    private readonly FakeAnimalGame _g = new();

    public AnimalsTests()
    {
        Backend.Current = new TickBackend();
        AnimalCaps.Game = _g;
    }

    public void Dispose()
    {
        AnimalCaps.Game = _was;
        Backend.Current = _backend;
    }

    private T Done<T>(Task<T> t)
    {
        Assert.False(t.IsCompleted);  // answered after the game's step, never at the call
        _g.Step();
        Assert.True(t.IsCompleted);
        return t.Result;
    }

    // ---- reads ----

    [Fact]
    public void A_cat_reads_with_its_needs_feeders_bed_and_home()
    {
        _g.Animal(10, kind: 11, bed: 201, target: 201, needs: 0b101, feeders: [101, 0, 102], state: 6, home: (100, 20, 300));
        var dyn = _g.Components[(10, AnimalComponents.Dynamic)];
        FakeAnimalGame.Put(dyn, L.Unreachable + 16, 202);
        dyn[L.FoodQueryStatus] = AnimalLayout.QueryWait;
        _g.Components[(10, AnimalComponents.Saved)][L.WillEat] = 1;
        _g.Components[(10, AnimalComponents.Baby)] = new byte[40];

        var a = Animals.Find(new EntityId(10))!;
        Assert.Equal(AnimalKind.Cat, a.Kind);
        Assert.Equal("Cat", a.KindName);
        Assert.True(a.IsPet);
        Assert.True(a.Baby);
        Assert.Equal(AnimalState.Sleep, a.State);
        Assert.Equal(AnimalNeeds.Shelter | AnimalNeeds.Food, a.Needs);
        Assert.True(a.Hungry);
        Assert.False(a.Sheltered);
        Assert.True(a.MealDue);
        Assert.Equal([new EntityId(101), new EntityId(102)], a.Feeders);
        Assert.Equal(AnimalSearch.Running, a.FeederSearch);
        Assert.Equal(new EntityId(201), a.Bed);
        Assert.True(a.HasBed);
        Assert.Equal([new EntityId(202)], a.UnreachableBeds);
        Assert.Equal(new EntityId(201), a.Target);
        Assert.Equal(new WorldPosition(100, 20, 300), a.Home);
        Assert.Equal(50f, a.BedRadius);
        Assert.Equal(20f, a.SearchRadius);
        Assert.Equal("Animal 10", a.DisplayName);
    }

    [Fact]
    public void A_content_goat_without_a_bed_or_home_reads_so()
    {
        _g.Animal(11, kind: 5);
        var a = Animals.Find(new EntityId(11))!;
        Assert.Equal(AnimalKind.Goat, a.Kind);
        Assert.False(a.IsPet);
        Assert.Equal(AnimalNeeds.None, a.Needs);
        Assert.False(a.Hungry);
        Assert.True(a.Sheltered);
        Assert.False(a.HasBed);
        Assert.Empty(a.Feeders);
        Assert.Equal(AnimalSearch.Idle, a.FeederSearch);
        Assert.Null(a.Home);  // (0, 0, 0) is the game's "none"
    }

    [Fact]
    public void A_kind_or_state_this_Kiln_has_no_name_for_reads_unknown()
    {
        _g.Animal(12, kind: 14, state: 40);
        var a = Animals.Find(new EntityId(12))!;
        Assert.Equal(AnimalKind.Unknown, a.Kind);
        Assert.Equal("", a.KindName);
        Assert.True(a.IsPet);  // the game's rule: every kind above 9
        Assert.Equal(AnimalState.Unknown, a.State);
    }

    [Fact]
    public void Wild_animals_and_other_entities_are_not_tamed_animals()
    {
        _g.Animal(13, tame: false);
        _g.Animal(14);
        Assert.Null(Animals.Find(new EntityId(13)));
        Assert.Null(Animals.Find(new EntityId(99)));
        Assert.Null(Animals.Find(EntityId.None));
        Assert.Equal([new EntityId(14)], Animals.List().Select(a => a.Entity));
    }

    [Fact]
    public void Beds_and_feeders_read_with_their_kinds_and_occupant()
    {
        _g.Target(201, bed: true, occupant: 10, kinds: 1 << 10);
        _g.Target(101, bed: false, kinds: (1 << 5) | (1 << 3), available: false);
        _g.Components[(201, AnimalComponents.Shelter)] = [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0];

        var bed = Animals.Target(new EntityId(201))!;
        Assert.True(bed.IsBed);
        Assert.False(bed.IsFood);
        Assert.Equal([AnimalKind.Pet], bed.Kinds);
        Assert.True(bed.Available);
        Assert.Equal(new EntityId(10), bed.Occupant);
        Assert.True(bed.Sheltered);
        Assert.Equal(new WorldPosition(201, 10, 10), bed.Position);

        var feeder = Animals.Target(new EntityId(101))!;
        Assert.True(feeder.IsFood);
        Assert.Equal([AnimalKind.Bunny, AnimalKind.Goat], feeder.Kinds);
        Assert.False(feeder.Available);
        Assert.True(feeder.Occupant.IsNone);
        Assert.Null(feeder.Sheltered);  // no shelter check

        Assert.Equal(2, Animals.Targets().Count);
        Assert.Null(Animals.Target(new EntityId(10)));
    }

    [Theory]
    [InlineData(0, 11, true)]            // no kinds: every animal
    [InlineData(1 << 10, 11, true)]      // Pet: a cat
    [InlineData(1 << 10, 12, true)]      // Pet: a dog
    [InlineData(1 << 10, 5, false)]      // Pet: not a goat
    [InlineData(1 << 2, 5, true)]        // FarmAnimal: a goat
    [InlineData(1 << 2, 9, true)]        // FarmAnimal: a capybara
    [InlineData(1 << 2, 11, false)]      // FarmAnimal: not a cat
    [InlineData(1 << 5, 5, true)]        // Goat: a goat
    [InlineData(1 << 5, 8, false)]       // Goat: not a yak
    public void Fits_is_the_games_kinds_test(int mask, int kind, bool fits) => Assert.Equal(fits, AnimalLayout.Serves(mask, kind));

    // ---- Reset ----

    [Fact]
    public void Reset_lets_go_of_the_bed_and_feeders_and_restarts_the_searches()
    {
        var cat = _g.Animal(10, bed: 201, target: 201, feeders: [101]);
        _g.Target(201, bed: true, occupant: 10);
        _g.Target(101, bed: false, occupant: 10);
        _g.Target(203, bed: true, occupant: 11);
        _g.Animal(11, bed: 203);
        var dyn = _g.Components[(10, AnimalComponents.Dynamic)];
        FakeAnimalGame.Put(dyn, L.Unreachable, 202);
        FakeAnimalGame.Put(dyn, L.Unreachable + 48, 204);
        dyn[L.BedSearched] = 1;
        dyn[L.NextBedSearch] = 0x7f;
        dyn[L.PathIndex] = 3;

        var r = Done(Animals.Reset(cat));

        Assert.True(r.Ok, r.Reason);
        Assert.Equal(cat, r.Animal);
        Assert.Equal(0u, _g.U32(10, AnimalComponents.Common, L.BedId));
        Assert.Equal(0u, _g.U32(10, AnimalComponents.Common, L.TargetId));
        Assert.Equal(0u, _g.U32(201, AnimalComponents.Target, L.Occupant));
        Assert.Equal(0u, _g.U32(101, AnimalComponents.Target, L.Occupant));
        Assert.Equal(11u, _g.U32(203, AnimalComponents.Target, L.Occupant));  // another animal's bed is not touched
        Assert.Equal(203u, _g.U32(11, AnimalComponents.Common, L.BedId));
        Assert.All(dyn.AsSpan(L.Unreachable, 64).ToArray(), b => Assert.Equal(0, b));
        Assert.Equal(0, dyn[L.BedSearched]);
        Assert.Equal(0, dyn[L.NextBedSearch]);
        Assert.Equal(0u, _g.U32(10, AnimalComponents.Common, L.CommonQueryId));     // the bed search asks anew
        Assert.Equal(0u, _g.U32(10, AnimalComponents.Common, L.PreviousTargetId));  // and may find its old bed again
        Assert.Equal(AnimalLayout.QueryWait, dyn[L.FoodQueryStatus]);  // a new feeder search at the next step
        Assert.Equal(AnimalLayout.QueryIdle, dyn[L.PathQueryStatus]);
        Assert.Equal(0, dyn[L.PathIndex]);
        Assert.Equal(101u, _g.U32(10, AnimalComponents.Dynamic, L.FoodTargets));  // the new search replaces them
        Assert.Equal(4, r.Writes.Count);  // DynamicAnimal, NpcCommon, the bed and the feeder
    }

    [Fact]
    public void Reset_ends_a_running_feeder_search_the_games_own_way()
    {
        var cat = _g.Animal(10);
        var dyn = _g.Components[(10, AnimalComponents.Dynamic)];
        dyn[L.FoodQueryStatus] = AnimalLayout.QueryWait;
        FakeAnimalGame.Put(dyn, L.FoodQueryId, 77);
        dyn[L.PathQueryStatus] = AnimalLayout.QueryWait;
        FakeAnimalGame.Put(dyn, L.PathQueryId, 78);

        Assert.True(Done(Animals.Reset(cat)).Ok);

        // status 3 with its id kept: the game cancels the query, clears the id and searches again after it
        Assert.Equal(AnimalLayout.QueryCancel, dyn[L.FoodQueryStatus]);
        Assert.Equal(AnimalLayout.QueryCancel, dyn[L.PathQueryStatus]);
        Assert.Equal(77u, _g.U32(10, AnimalComponents.Dynamic, L.FoodQueryId));
        Assert.Equal(78u, _g.U32(10, AnimalComponents.Dynamic, L.PathQueryId));
        Assert.Equal(AnimalSearch.Ending, Animals.Find(cat)!.FeederSearch);
    }

    [Fact]
    public void Reset_keeping_the_bed_keeps_both_ends_of_it()
    {
        var cat = _g.Animal(10, bed: 201, target: 201);
        _g.Target(201, bed: true, occupant: 10);
        _g.Target(101, bed: false, occupant: 10);

        var r = Done(Animals.Reset(cat, keepBed: true));

        Assert.True(r.Ok, r.Reason);
        Assert.Equal(201u, _g.U32(10, AnimalComponents.Common, L.BedId));
        Assert.Equal(201u, _g.U32(10, AnimalComponents.Common, L.TargetId));
        Assert.Equal(10u, _g.U32(201, AnimalComponents.Target, L.Occupant));
        Assert.Equal(0u, _g.U32(101, AnimalComponents.Target, L.Occupant));
        Assert.Equal(0u, _g.U32(10, AnimalComponents.Common, L.CommonQueryId));
    }

    [Fact]
    public void Reset_writes_on_the_live_bytes_a_feeder_the_game_gave_to_another_animal_meanwhile_stays_his()
    {
        var cat = _g.Animal(10);
        _g.Target(101, bed: false, occupant: 10);
        var t = Animals.Reset(cat);
        FakeAnimalGame.Put(_g.Components[(101, AnimalComponents.Target)], L.Occupant, 11);  // the game, before the write runs
        Assert.True(Done(t).Ok);
        Assert.Equal(11u, _g.U32(101, AnimalComponents.Target, L.Occupant));
    }

    [Fact]
    public void A_write_the_game_could_not_take_makes_the_answer_not_ok()
    {
        var cat = _g.Animal(10);
        var t = Animals.Reset(cat);
        _g.Components.Remove((10, AnimalComponents.Common));  // the animal went away before the step
        var r = Done(t);
        Assert.False(r.Ok);
        Assert.Contains("NpcCommon", r.Reason);
    }

    [Fact]
    public void Reset_of_something_that_is_not_a_tamed_animal_is_refused_at_the_call()
    {
        _g.Animal(13, tame: false);
        Assert.Throws<ArgumentException>(() => { _ = Animals.Reset(new EntityId(13)); });
        Assert.Throws<ArgumentException>(() => { _ = Animals.Reset(new EntityId(99)); });
        Assert.Empty(_g.Edits);
    }

    // ---- beds ----

    [Fact]
    public void AssignBed_links_both_ends_frees_the_old_bed_and_displaces_the_sleeper()
    {
        var cat = _g.Animal(10, bed: 201, target: 201);
        var dog = _g.Animal(11, kind: 12, bed: 203, target: 203);
        _g.Target(201, bed: true, occupant: 10);
        var bed = _g.Target(203, bed: true, occupant: 11);

        var r = Done(Animals.AssignBed(cat, bed));

        Assert.True(r.Ok, r.Reason);
        Assert.Equal(bed, r.Bed);
        Assert.Equal(dog, r.Displaced);
        Assert.Equal(203u, _g.U32(10, AnimalComponents.Common, L.BedId));
        Assert.Equal(0u, _g.U32(10, AnimalComponents.Common, L.TargetId));  // it no longer walks to its old bed
        Assert.Equal(10u, _g.U32(203, AnimalComponents.Target, L.Occupant));
        Assert.Equal(0u, _g.U32(201, AnimalComponents.Target, L.Occupant));
        Assert.Equal(0u, _g.U32(11, AnimalComponents.Common, L.BedId));
        Assert.Equal(0u, _g.U32(11, AnimalComponents.Common, L.TargetId));
        Assert.Equal(910u, _g.U32(10, AnimalComponents.Common, L.CommonQueryId));  // AssignBed leaves the searches alone
    }

    [Fact]
    public void AssignBed_asks_no_kind_or_distance_a_cat_may_have_a_farm_pillow()
    {
        var cat = _g.Animal(10);
        var pillow = _g.Target(205, bed: true, kinds: 1 << 2);
        Assert.False(Animals.Target(pillow)!.Fits(Animals.Find(cat)!));
        var r = Done(Animals.AssignBed(cat, pillow));
        Assert.True(r.Ok, r.Reason);
        Assert.True(r.Displaced.IsNone);
        Assert.Equal(205u, _g.U32(10, AnimalComponents.Common, L.BedId));
    }

    [Fact]
    public void AssignBed_refuses_a_feeder_or_no_bed_at_the_call()
    {
        var cat = _g.Animal(10);
        var bowl = _g.Target(101, bed: false);
        Assert.Throws<ArgumentException>(() => { _ = Animals.AssignBed(cat, bowl); });
        Assert.Throws<ArgumentException>(() => { _ = Animals.AssignBed(cat, EntityId.None); });
        Assert.Throws<ArgumentException>(() => { _ = Animals.AssignBed(cat, new EntityId(500)); });
        Assert.Empty(_g.Edits);
    }

    [Fact]
    public void UnassignBed_takes_both_ends()
    {
        var cat = _g.Animal(10, bed: 201, target: 201);
        _g.Target(201, bed: true, occupant: 10);
        var r = Done(Animals.UnassignBed(cat));
        Assert.True(r.Ok, r.Reason);
        Assert.Equal(0u, _g.U32(10, AnimalComponents.Common, L.BedId));
        Assert.Equal(0u, _g.U32(10, AnimalComponents.Common, L.TargetId));
        Assert.Equal(0u, _g.U32(201, AnimalComponents.Target, L.Occupant));
        Assert.False(Animals.Find(cat)!.HasBed);
    }

    // ---- home ----

    [Fact]
    public void SetHome_writes_the_saved_home()
    {
        var cat = _g.Animal(10, home: (1, 2, 3));
        Assert.True(Done(Animals.SetHome(cat, new WorldPosition(3800.5, 835, 1624.25))).Ok);
        Assert.Equal(new WorldPosition(3800.5, 835, 1624.25), Animals.Find(cat)!.Home);
    }

    [Theory]
    [InlineData(double.NaN, 100, 100)]
    [InlineData(0, 0, 0)]
    [InlineData(-600, 100, 100)]
    [InlineData(100, 3_100, 100)]
    public void SetHome_refuses_a_place_that_is_no_home(double x, double y, double z)
    {
        var cat = _g.Animal(10);
        Assert.Throws<ArgumentException>(() => { _ = Animals.SetHome(cat, new WorldPosition(x, y, z)); });
        Assert.Empty(_g.Edits);
    }

    // ---- capabilities ----

    [Fact]
    public void Without_the_layout_every_call_says_animals_read_is_off()
    {
        _g.LayoutValue = null;
        _g.LayoutWhy = "kiln.types is not running";
        var e = Assert.Throws<KilnUnavailableException>(() => Animals.List());
        Assert.Equal(Animals.ReadCapability, e.Capability);
        Assert.Throws<KilnUnavailableException>(() => { _ = Animals.Reset(new EntityId(10)); });
        Assert.False(Animals.CanRead);
        Assert.False(Animals.CanWrite);
    }

    [Fact]
    public void Without_declared_writes_the_reads_work_and_the_writes_say_animals_write_is_off()
    {
        _g.Writable = false;
        var cat = _g.Animal(10);
        Assert.Single(Animals.List());
        var e = Assert.Throws<KilnUnavailableException>(() => { _ = Animals.Reset(cat); });
        Assert.Equal(Animals.WriteCapability, e.Capability);
        Assert.True(Animals.CanRead);
        Assert.False(Animals.CanWrite);
        Assert.Empty(_g.Edits);
    }
}

[CollectionDefinition("Animals", DisableParallelization = true)]
public sealed class AnimalsCollection;
