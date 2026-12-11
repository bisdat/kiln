// SPDX-License-Identifier: MIT
// AnimalProduce offline, over a made-up world that holds the game's refill as the server program has it
// (docs/re/taming.md 10): a per-entity countdown in nanoseconds, the template's cycle and items. The reads, the time left,
// an animal's own cycle and a template's defaults go to their seams; a speed rule of a mod's own built on Read and SetTimeLeft
// (the docs' recipe) scales each new cycle once. What the game does with the writes is the lab probe
// mods/tests/animal-produce-test.
using Kiln;
using Xunit;

namespace Kiln.TamingTests;

[Collection("TamingCaps")]   // Backend.Current and the runtimes' seams are process-wide
public sealed class AnimalProduceTests : IDisposable
{
    private static readonly Guid Goat = Guid.Parse("1a2d46a7-0000-4000-8000-000000000001");
    private static readonly Guid Palm = Guid.Parse("133919d1-0000-4000-8000-000000000002");
    private static readonly ItemId Milk = new(2873455991);   // Food_T1_raw_hydration_Milk, "Milk" in Kiln.Items' items.tsv
    private static readonly EntityId Tame = new(301), Wild = new(302), Tree = new(303);
    private const long S = 1_000_000_000;

    private sealed class Backend : IKilnBackend
    {
        public string Version => "test";
        public bool IsTickThread => true;
        public bool HasFeature(string name) => false;
        public nint Service(string name, uint minVersion) => 0;
        public void Log(ulong owner, LogLevel level, string text) { }
    }

    internal sealed class FakeWorld : IProduceWorld
    {
        public readonly Dictionary<EntityId, long> Timers = new();
        public readonly HashSet<(EntityId, string)> Parts = new();
        public readonly Dictionary<EntityId, Guid> Templates = new();
        public readonly Dictionary<Guid, ProduceTemplate> Data = new();
        public readonly Dictionary<EntityId, double> Own = new();
        public readonly Dictionary<EntityId, Dictionary<ItemId, int>> Bags = new();
        public readonly List<(EntityId, long)> Writes = new();
        public readonly List<(Guid, string, string)> TemplateWrites = new();
        public readonly List<(Guid, string, ItemId)> ItemWrites = new();
        public readonly List<Guid> TemplateResets = new();
        public readonly HashSet<EntityId> Unhappy = new();
        public readonly HashSet<EntityId> FailWrites = new();
        public int Refills;

        public IReadOnlyList<EntityId> Producers() => Timers.Keys.ToList();
        public long? Timer(EntityId e) => Timers.TryGetValue(e, out var t) ? t : null;

        public bool SetTimer(EntityId e, long ns)
        {
            if (!Timers.ContainsKey(e) || FailWrites.Contains(e)) return false;
            Timers[e] = ns;
            Writes.Add((e, ns));
            return true;
        }

        public bool Has(EntityId e, string component) => Parts.Contains((e, component));
        public Guid? TemplateOf(EntityId e) => Templates.TryGetValue(e, out var g) ? g : null;

        public (double Seconds, bool Own)? EntityCycle(EntityId e) =>
            Own.TryGetValue(e, out var s) ? (s, true) : Templates.TryGetValue(e, out var g) && Data.TryGetValue(g, out var t) ? (t.Cycle.TotalSeconds, false) : null;

        public void SetEntityCycle(EntityId e, double seconds) => Own[e] = seconds;
        public void ResetEntityCycle(EntityId e) => Own.Remove(e);
        public ProduceTemplate? Template(Guid template) => Data.TryGetValue(template, out var t) ? t : null;
        public void SetTemplate(Guid template, string path, string value) => TemplateWrites.Add((template, path, value));
        public void SetTemplateItem(Guid template, string path, ItemId item) => ItemWrites.Add((template, path, item));

        public bool ResetTemplate(Guid template)
        {
            TemplateResets.Add(template);
            return true;
        }

        public WorldPosition? Position(EntityId e) => new WorldPosition(1, 2, 3);
        public (string Name, DisplayNameSource Source) NameOf(EntityId e) => ($"Animal {e.Value}", DisplayNameSource.Catalog);
        public IReadOnlyDictionary<ItemId, int>? Stored(EntityId e) => Bags.TryGetValue(e, out var b) ? b : null;
        public bool Paused(EntityId e) => Unhappy.Contains(e);

        public void Add(EntityId e, Guid template, long timer, bool tame = false, bool wild = false)
        {
            Timers[e] = timer;
            Templates[e] = template;
            if (tame) Parts.Add((e, "IsTame"));
            if (tame || wild) Parts.Add((e, "DynamicWildlife"));
        }

        /// <summary>The game's program for one stretch of time: the countdown, a refill at 0 and the next cycle from the
        /// cycle the entity reads (docs/re/taming.md 10).</summary>
        public void Run(EntityId e, long ns)
        {
            var t = Timers[e] - ns;
            if (t <= 0) t = (long)(EntityCycle(e)!.Value.Seconds * S);
            Timers[e] = t;
        }

        /// <summary>One step of the game's program for an entity, as the server has it: a timer of 0 takes a whole cycle
        /// and nothing else happens; else it goes down by the step's time and at 0 or less the refill runs and the next
        /// cycle starts (docs/re/taming.md 10).</summary>
        public void Step(EntityId e, long dt)
        {
            var t = Timers[e];
            if (t == 0) { Timers[e] = (long)(EntityCycle(e)!.Value.Seconds * S); return; }
            t -= dt;
            if (t <= 0)
            {
                Refills++;
                t = (long)(EntityCycle(e)!.Value.Seconds * S);
            }
            Timers[e] = t;
        }
    }

    private readonly FakeWorld _w = new();
    private readonly IKilnBackend _was = Kiln.Backend.Current;
    private readonly ModContext? _previous = ModContext.CurrentMod;
    private readonly ModContext _a = HostAccess.CreateContext(new ModInfo("recruitment", "Recruitment Rewards", "1.0.0", Path.GetTempPath()), 91, Path.GetTempPath());

    public AnimalProduceTests()
    {
        Kiln.Backend.Current = new Backend();
        DisplayNames.EnglishOverride = _ => null;
        ProduceRuntime.Reset();
        ProduceRuntime.World = _w;
        ProduceRuntime.Available = () => true;
        ProduceRuntime.TimerLayout = () => new(8, [0]);
        _w.Data[Goat] = new ProduceTemplate(Goat, TimeSpan.FromSeconds(600), [new ProduceItem(Milk, 1, 8)])
        { DisplayName = "Goat", DisplayNameSource = DisplayNameSource.Catalog };
        _w.Data[Palm] = new ProduceTemplate(Palm, TimeSpan.FromSeconds(120), [new ProduceItem(new ItemId(77), 4, 12)]);
        _w.Add(Tame, Goat, 300 * S, tame: true);
        _w.Add(Wild, Goat, 300 * S, wild: true);
        _w.Add(Tree, Palm, 60 * S);
        ModContext.CurrentMod = _a;
    }

    public void Dispose()
    {
        ModContext.CurrentMod = _previous;
        ProduceRuntime.Reset();
        DisplayNames.ResetForTests();
        Kiln.Backend.Current = _was;
    }

    [Fact]
    public void A_tame_goat_reads_its_milk_its_cycle_and_the_time_left()
    {
        _w.Bags[Tame] = new() { [Milk] = 3 };
        var s = AnimalProduce.Read(Tame)!;
        Assert.Equal((Goat, TimeSpan.FromSeconds(600), TimeSpan.FromSeconds(300), false), (s.Template, s.Cycle, s.TimeLeft, s.Due));
        Assert.Equal((true, true, ProducerKinds.TamedAnimals, false), (s.IsTamed, s.IsAnimal, s.ProducerKind, s.OwnCycle));
        Assert.Equal(TimeSpan.FromSeconds(600), s.TemplateCycle);
        var milk = Assert.Single(s.Items);
        Assert.Equal((Milk, 1, 8, (int?)3), (milk.Item, milk.PerCycle, milk.Max, milk.Stored));
        Assert.Equal("Milk", milk.DisplayName);                       // never null: Kiln's catalog name of the item
        Assert.Equal("Animal 301", s.DisplayName);
        Assert.Null(AnimalProduce.Read(new EntityId(999)));            // no refill: no producer
        _w.Timers[Tame] = -2;
        Assert.True(AnimalProduce.Read(Tame)!.Due);                    // due, or waiting for room
    }

    [Fact]
    public void An_item_no_source_names_still_has_a_name_and_a_template_reads_without_an_entity()
    {
        var t = AnimalProduce.Template(Palm)!;
        Assert.Equal("Item 0000004d", t.Items[0].DisplayName);
        Assert.Null(t.Items[0].Stored);
        Assert.Null(AnimalProduce.Template(Guid.NewGuid()));
        Assert.Equal("Nothing", new ProduceItem(ItemId.None, 1, 1).DisplayName);
    }

    [Fact]
    public void All_lists_tame_animals_by_default_and_the_other_kinds_when_asked()
    {
        Assert.Equal([Tame], AnimalProduce.All().Select(x => x.Entity));
        Assert.Equal([Tame, Wild], AnimalProduce.All(ProducerKinds.Animals).Select(x => x.Entity).OrderBy(x => x.Value));
        Assert.Equal([Tree], AnimalProduce.All(ProducerKinds.Other).Select(x => x.Entity));
        Assert.Equal(3, AnimalProduce.All(ProducerKinds.All).Count);
    }

    [Fact]
    public void The_time_left_is_written_as_given_and_never_as_zero()
    {
        Assert.True(AnimalProduce.SetTimeLeft(Tame, TimeSpan.FromSeconds(5)));
        Assert.Equal(5 * S, _w.Timers[Tame]);
        Assert.True(AnimalProduce.SetTimeLeft(Tame, TimeSpan.Zero));
        Assert.Equal(-1, _w.Timers[Tame]);                             // 0 is the game's "no timer yet": a whole new cycle
        Assert.False(AnimalProduce.SetTimeLeft(new EntityId(999), TimeSpan.FromSeconds(1)));
    }

    [Fact]
    public void An_animals_own_cycle_and_a_templates_defaults_go_to_the_game_as_the_mods_layers()
    {
        AnimalProduce.SetCycle(Tame, TimeSpan.FromSeconds(30));
        var s = AnimalProduce.Read(Tame)!;
        Assert.Equal((TimeSpan.FromSeconds(30), true, (TimeSpan?)TimeSpan.FromSeconds(600)), (s.Cycle, s.OwnCycle, s.TemplateCycle));
        AnimalProduce.ResetCycle(Tame);
        Assert.False(AnimalProduce.Read(Tame)!.OwnCycle);
        Assert.Throws<ArgumentException>(() => AnimalProduce.SetCycle(new EntityId(999), TimeSpan.FromSeconds(30)));

        AnimalProduce.SetTemplateCycle(Goat, TimeSpan.FromMinutes(5));
        AnimalProduce.SetTemplateItem(Goat, 0, perCycle: 2, max: 16);
        AnimalProduce.SetTemplateItem(Goat, 0, item: new ItemId(1979607477));
        Assert.Equal(
            [(Goat, "InteractionLootRefill.waitTime", "300"), (Goat, "InteractionLootRefill.items[0].refillCount", "2"),
             (Goat, "InteractionLootRefill.items[0].maxCount", "16")], _w.TemplateWrites);
        Assert.Equal([(Goat, "InteractionLootRefill.items[0].lootableItemRef", new ItemId(1979607477))], _w.ItemWrites);
        Assert.True(AnimalProduce.ResetTemplate(Goat));
        Assert.Throws<ArgumentOutOfRangeException>(() => AnimalProduce.SetTemplateItem(Goat, 1, perCycle: 1));
        Assert.Throws<ArgumentOutOfRangeException>(() => AnimalProduce.SetTemplateItem(Goat, 0, perCycle: -1));
        Assert.Throws<ArgumentException>(() => AnimalProduce.SetTemplateItem(Guid.NewGuid(), 0, perCycle: 1));
    }

    [Fact]
    public void A_zero_cycle_is_refused_because_the_game_takes_it_as_never()
    {
        Assert.Throws<ArgumentOutOfRangeException>(() => AnimalProduce.SetCycle(Tame, TimeSpan.Zero));
        Assert.Throws<ArgumentOutOfRangeException>(() => AnimalProduce.SetTemplateCycle(Goat, TimeSpan.FromSeconds(-1)));
        Assert.Empty(_w.TemplateWrites);
    }

    [Fact]
    public void Without_the_capability_the_reads_say_why_and_another_builds_layout_is_refused()
    {
        ProduceRuntime.Available = () => false;
        Assert.False(AnimalProduce.Available);
        Assert.Throws<KilnUnavailableException>(() => AnimalProduce.All());
        Assert.Throws<KilnUnavailableException>(() => AnimalProduce.Read(Tame));
        ProduceRuntime.Available = () => true;
        ProduceRuntime.TimerLayout = () => new(0, [], "kiln.types has no readable keen::ecs::DynamicInteractionLootRefill struct on this build");
        var e = Assert.Throws<KilnUnavailableException>(() => AnimalProduce.SetTimeLeft(Tame, TimeSpan.FromSeconds(1)));
        Assert.Contains("DynamicInteractionLootRefill", e.Message);
        Assert.Empty(_w.Writes);                                       // nothing written without the layout
    }

    [Fact]
    public void A_paused_animal_reads_as_paused_and_a_tree_never_does()
    {
        _w.Unhappy.Add(Tame);
        _w.Unhappy.Add(Tree);                                          // no actor: the game never pauses a tree
        Assert.True(AnimalProduce.Read(Tame)!.Paused);
        Assert.False(AnimalProduce.Read(Wild)!.Paused);
        Assert.False(AnimalProduce.Read(Tree)!.Paused);
    }

    [Fact]
    public void Repeated_short_times_left_each_end_in_a_refill_and_a_whole_cycle()
    {
        const long dt = S / 25;
        for (var round = 1; round <= 3; round++)
        {
            AnimalProduce.SetTimeLeft(Tame, TimeSpan.FromSeconds(0.2));
            for (var i = 0; i < 10; i++) _w.Step(Tame, dt);
            Assert.Equal(round, _w.Refills);
            Assert.InRange(_w.Timers[Tame], 590 * S, 600 * S);        // the game's next whole 600 s cycle
        }
    }

    [Fact]
    public void A_speed_of_your_own_built_on_Read_and_SetTimeLeft_scales_each_new_cycle_once()
    {
        // the docs' recipe (taming.md "A speed of your own"): a time left that went up since the last look is a new cycle
        const long dt = S / 25;
        const double factor = 2;
        var last = TimeSpan.MaxValue;
        void Look()
        {
            var a = AnimalProduce.Read(Tame)!;
            if (a.TimeLeft > last) AnimalProduce.SetTimeLeft(Tame, a.TimeLeft / factor);
            last = AnimalProduce.Read(Tame)!.TimeLeft;
        }
        Look();                                                        // the running cycle: no record, left as it is
        Assert.Equal(300 * S, _w.Timers[Tame]);
        AnimalProduce.SetTimeLeft(Tame, TimeSpan.FromSeconds(0.1));
        Look();
        for (var i = 0; i < 5; i++) { _w.Step(Tame, dt); Look(); }     // refill, the game's whole 600 s cycle, scaled once
        Assert.Equal(1, _w.Refills);
        Assert.InRange(_w.Timers[Tame], 299 * S, 300 * S);
        var writes = _w.Writes.Count;
        for (var i = 0; i < 50; i++) { _w.Step(Tame, dt); Look(); }    // counting down: no more writes
        Assert.Equal(writes, _w.Writes.Count);
    }

}
