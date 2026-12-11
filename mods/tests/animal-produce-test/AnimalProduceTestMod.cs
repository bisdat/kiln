// SPDX-License-Identifier: MIT
// Lab probe of farm-animal produce (docs/re/taming.md 10) against the game's own interaction_loot_refill, in two phases
// around a server restart.
//
// Phase 1 (no save-probe.json in the mod's data folder):
// - farm goats (PLACEMENT_HELPER_T1_Animal_Farm_Goat: IsTame, Milk +1 every 600 s up to 8) spawned FAR (300 m) from the
//   only player (a lab bot): the game's animal behaviour, which turns a farm animal Unhappy while it lacks a sheltered bed
//   or food (the refill then stands still), pauses beyond 150 m of every player, so these goats stay happy and every
//   timing check is deterministic: the countdown, SetTimeLeft ending in a refill and a whole new cycle, three short
//   times left in a row, a speed factor on the running and the next cycle, a short own cycle refilling again and again
//   with a speed factor on, a template's cycle and count (+2) refilling by itself;
// - a player-planted date palm (no actor: never paused) next to the bot: a short template cycle with a world-wide speed
//   factor and a count edit (+2) refilling again and again;
// - a farm goat and a wild goat next to the bot: Unhappy, Paused, and no refill whatever Kiln writes;
// - the save bits: the game's save and replication do not track DynamicInteractionLootRefill (kiln.world);
// - the save probe: two palms, a goat and a refill chest placed with Kiln.Build next to a Flame Altar (the world's own
//   base when a copied save has one near the ground spot) get distinctive times left (one through a speed factor); their
//   template, place and time go to save-probe.json. The driver then stops the server (SIGINT: the game saves).
// Phase 2 (the file is there): a world-wide factor 2 for Other producers is set in OnLoad; the probe looks for the
// producers again and compares their time left with a whole new cycle. In the dev.32 labs the game saved none of them
// (only a player's own placement in a real base is saved): phase 2 then says INCONCLUSIVE and checks nothing.
// Lines "animal-produce: PASS/FAIL/OBS ...", "animal-produce phase 1 done: N PASS, M FAIL" and
// "animal-produce done: N PASS, M FAIL" in kiln.log.
using System.Text.Json;
using Kiln;

namespace AnimalProduceTest;

public sealed class AnimalProduceTestMod : Mod
{
    private const string FarmGoat = "PLACEMENT_HELPER_T1_Animal_Farm_Goat";
    private const string WildGoat = "Animal_Wildlife_T1_Goat_AG2";
    private const string Palm = "Scatter_Loot_Desert_Above_Datepalm_01_e_fruits_harvest_PlayerPlanted_Refill";
    private const string Chest = "Prop_Chest_Cheat_Refill_a_Wood";   // a test chest of the game's: six blocks +1000 every 1 s
    private static readonly ItemId Milk = new(2873455991);
    private static readonly WorldPosition GroundSpot = new(3865.8, 833.0, 1433.8);   // ground in the lab world

    private int _pass, _fail;
    private bool _stop, _ran;
    private ulong _clock;   // the game's 60 Hz clock, summed over this mod's steps
    private readonly List<EntityId> _spawned = new();
    private string SaveFile => Path.Combine(Context.DataDirectory, "save-probe.json");
    private bool _phase2;

    private sealed record Saved(string Name, Guid Template, double X, double Y, double Z, double Left, double Cycle, double Speed);
    private sealed record SaveProbe(DateTime Utc, List<Saved> Producers);

    private double Now => _clock / 60.0;

    // the game's own simulation time: an untouched goat's countdown (the refill program counts by the step's time, which
    // a slow step caps; the 60 Hz clock does not), so intervals measured with it are the program's
    private EntityId _ref;
    private double Sim => AnimalProduce.Read(_ref) is { } r ? 600 - r.TimeLeft.TotalSeconds : Now;

    private void Check(bool ok, string what)
    {
        if (ok) _pass++;
        else _fail++;
        Log.Info($"animal-produce: {(ok ? "PASS" : "FAIL")} {what}");
    }

    private void Obs(string what) => Log.Info($"animal-produce: OBS {what}");

    private async Task Steps(int n)
    {
        for (var i = 0; i < n && !_stop; i++) await Context.Scheduler.NextTick();
    }

    private async Task Seconds(double s)
    {
        var end = Now + s;
        while (Now < end && !_stop) await Context.Scheduler.NextTick();
    }

    public override void OnUnload()
    {
        _stop = true;
        foreach (var e in _spawned) Spawn.Destroy(e);
    }

    public override void OnLoad()
    {
        _phase2 = File.Exists(SaveFile);
        // phase 2: a world-wide factor in force when the world starts (docs/kiln/services/taming.md "Saves")
        if (_phase2) AnimalProduce.SetSpeed(2, ProducerKinds.Other);
        Context.Tick.Pre += (in TickInfo t) =>
        {
            _clock += t.ClockDelta;
            if (_ran || t.Step % 25 != 0 || !Lifecycle.IsServerRunning || !Spawn.WorldRunning) return;
            _ran = true;
            _ = _phase2 ? Phase2() : Phase1();
        };
    }

    private static string Show(ProduceState? s) => s is null ? "no producer" :
        $"{s.DisplayName} {s.ProducerKind} cycle {s.Cycle.TotalSeconds:0.###} s (own {s.OwnCycle}, template {s.TemplateCycle?.TotalSeconds:0.###}) " +
        $"left {s.TimeLeft.TotalSeconds:0.###} s speed {s.Speed} paused {s.Paused} items [{string.Join(", ", s.Items.Select(i => $"{i.DisplayName} +{i.PerCycle}/{i.Max} holds {i.Stored}"))}]";

    private static string Mood(EntityId e) =>
        $"Unhappy {PlayerStates.Check(e, PlayerStateId.Unhappy)?.ToString() ?? "?"}, Dead {PlayerStates.Check(e, PlayerStateId.Dead)?.ToString() ?? "?"}";

    private static int Held(EntityId e) => AnimalProduce.Read(e) is { } s && s.Items.Count > 0 ? s.Items[0].Stored ?? -1 : -1;

    private static double Dist(WorldPosition a, WorldPosition b) =>
        Math.Sqrt((a.X - b.X) * (a.X - b.X) + (a.Y - b.Y) * (a.Y - b.Y) + (a.Z - b.Z) * (a.Z - b.Z));

    // waits until `until` holds or `seconds` pass; the producer's state at the end
    private async Task<ProduceState?> Until(EntityId e, double seconds, Func<ProduceState, bool> until)
    {
        var end = Now + seconds;
        ProduceState? s = null;
        while (!_stop)
        {
            s = AnimalProduce.Read(e);
            if (s is not null && until(s)) return s;
            if (Now >= end) break;
            await Steps(1);
        }
        return s;
    }

    private async Task<EntityId> Put(string template, WorldPosition at, bool saved = false)
    {
        var e = await Spawn.Entity(template, at, options: new SpawnOptions { Flags = saved ? SpawnFlags.None : SpawnFlags.Transient });
        if (!saved) _spawned.Add(e);
        await Steps(10);
        return e;
    }

    // every refill of a producer over `seconds` of simulation (a loaded server simulates less than the wall clock; at most
    // 4 times as long by the 60 Hz clock): (simulation time, how many it added, time left right after it)
    private async Task<List<(double At, int Added, double Left)>> Watch(EntityId e, double seconds)
    {
        var refills = new List<(double, int, double)>();
        var held = Held(e);
        var end = Sim + seconds;
        var giveUp = Now + 4 * seconds;
        while (Sim < end && Now < giveUp && !_stop)
        {
            await Steps(1);
            var h = Held(e);
            if (h > held) refills.Add((Sim, h - held, AnimalProduce.Read(e)?.TimeLeft.TotalSeconds ?? -1));
            held = h;
        }
        return refills;
    }

    private static string Show(List<(double At, int Added, double Left)> r) =>
        string.Join("; ", r.Select(x => $"{x.At:0.00} s +{x.Added} left {x.Left:0.###} s"));

    // every static entity within 15 m, with the parts that matter here (the save probe's evidence)
    private void DumpProps(string when, WorldPosition c)
    {
        try
        {
            var props = Build.Props(c with { X = c.X - 15, Y = c.Y - 10, Z = c.Z - 15 }, c with { X = c.X + 15, Y = c.Y + 10, Z = c.Z + 15 }, PropFilter.All);
            var saved = Build.Props(c with { X = c.X - 15, Y = c.Y - 10, Z = c.Z - 15 }, c with { X = c.X + 15, Y = c.Y + 10, Z = c.Z + 15 }, PropFilter.Saved);
            Obs($"{when}: {props.Count} static entities within 15 m ({saved.Count} of templates the game saves): " + string.Join("; ", props.Select(x =>
                $"{x.TemplateName} {x.Entity} at {x.Position} refill {World.Has(x.Entity, "DynamicInteractionLootRefill")} inventory {World.Has(x.Entity, "Inventory")} " +
                $"tame {World.Has(x.Entity, "IsTame")} saved-template {saved.Any(y => y.Entity == x.Entity)}")));
        }
        catch (Exception x) { Obs($"{when}: Build.Props: {x.GetType().Name}: {x.Message}"); }
    }

    private async Task<Player?> Bot()
    {
        Player? bot = null;
        var end = Now + 90;
        while (!_stop && bot is null && Now < end)
        {
            bot = Players.All.FirstOrDefault(p => p.InGame && p.Position is not null);
            if (bot is null) await Steps(1);
        }
        return bot;
    }

    private async Task Phase1()
    {
        try
        {
            await Steps(25 * 4);
            var bot = await Bot();
            var near = bot?.Position is { } bp ? bp with { X = bp.X + 3 } : GroundSpot;
            var far = bot?.Position is { } bp2 && Dist(bp2, GroundSpot) < 200 ? bp2 with { X = bp2.X + 320 } : GroundSpot;
            Obs(bot is null ? "no player in game after 90 s: working at the world's spot" :
                $"player {bot.Name} at {bot.Position}: near work 3 m from it, far work {Dist(bot.Position!.Value, far):0} m from it at {far}");
            Check(AnimalProduce.Available, $"taming.produce is on ({Capabilities.Why(AnimalProduce.Capability)})");
            // producers the world loaded with (a copied save's farm animals and trees): the save kept these entities
            var pre = AnimalProduce.All(ProducerKinds.All).Where(x => x.Position is not null).ToList();
            Obs($"{pre.Count} producers in the loaded world before the probe: {string.Join("; ", pre.Take(12).Select(x => $"{x.DisplayName} {x.Entity} at {x.Position} left {x.TimeLeft.TotalSeconds:0.###} s paused {x.Paused}"))}");
            var info = World.WriteInfo("DynamicInteractionLootRefill");
            Obs($"DynamicInteractionLootRefill: save-tracked {info.SaveTracked?.ToString() ?? "?"}, replicated {info.ReplicationTracked?.ToString() ?? "?"}, " +
                $"game writers [{string.Join(", ", info.GameWriters)}], size {info.ComponentSize}");
            Check(info.SaveTracked == false && info.ReplicationTracked == false,
                "the game's save and replication do not track the refill timer (DynamicInteractionLootRefill: the type's save and replication bits, through kiln.world)");

            // A. the goat basics, far from the player
            var a = await Put(FarmGoat, far);
            var b = await Put(FarmGoat, far with { Z = far.Z + 3 });
            _ref = b;
            foreach (var comp in new[] { "DynamicInteractionLootRefill", "InteractionLootRefill", "IsTame", "DynamicWildlife", "Actor", "Inventory" })
                Obs($"goat component {comp}: has {World.Has(a, comp)}, size {World.ComponentSize(a, comp)}");
            var s0 = AnimalProduce.Read(a);
            Obs($"goat A (far): {Show(s0)}; {Mood(a)}");
            Check(s0 is { IsTamed: true, ProducerKind: ProducerKinds.TamedAnimals } && s0.Items.Any(i => i.Item == Milk && i.PerCycle == 1 && i.Max == 8) &&
                  s0.TemplateCycle == TimeSpan.FromSeconds(600), "a farm goat reads as a tamed producer of Milk +1 up to 8 every 600 s");
            Check(AnimalProduce.All().Any(x => x.Entity == a) && AnimalProduce.All(ProducerKinds.Other).All(x => x.Entity != a), "All() lists it as a tamed animal, not as Other");
            Check(s0 is { Paused: false }, "a farm goat 300 m from every player is not paused (the game's animal behaviour waits for a player)");

            var left0 = s0?.TimeLeft ?? TimeSpan.Zero;
            var sim0 = Sim;
            await Seconds(4);
            var s1 = AnimalProduce.Read(a);
            var simDone = Sim - sim0;
            Obs($"after 4 s (60 Hz clock), {simDone:0.###} s of simulation: {Show(s1)}");
            Check(s1 is not null && simDone > 1 && Math.Abs((left0 - s1.TimeLeft).TotalSeconds - simDone) < 0.05,
                $"the game counts the timer down by the simulation's time ({left0.TotalSeconds:0.###} -> {s1?.TimeLeft.TotalSeconds:0.###} s, {simDone:0.###} s simulated)");

            var milk0 = Held(a);
            AnimalProduce.SetTimeLeft(a, TimeSpan.FromSeconds(2));
            var s2 = await Until(a, 15, s => s.TimeLeft > TimeSpan.FromSeconds(100));
            Obs($"after SetTimeLeft(2 s): {Show(s2)}");
            Check(s2 is not null && Held(a) == milk0 + 1, $"the refill added one Milk ({milk0} -> {Held(a)})");
            Check(s2 is not null && s2.TimeLeft > TimeSpan.FromSeconds(595), "the game started a whole 600 s cycle again");

            // repeated short times left: each one a refill and a whole new cycle
            var milkR = Held(a);
            var rounds = new List<string>();
            var allWhole = true;
            for (var r = 0; r < 3; r++)
            {
                var before = Held(a);
                AnimalProduce.SetTimeLeft(a, TimeSpan.FromSeconds(0.5));
                var sr = await Until(a, 10, s => s.TimeLeft > TimeSpan.FromSeconds(100) && Held(a) > before);
                rounds.Add($"{before} -> {Held(a)} left {sr?.TimeLeft.TotalSeconds:0.###} s");
                allWhole &= sr is not null && sr.TimeLeft > TimeSpan.FromSeconds(595);
            }
            Obs($"three SetTimeLeft(0.5 s) in a row: {string.Join("; ", rounds)}");
            Check(Held(a) == milkR + 3, $"three short times left in a row: three refills ({milkR} -> {Held(a)})");
            Check(allWhole, "each of them followed by a whole 600 s cycle");

            // B. a speed factor on the running and the next cycle
            var c = await Put(FarmGoat, far with { Z = far.Z - 3 });
            Obs($"goat C (far): {Show(AnimalProduce.Read(c))}; {Mood(c)}");
            AnimalProduce.SetSpeed(c, 2);
            await Steps(10);
            var s3 = AnimalProduce.Read(c);
            Obs($"speed 2 on the running cycle: {Show(s3)}");
            Check(s3 is not null && s3.TimeLeft < TimeSpan.FromSeconds(301) && s3.TimeLeft > TimeSpan.FromSeconds(290), "speed 2 halved the running cycle");
            var milkC = Held(c);
            AnimalProduce.SetTimeLeft(c, TimeSpan.FromSeconds(1));
            var s4 = await Until(c, 15, s => s.TimeLeft > TimeSpan.FromSeconds(100) && Held(c) > milkC);
            Obs($"the next cycle at speed 2: {Show(s4)}; {Mood(c)}");
            Check(s4 is not null && Held(c) == milkC + 1 && s4.TimeLeft > TimeSpan.FromSeconds(295) && s4.TimeLeft <= TimeSpan.FromSeconds(300),
                "after the refill the new cycle started at 300 s, not 600 s (seen within a step of its start)");
            AnimalProduce.ClearSpeed(c);
            await Steps(10);
            var s4b = AnimalProduce.Read(c);
            Check(s4b?.TimeLeft > TimeSpan.FromSeconds(590), $"clearing the factor put the running cycle back at the game's pace ({s4b?.TimeLeft.TotalSeconds:0.###} s)");

            // C. a short own cycle with a speed factor, refilling again and again
            try
            {
                var d = await Put(FarmGoat, far with { Z = far.Z - 6 });
                AnimalProduce.SetCycle(d, TimeSpan.FromSeconds(4));
                AnimalProduce.SetSpeed(d, 2);
                AnimalProduce.SetTimeLeft(d, TimeSpan.FromSeconds(0.5));
                var t0 = Sim;
                var refills = await Watch(d, 13);
                Obs($"goat D own cycle 4 s at speed 2, 13 s: {Show(refills)}; {Show(AnimalProduce.Read(d))}");
                Check(refills.Count is >= 5 and <= 7, $"goat D refilled again and again: {refills.Count} refills in 13 s (one every 2 s)");
                var gaps = refills.Zip(refills.Skip(1), (x, y) => y.At - x.At).ToList();
                var mean = gaps.Count > 0 ? gaps.Average() : 0;
                Check(gaps.Count >= 4 && mean is >= 1.95 and <= 2.1, $"one every {mean:0.###} s (own 4 s at speed 2: 2 s; gaps {string.Join(", ", gaps.Select(g => g.ToString("0.00")))})");
                Check(refills.Count > 0 && refills.All(x => x.Left is > 0 and <= 2.05), "each next cycle was scaled to at most 2 s within a step of its start");
                Check(refills.Count > 0 && refills.All(x => x.Added == 1), "each refill added one Milk");
                Obs($"(first refill {(refills.Count > 0 ? refills[0].At - t0 : -1):0.00} s after SetTimeLeft(0.5 s))");
                Check(AnimalProduce.Read(b)?.Cycle == TimeSpan.FromSeconds(600), "goat B keeps the template's 600 s");
                AnimalProduce.ResetCycle(d);
                AnimalProduce.ClearSpeed(d);
                Check(AnimalProduce.Read(d) is { OwnCycle: false } rd && rd.Cycle == TimeSpan.FromSeconds(600), "ResetCycle: goat D reads the template's 600 s again");
            }
            catch (Exception x) { Check(false, $"own cycle: {x.GetType().Name}: {x.Message}"); }

            // D. a template's cycle and count (+2), refilling by itself
            try
            {
                var e = await Put(FarmGoat, far with { Z = far.Z + 6 });
                var tpl = AnimalProduce.Read(e)!.Template;
                AnimalProduce.SetTemplateCycle(tpl, TimeSpan.FromSeconds(6));
                AnimalProduce.SetTemplateItem(tpl, 0, perCycle: 2, max: 16);
                var t = AnimalProduce.Template(tpl);
                Obs($"template after the edit: {t?.Cycle.TotalSeconds} s, [{string.Join(", ", t?.Items.Select(i => $"{i.DisplayName} +{i.PerCycle}/{i.Max}") ?? [])}]");
                Check(t is not null && t.Cycle == TimeSpan.FromSeconds(6) && t.Items[0].PerCycle == 2 && t.Items[0].Max == 16, "the template reads the mod's cycle and count");
                AnimalProduce.SetTimeLeft(e, TimeSpan.FromSeconds(0.5));
                var refills = await Watch(e, 20);
                Obs($"goat E after the template edit, 20 s: {Show(refills)}; {Show(AnimalProduce.Read(e))}");
                Check(refills.Count >= 3 && refills.All(x => x.Added == 2), $"goat E's refills each added 2 Milk (+{string.Join(", +", refills.Select(x => x.Added))})");
                Check(refills.Count >= 2 && refills.Skip(1).Zip(refills, (y, x) => y.At - x.At).All(g => g is >= 5.95 and <= 6.15) && refills.All(x => x.Left is > 0 and <= 6), "and came every 6 s of simulation, the template's new cycle");
                Check(AnimalProduce.ResetTemplate(tpl) && AnimalProduce.Template(tpl)?.Cycle == TimeSpan.FromSeconds(600) && AnimalProduce.Template(tpl)!.Items[0].PerCycle == 1,
                    "ResetTemplate restores 600 s and +1");
            }
            catch (Exception x) { Check(false, $"template edit: {x.GetType().Name}: {x.Message}"); }

            // E. a player-planted date palm next to the player: a short template cycle with a world-wide factor, +2 a refill
            try
            {
                var p = await Put(Palm, near with { Z = near.Z + 6 });
                var sp = AnimalProduce.Read(p);
                Obs($"palm: {Show(sp)}; components Actor {World.Has(p, "Actor")}, Inventory {World.Has(p, "Inventory")}");
                Check(sp is { IsAnimal: false, ProducerKind: ProducerKinds.Other, Paused: false } && sp.TemplateCycle == TimeSpan.FromSeconds(120) &&
                      sp.Items.Count == 1 && sp.Items[0].PerCycle == 4 && sp.Items[0].Max == 12, "a player-planted date palm reads as Other: Date +4 up to 12 every 120 s, never paused");
                var ptpl = sp!.Template;
                Obs($"palm inventory: {(Items.Read(p) is { } bag ? $"{bag.Slots.Count} slots, {string.Join(", ", bag.Slots.Where(x => !x.Item.IsNone).Select(x => $"{x.Item} x{x.Count}"))}" : "unreadable")}");
                if (Held(p) > 0)   // room for the refills: the palm may start with fruit
                {
                    var taken = await Items.Take(p, sp.Items[0].Item, Held(p));
                    Obs($"emptied the palm first: {taken.Ok} ({Held(p)} left)");
                }
                AnimalProduce.SetTemplateCycle(ptpl, TimeSpan.FromSeconds(3));
                AnimalProduce.SetTemplateItem(ptpl, 0, perCycle: 2, max: 40);
                AnimalProduce.SetSpeed(3, ProducerKinds.Other);
                AnimalProduce.SetTimeLeft(p, TimeSpan.FromSeconds(0.5));
                var refills = await Watch(p, 8);
                Obs($"palm, template 3 s at speed 3 (1 s), +2 up to 40, 8 s: {Show(refills)}; now {Show(AnimalProduce.Read(p))}");
                Check(refills.Count is >= 6 and <= 9, $"the palm refilled again and again: {refills.Count} refills in 8 s (one a second)");
                Check(refills.Count > 0 && refills.All(x => x.Added == 2), $"each refill added the edited count, 2 Dates (+{string.Join(", +", refills.Select(x => x.Added))})");
                var pg = refills.Zip(refills.Skip(1), (x, y) => y.At - x.At).ToList();
                Check(pg.Count >= 4 && pg.All(g => g is >= 0.95 and <= 1.1) && refills.All(x => x.Left is > 0 and <= 1.0001),
                    $"one a second of simulation, each next cycle scaled to 1 s within a step (gaps {string.Join(", ", pg.Select(g => g.ToString("0.00")))})");
                // what a maximum of 0 does (re 10 read it as "no limit")
                AnimalProduce.SetTemplateItem(ptpl, 0, max: 0);
                var before0 = Held(p);
                var zero = await Watch(p, 4);
                Obs($"palm with a maximum of 0, 4 s: {Show(zero)}; holds {before0} -> {Held(p)}; now {Show(AnimalProduce.Read(p))}");
                AnimalProduce.SetSpeed(1, ProducerKinds.Other);
                AnimalProduce.ResetTemplate(ptpl);
                Check(AnimalProduce.Template(ptpl) is { } pt && pt.Cycle == TimeSpan.FromSeconds(120) && pt.Items[0].PerCycle == 4, "ResetTemplate restores the palm's 120 s and +4");
            }
            catch (Exception x) { Check(false, $"palm: {x.GetType().Name}: {x.Message}"); }

            // F. a farm goat and a wild goat next to the player: Unhappy, paused, no refill whatever Kiln writes
            if (bot is not null)
            {
                var n = await Put(FarmGoat, near);
                var w = await Put(WildGoat, near with { Z = near.Z - 4 });
                var wf = await Put(WildGoat, far with { Z = far.Z + 9 });
                var sn = await Until(n, 60, s => s.Paused);
                Obs($"farm goat N (3 m): {Show(sn)}; {Mood(n)}");
                Check(sn is { Paused: true }, "a farm goat next to a player, with no bed, shelter or food, turns Unhappy: Paused");
                var heldN = Held(n);
                AnimalProduce.SetTimeLeft(n, TimeSpan.FromSeconds(1));
                await Seconds(4);
                var sn2 = AnimalProduce.Read(n);
                Check(sn2 is not null && sn2.TimeLeft == TimeSpan.FromSeconds(1) && Held(n) == heldN,
                    $"its timer stands still and no refill comes (left {sn2?.TimeLeft.TotalSeconds:0.###} s, Milk {heldN} -> {Held(n)})");
                var sw = await Until(w, 30, s => s.Paused);
                Obs($"wild goat W (7 m): {Show(sw)}; {Mood(w)}; wild goat far: {Show(AnimalProduce.Read(wf))}; {Mood(wf)}");
                Check(sw is { Paused: true, ProducerKind: ProducerKinds.WildAnimals }, "a wild goat next to a player is Unhappy (the wildlife behaviour): Paused");
                var wl = AnimalProduce.Read(w)?.TimeLeft;
                await Seconds(3);
                Check(wl is not null && AnimalProduce.Read(w)?.TimeLeft == wl, $"its refill stands still ({wl?.TotalSeconds:0.###} s)");
                Obs($"wild goat far after 3 s more: {Show(AnimalProduce.Read(wf))}; {Mood(wf)}");
            }
            else Obs("no player: the Unhappy checks are skipped");

            // H. the save probe: producers the save keeps. The game saves an entity only when it is in a base (or a save
            // region) and was placed the way its building helper places props (lab: Kiln-spawned palms and goats did not
            // come back, a spawned Flame Altar did), so a Flame Altar makes the base and Kiln.Build places the producers
            // a player base of the world's own (a copied save) if there is one near the ground spot, else a spawned altar
            var sp0 = near with { X = near.X + 6 };
            PlacedProp? own = null;
            try
            {
                own = Build.Props(GroundSpot with { X = GroundSpot.X - 150, Y = GroundSpot.Y - 60, Z = GroundSpot.Z - 150 },
                                  GroundSpot with { X = GroundSpot.X + 150, Y = GroundSpot.Y + 60, Z = GroundSpot.Z + 150 }, PropFilter.Saved)
                    .FirstOrDefault(x => x.TemplateName.Contains("FlameAltar", StringComparison.OrdinalIgnoreCase));
            }
            catch (Exception x) { Obs($"Build.Props: {x.GetType().Name}: {x.Message}"); }
            if (own is not null)
            {
                sp0 = own.Position with { X = own.Position.X + 5, Z = own.Position.Z + 5 };
                Obs($"the world's own base: {own.TemplateName} {own.Entity} at {own.Position}; the save probe works 7 m from it");
            }
            else
            {
                var altar = await Put("Home_Base_FlameAltar", sp0 with { X = sp0.X + 4, Z = sp0.Z + 2 }, saved: true);
                Obs($"no base near the ground spot: spawned a flame altar {altar}");
            }
            await Steps(25);
            var inBase = new BuildOptions { Flags = BuildFlags.InBases };
            EntityId Place(string template, WorldPosition at)
            {
                try { return Build.PlaceProp(template, at, options: inBase); }
                catch (Exception x) { Obs($"PlaceProp {template}: {x.GetType().Name}: {x.Message}"); return EntityId.None; }
            }
            var s1p = Place(Palm, sp0);
            var s2p = Place(Palm, sp0 with { Z = sp0.Z + 4 });
            var sg = Place(FarmGoat, sp0 with { Z = sp0.Z - 4 });
            var sc = Place(Chest, sp0 with { X = sp0.X - 4 });
            await Steps(10);
            Obs($"placed: palms {s1p}, {s2p}, goat {sg}, chest {sc}");
            if (!s1p.IsNone) AnimalProduce.SetTimeLeft(s1p, TimeSpan.FromSeconds(5000.5));
            if (!s2p.IsNone)
            {
                AnimalProduce.SetTimeLeft(s2p, TimeSpan.FromSeconds(3000));
                AnimalProduce.SetSpeed(s2p, 2);
            }
            if (!sg.IsNone) AnimalProduce.SetTimeLeft(sg, TimeSpan.FromSeconds(4000.25));
            if (!sc.IsNone) AnimalProduce.SetTimeLeft(sc, TimeSpan.FromSeconds(6000.75));
            DumpProps("save probe placed", sp0);
            await Seconds(3);   // the game counts them for a while (and an autosave may come)
            var list = new List<Saved>();
            var probeSet = new List<(string, EntityId)> { ("palm 5000 s", s1p), ("palm 3000 s at speed 2", s2p), ("goat 4000 s", sg), ("chest 6000 s", sc) };
            foreach (var (x, i) in pre.Take(3).Select((x, i) => (x, i)))
            {
                AnimalProduce.SetTimeLeft(x.Entity, TimeSpan.FromSeconds(7000.5 + 100 * i));
                probeSet.Add(($"saved {x.DisplayName} {7000.5 + 100 * i} s", x.Entity));
            }
            await Steps(5);
            foreach (var (name, ent) in probeSet)
            {
                var s = AnimalProduce.Read(ent);
                Obs($"save probe {name}: {ent} {Show(s)}");
                if (s?.Position is { } pos) list.Add(new Saved(name, s.Template, pos.X, pos.Y, pos.Z, s.TimeLeft.TotalSeconds, s.Cycle.TotalSeconds, s.Speed));
            }
            Check(list.Count >= 4 && list[1].Left is > 1490 and < 1500, $"the save probe's producers are set (palm at speed 2: {(list.Count > 1 ? list[1].Left : -1):0.###} s)");
            var json = JsonSerializer.Serialize(new SaveProbe(DateTime.UtcNow, list));
            var file = SaveFile;
            await Context.Tasks.Run("save-probe", _ =>
            {
                Directory.CreateDirectory(Path.GetDirectoryName(file)!);
                File.WriteAllText(file, json);
            });
            Obs($"save probe written to {file}: {json}");
        }
        catch (Exception x)
        {
            Check(false, $"the probe threw {x.GetType().Name}: {x.Message}");
        }
        finally
        {
            Log.Info($"animal-produce phase 1 done: {_pass} PASS, {_fail} FAIL");
        }
    }

    private async Task Phase2()
    {
        try
        {
            var file = SaveFile;
            var json = await Context.Tasks.Run("save-probe-read", _ => Task.FromResult(File.ReadAllText(file)));
            var probe = JsonSerializer.Deserialize<SaveProbe>(json)!;
            await Steps(25 * 4);
            await Bot();
            var elapsed = (DateTime.UtcNow - probe.Utc).TotalSeconds;
            Obs($"phase 2: {probe.Producers.Count} saved producers, written {elapsed:0} s ago (wall)");
            if (probe.Producers.Count > 0) DumpProps("after the restart", new WorldPosition(probe.Producers[0].X, probe.Producers[0].Y, probe.Producers[0].Z));
            var all = AnimalProduce.All(ProducerKinds.All);
            var back = 0;
            var fresh = 0;
            foreach (var r in probe.Producers)
            {
                var at = new WorldPosition(r.X, r.Y, r.Z);
                var s = all.Where(x => x.Template == r.Template && x.Position is { } p && Dist(p, at) < 2)
                           .OrderBy(x => Dist(x.Position!.Value, at)).FirstOrDefault();
                if (s is null)
                {
                    Obs($"{r.Name} not found; producers within 30 m: {string.Join("; ", all.Where(x => x.Position is { } p && Dist(p, at) < 30).Select(x => $"{x.DisplayName} at {x.Position}"))}");
                    continue;
                }
                back++;
                _spawned.Add(s.Entity);   // tidy: removed at unload
                var left = s.TimeLeft.TotalSeconds;
                var kept = left <= r.Left + 0.5 && left > r.Left - elapsed - 5 && left > r.Cycle + 5;
                // a whole cycle or less since the load (the palms at the world-wide factor 2 set in OnLoad)
                var whole = left > 0 && left <= r.Cycle / s.Speed + 0.01;
                if (whole) fresh++;
                Log.Info($"animal-produce: SAVE-RESULT {r.Name}: {(kept ? "kept" : whole ? "not kept: a whole new cycle" : "other")}: left {left:0.###} s now, " +
                         $"{r.Left:0.###} s before the stop (cycle {r.Cycle} s, speed then {r.Speed}, now {s.Speed}); {Show(s)}; {Mood(s.Entity)}");
            }
            if (back == 0)
            {
                // seen in this lab: producers Kiln spawns or places (even next to a Flame Altar, even with Build.PlaceProp)
                // are not saved at all; only a player's own placement in a real base is. Then nothing here can be compared.
                Obs("INCONCLUSIVE: none of the save probe's producers came back after the restart (the game saved none of them), so the time left could not be compared");
            }
            else Check(fresh == back, $"the save does not keep the time left: each producer that came back counts a whole new cycle or less ({fresh} of {back})");
            var palms = all.Where(x => x.Template == probe.Producers[0].Template && probe.Producers.Any(r => Dist(x.Position!.Value, new WorldPosition(r.X, r.Y, r.Z)) < 2)).ToList();
            if (palms.Count > 0) Check(palms.All(x => x.Speed == 2 && x.TimeLeft.TotalSeconds <= 60.01),
                $"the world-wide factor set in OnLoad scaled the palms' first cycle after the load (speed 2: at most 60 s; {string.Join(", ", palms.Select(x => x.TimeLeft.TotalSeconds.ToString("0.###")))})");
            await Context.Tasks.Run("save-probe-delete", _ => File.Delete(file));
        }
        catch (Exception x)
        {
            Check(false, $"phase 2 threw {x.GetType().Name}: {x.Message}");
        }
        finally
        {
            Log.Info($"animal-produce done: {_pass} PASS, {_fail} FAIL");
        }
    }
}
