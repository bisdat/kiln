// SPDX-License-Identifier: MIT
// AnimalProduce offline, over a made-up world that holds the game's refill as the server program has it
// (docs/re/taming.md 10): a per-entity countdown in nanoseconds, the template's cycle and items. The reads, the time left,
// an animal's own cycle and a template's defaults go to their seams; the speed factor's watch rescales the remaining time
// once per cycle (and when a factor changes or its mod unloads). What the game does with the writes is the lab probe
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
    private readonly ModContext _b = HostAccess.CreateContext(new ModInfo("other", "Other", "1.0.0", Path.GetTempPath()), 92, Path.GetTempPath());
    private ulong _step;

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
        Tick();   // the world runs: its first look took the loaded producers as they were (no factor yet)
    }

    public void Dispose()
    {
        ModContext.CurrentMod = _previous;
        ProduceRuntime.Reset();
        DisplayNames.ResetForTests();
        Kiln.Backend.Current = _was;
    }

    private void Tick(int looks = 1)
    {
        for (var i = 0; i < looks; i++)
        {
            _step += 5;
            ProduceRuntime.Tick(_step);
        }
    }

    private static void As(ModContext mod, Action a)
    {
        var was = ModContext.CurrentMod;
        ModContext.CurrentMod = mod;
        try { a(); }
        finally { ModContext.CurrentMod = was; }
    }

    [Fact]
    public void A_tame_goat_reads_its_milk_its_cycle_and_the_time_left()
    {
        _w.Bags[Tame] = new() { [Milk] = 3 };
        var s = AnimalProduce.Read(Tame)!;
        Assert.Equal((Goat, TimeSpan.FromSeconds(600), TimeSpan.FromSeconds(300), false), (s.Template, s.Cycle, s.TimeLeft, s.Due));
        Assert.Equal((true, true, ProducerKinds.TamedAnimals, false, 1.0), (s.IsTamed, s.IsAnimal, s.ProducerKind, s.OwnCycle, s.Speed));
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
    public void A_speed_factor_divides_the_running_cycle_once_and_every_new_one()
    {
        AnimalProduce.SetSpeed(2);
        Tick();
        Assert.Equal(150 * S, _w.Timers[Tame]);                       // 300 s left at twice the pace
        Assert.Equal(300 * S, _w.Timers[Wild]);                       // a wild goat is not a tame animal
        Tick(3);
        Assert.Single(_w.Writes);                                      // once per cycle, not every look
        _w.Run(Tame, 100 * S);
        Tick();
        Assert.Equal(50 * S, _w.Timers[Tame]);
        Assert.Single(_w.Writes);
        _w.Run(Tame, 60 * S);                                          // the refill: the game starts the next 600 s
        Tick();
        Assert.True(_w.Timers[Tame] is > 299 * S and <= 300 * S);
        Assert.Equal(2.0, AnimalProduce.Read(Tame)!.Speed);
    }

    [Fact]
    public void Factors_of_mods_multiply_and_a_mods_own_for_an_animal_replaces_its_world_wide_one()
    {
        AnimalProduce.SetSpeed(2);
        As(_b, () => AnimalProduce.SetSpeed(1.5, ProducerKinds.Animals));
        Assert.Equal(3.0, AnimalProduce.Speed(Tame), 9);
        Assert.Equal(1.5, AnimalProduce.Speed(Wild), 9);
        AnimalProduce.SetSpeed(Tame, 4);
        Assert.Equal(6.0, AnimalProduce.Speed(Tame), 9);
        AnimalProduce.ClearSpeed(Tame);
        Assert.Equal(3.0, AnimalProduce.Speed(Tame), 9);
        Tick();
        Assert.Equal(100 * S, _w.Timers[Tame]);
        Assert.Equal(200 * S, _w.Timers[Wild]);
        Assert.Equal(60 * S, _w.Timers[Tree]);                        // nobody's factor reaches a tree
    }

    [Fact]
    public void A_mods_factors_go_when_it_unloads_and_the_running_cycle_is_restored()
    {
        AnimalProduce.SetSpeed(Tame, 2);
        Tick();
        Assert.Equal(150 * S, _w.Timers[Tame]);
        _w.Run(Tame, 50 * S);
        ModContext.CurrentMod = null;
        _a.Retire();
        Assert.Equal(1.0, AnimalProduce.Speed(Tame));
        Tick();
        Assert.Equal(200 * S, _w.Timers[Tame]);                       // 100 s left at twice the pace = 200 s at the game's
        var writes = _w.Writes.Count;
        Tick(3);
        Assert.Equal(writes, _w.Writes.Count);                         // nothing more to do
        Assert.Empty(ProduceRuntime.Applied);
    }

    [Fact]
    public void Changing_a_factor_mid_cycle_rescales_what_is_left()
    {
        AnimalProduce.SetSpeed(2);
        Tick();
        Assert.Equal(150 * S, _w.Timers[Tame]);
        AnimalProduce.SetSpeed(4);
        Tick();
        Assert.Equal(75 * S, _w.Timers[Tame]);
        AnimalProduce.SetSpeed(1);                                     // the mod's world-wide factor is off
        Tick();
        Assert.Equal(300 * S, _w.Timers[Tame]);
    }

    [Fact]
    public void A_time_the_mod_sets_is_kept_and_the_factor_applies_from_the_next_cycle()
    {
        AnimalProduce.SetSpeed(2);
        Tick();
        AnimalProduce.SetTimeLeft(Tame, TimeSpan.FromSeconds(10));
        Tick(2);
        Assert.Equal(10 * S, _w.Timers[Tame]);
        _w.Run(Tame, 10 * S);                                          // refill, next cycle 600 s
        Tick();
        Assert.True(_w.Timers[Tame] is > 299 * S and <= 300 * S);
    }

    [Fact]
    public void A_due_or_waiting_refill_is_left_alone_and_a_gone_producer_takes_its_factors_with_it()
    {
        _w.Timers[Tame] = -3;
        AnimalProduce.SetSpeed(Tame, 2);
        Tick();
        Assert.Equal(-3, _w.Timers[Tame]);                            // the game retries every step: never touched
        _w.Timers.Remove(Tame);
        Tick();
        Assert.Equal(1.0, AnimalProduce.Speed(Tame));                 // a later entity may get the same id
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

    [Theory]
    [InlineData(0.0)]
    [InlineData(-1.0)]
    [InlineData(double.NaN)]
    [InlineData(double.PositiveInfinity)]
    public void A_factor_is_a_finite_number_above_zero(double factor)
    {
        Assert.Throws<ArgumentOutOfRangeException>(() => AnimalProduce.SetSpeed(factor));
        Assert.Throws<ArgumentOutOfRangeException>(() => AnimalProduce.SetSpeed(Tame, factor));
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
        AnimalProduce.SetSpeed(2);
        Tick();
        Assert.Empty(_w.Writes);                                       // the watch never writes without the layout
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
    public void Factors_that_multiply_past_a_double_stay_a_finite_number_above_zero()
    {
        AnimalProduce.SetSpeed(1e200);
        As(_b, () => AnimalProduce.SetSpeed(1e200));
        Assert.Equal(double.MaxValue, AnimalProduce.Speed(Tame));     // not infinity
        Tick();
        Assert.Equal(1, _w.Timers[Tame]);                              // as soon as the game allows
        AnimalProduce.SetSpeed(1e-200);
        As(_b, () => AnimalProduce.SetSpeed(1e-200));
        Assert.Equal(double.Epsilon, AnimalProduce.Speed(Tame));      // not 0
        _w.Timers[Tame] = 300 * S;
        Tick();                                                        // a new cycle (300 s > 1 ns): scaled from its whole wait
        Assert.Equal(long.MaxValue / 2, _w.Timers[Tame]);              // as late as a timer goes
        As(_b, () => AnimalProduce.SetSpeed(1));
        AnimalProduce.SetSpeed(1);
        Tick();
        Assert.True(_w.Timers[Tame] > 0);                              // back down, never 0 or below
        Assert.All(_w.Writes, w => Assert.True(w.Item2 > 0));
    }

    [Fact]
    public void A_short_scaled_cycle_is_caught_within_a_step_of_its_start()
    {
        // a 1 s own cycle at speed 4 on a 25 steps/s server: 0.25 s, i.e. 6.25 steps. Seen in the step it starts, it
        // refills every 7 steps (35 refills in 10 s); a look every 5 steps alone lets a new cycle run up to 4 steps
        // unscaled (7 to 10 steps a cycle: about 25)
        const long dt = S / 25;
        _w.Own[Tame] = 1;
        _w.Timers[Tame] = S;
        AnimalProduce.SetSpeed(Tame, 4);
        for (var i = 0; i < 250; i++)
        {
            _w.Step(Tame, dt);
            ProduceRuntime.Tick(++_step);
        }
        Assert.InRange(_w.Refills, 34, 36);
    }

    [Fact]
    public void Repeated_short_times_left_each_end_in_a_refill_and_a_whole_scaled_cycle()
    {
        const long dt = S / 25;
        AnimalProduce.SetSpeed(Tame, 2);
        Tick();
        for (var round = 1; round <= 3; round++)
        {
            AnimalProduce.SetTimeLeft(Tame, TimeSpan.FromSeconds(0.2));
            for (var i = 0; i < 10; i++)
            {
                _w.Step(Tame, dt);
                ProduceRuntime.Tick(++_step);
            }
            Assert.Equal(round, _w.Refills);
            Assert.InRange(_w.Timers[Tame], 290 * S, 300 * S);        // the next 600 s cycle at speed 2
        }
    }

    [Fact]
    public void A_new_world_drops_the_per_producer_state_and_factors_of_the_last_one()
    {
        long session = 1;
        ProduceRuntime.Session = () => session;
        Tick();
        AnimalProduce.SetSpeed(Tame, 2);
        Tick();
        Assert.Equal(150 * S, _w.Timers[Tame]);
        session = 2;                                                   // a load: the same ids name other entities now
        _w.Timers[Tame] = 400 * S;
        Tick();
        Assert.Equal(1.0, AnimalProduce.Speed(Tame));
        Assert.Equal(400 * S, _w.Timers[Tame]);
        Assert.Empty(ProduceRuntime.Applied);
    }

    [Fact]
    public void After_a_load_every_producer_starts_a_whole_cycle_which_the_factor_in_force_scales()
    {
        // the game's save does not keep DynamicInteractionLootRefill (docs/re/taming.md 10, lab): a loaded producer has
        // no timer (0), takes a whole cycle at its first step and counts it at the game's pace until Kiln's first look
        long session = 1;
        ProduceRuntime.Session = () => session;
        Tick();
        AnimalProduce.SetSpeed(2);                                     // the mod's OnLoad, before the world's first look
        session = 2;
        _w.Timers[Tame] = 0;
        _w.Step(Tame, S / 25);                                         // 600 s
        _w.Run(Tame, 10 * S);                                          // 590 s: steps before Kiln's first look
        Tick();
        Assert.Equal(295 * S, _w.Timers[Tame]);                        // what is left of the first cycle, at speed 2
        var e = new EntityId(304);
        _w.Add(e, Goat, 0, tame: true);                                // a producer Kiln sees before its first cycle
        Tick();
        Assert.Equal(0, _w.Timers[e]);                                 // never 0 written over, nothing to scale yet
        _w.Step(e, S / 25);
        Tick(10);                                                      // a world-wide factor finds new producers within 50 steps
        Assert.Equal(300 * S, _w.Timers[e]);
    }

    [Fact]
    public void A_failed_write_keeps_what_the_game_holds_so_the_next_cycle_is_still_seen()
    {
        AnimalProduce.SetSpeed(2);
        Tick();
        Assert.Equal(150 * S, _w.Timers[Tame]);
        _w.FailWrites.Add(Tame);
        AnimalProduce.SetSpeed(0.5);
        Tick();                                                        // 600 s wanted, not written
        Assert.Equal(150 * S, _w.Timers[Tame]);
        _w.FailWrites.Remove(Tame);
        _w.Run(Tame, 150 * S);                                         // the refill: a whole 600 s cycle
        Tick();
        Assert.Equal(1200 * S, _w.Timers[Tame]);                       // 600 s at half the pace, not 2400
    }

    [Fact]
    public void A_mod_that_unloaded_cannot_leave_a_factor_behind()
    {
        AnimalProduce.SetSpeed(Tame, 2);
        ModContext.CurrentMod = null;
        _a.Retire();
        ModContext.CurrentMod = _a;                                    // its code still runs (a late continuation)
        Assert.Throws<InvalidOperationException>(() => AnimalProduce.SetSpeed(Tame, 3));
        Assert.Throws<InvalidOperationException>(() => AnimalProduce.SetSpeed(3));
        AnimalProduce.ClearSpeed(Tame);                                // taking off what it no longer has is fine
        Assert.Equal(1.0, AnimalProduce.Speed(Tame));
    }
}
