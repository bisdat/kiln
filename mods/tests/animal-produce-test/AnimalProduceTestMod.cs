// SPDX-License-Identifier: MIT
// Lab probe of farm-animal produce (docs/re/taming.md 10): spawns farm goats (PLACEMENT_HELPER_T1_Animal_Farm_Goat: IsTame,
// Milk +1 every 600 s up to 8) next to a player when one is in game (a lab bot), else at the world's spot, and checks what
// the static reading says against the game's own interaction_loot_refill: the per-entity timer counts down; a time left
// set by Kiln is carried on and ends in a refill into the goat's inventory, after which the game starts a whole cycle
// again; a speed factor halves that cycle; an animal's own cycle and a template's cycle and count are read at the next
// cycle. Lines "animal-produce: PASS/FAIL/OBS ..." and "animal-produce done: N PASS, M FAIL" in kiln.log.
using Kiln;

namespace AnimalProduceTest;

public sealed class AnimalProduceTestMod : Mod
{
    private const string FarmGoat = "PLACEMENT_HELPER_T1_Animal_Farm_Goat";
    private static readonly ItemId Milk = new(2873455991);

    private int _pass, _fail;
    private bool _stop, _ran;
    private readonly List<EntityId> _spawned = new();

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

    public override void OnUnload()
    {
        _stop = true;
        foreach (var e in _spawned) Spawn.Destroy(e);
    }

    public override void OnLoad()
    {
        Context.Tick.Pre += (in TickInfo t) =>
        {
            if (_ran || t.Step % 25 != 0 || !Lifecycle.IsServerRunning || !Spawn.WorldRunning) return;
            _ran = true;
            _ = Run();
        };
    }

    private static string Show(ProduceState? s) => s is null ? "no producer" :
        $"{s.DisplayName} tame {s.IsTame} cycle {s.Cycle.TotalSeconds:0.###} s (own {s.OwnCycle}, template {s.TemplateCycle?.TotalSeconds:0.###}) " +
        $"left {s.TimeLeft.TotalSeconds:0.###} s speed {s.Speed} items [{string.Join(", ", s.Items.Select(i => $"{i.DisplayName} +{i.PerCycle}/{i.Max} holds {i.Stored}"))}]";

    private static string Mood(EntityId e) =>
        $"Unhappy {PlayerStates.Check(e, PlayerStateId.Unhappy)?.ToString() ?? "?"}, Dead {PlayerStates.Check(e, PlayerStateId.Dead)?.ToString() ?? "?"}";

    private static int MilkIn(EntityId e) => AnimalProduce.Read(e)?.Items.FirstOrDefault(i => i.Item == Milk)?.Stored ?? -1;

    // waits until `until` holds or `steps` pass; the producer's state at the end
    private async Task<ProduceState?> Until(EntityId e, int steps, Func<ProduceState, bool> until)
    {
        ProduceState? s = null;
        for (var i = 0; i < steps && !_stop; i++)
        {
            s = AnimalProduce.Read(e);
            if (s is not null && until(s)) return s;
            await Steps(1);
        }
        return s;
    }

    private async Task Run()
    {
        try
        {
            await Steps(25 * 4);
            Player? bot = null;
            for (var i = 0; i < 25 * 90 && !_stop && bot is null; i++)
            {
                bot = Players.All.FirstOrDefault(p => p.InGame && p.Position is not null);
                if (bot is null) await Steps(1);
            }
            var at = bot?.Position is { } bp ? bp with { X = bp.X + 3 } : new WorldPosition(3865, 833, 1434);
            Obs(bot is null ? "no player in game after 90 s: working at the world's spot" : $"player {bot.Name} at {bot.Position}: working 3 m from it");
            Check(AnimalProduce.Available, $"taming.produce is on ({Capabilities.Why(AnimalProduce.Capability)})");

            var a = await Spawn.Entity(FarmGoat, at, options: new SpawnOptions { Flags = SpawnFlags.Transient });
            var b = await Spawn.Entity(FarmGoat, at with { Z = at.Z + 3 }, options: new SpawnOptions { Flags = SpawnFlags.Transient });
            _spawned.AddRange([a, b]);
            await Steps(10);
            foreach (var comp in new[] { "DynamicInteractionLootRefill", "InteractionLootRefill", "IsTame", "DynamicWildlife", "Inventory", "InventorySetup" })
                Obs($"goat component {comp}: has {World.Has(a, comp)}, size {World.ComponentSize(a, comp)}");
            var s0 = AnimalProduce.Read(a);
            Obs($"goat A: {Show(s0)}; {Mood(a)}");
            Check(s0 is { IsTame: true } && s0.Items.Any(i => i.Item == Milk && i.PerCycle == 1 && i.Max == 8) && s0.TemplateCycle == TimeSpan.FromSeconds(600),
                "a farm goat reads as a tame producer of Milk +1 up to 8 every 600 s");
            Check(AnimalProduce.All().Any(x => x.Entity == a), "All() lists it");

            // 1. the countdown
            var left0 = s0?.TimeLeft ?? TimeSpan.Zero;
            await Steps(25 * 4);
            var s1 = AnimalProduce.Read(a);
            Obs($"after 4 s: {Show(s1)}");
            Check(s1 is not null && s1.TimeLeft < left0, $"the game counts the timer down ({left0.TotalSeconds:0.###} -> {s1?.TimeLeft.TotalSeconds:0.###} s)");

            // 2. a time left set by Kiln ends in a refill and a whole new cycle
            var milk0 = MilkIn(a);
            AnimalProduce.SetTimeLeft(a, TimeSpan.FromSeconds(2));
            var s2 = await Until(a, 25 * 15, s => s.TimeLeft > TimeSpan.FromSeconds(100));
            Obs($"after SetTimeLeft(2 s): {Show(s2)}");
            Check(s2 is not null && MilkIn(a) == milk0 + 1, $"the refill added one Milk ({milk0} -> {MilkIn(a)})");
            Check(s2 is not null && s2.TimeLeft > TimeSpan.FromSeconds(590), "the game started a whole 600 s cycle again");

            // a farm animal with nothing of a farm is Unhappy after a while (the timer then stands still, re 10): each
            // check below works on a goat spawned for it, within its first minute
            async Task<EntityId> Fresh(double dz)
            {
                var g = await Spawn.Entity(FarmGoat, at with { Z = at.Z + dz }, options: new SpawnOptions { Flags = SpawnFlags.Transient });
                _spawned.Add(g);
                await Steps(10);
                return g;
            }

            // 3. a speed factor: the running cycle halved, the next one 300 s, back to the game's pace when cleared
            var c = await Fresh(-3);
            Obs($"goat C {Show(AnimalProduce.Read(c))}; {Mood(c)}");
            AnimalProduce.SetSpeed(c, 2);
            await Steps(10);
            var s3 = AnimalProduce.Read(c);
            Obs($"speed 2 on the running cycle: {Show(s3)}");
            Check(s3 is not null && s3.TimeLeft < TimeSpan.FromSeconds(301) && s3.TimeLeft > TimeSpan.FromSeconds(280), "speed 2 halved the running cycle");
            AnimalProduce.SetTimeLeft(c, TimeSpan.FromSeconds(1));
            var milkC = MilkIn(c);
            var s4 = await Until(c, 25 * 15, s => s.TimeLeft > TimeSpan.FromSeconds(100));
            Obs($"the next cycle at speed 2: {Show(s4)}; {Mood(c)}");
            Check(s4 is not null && MilkIn(c) == milkC + 1 && s4.TimeLeft > TimeSpan.FromSeconds(280) && s4.TimeLeft < TimeSpan.FromSeconds(301),
                "after the refill the new cycle started at 300 s, not 600 s");
            AnimalProduce.ClearSpeed(c);
            await Steps(10);
            Check(AnimalProduce.Read(c)?.TimeLeft > TimeSpan.FromSeconds(560), $"clearing the factor put the running cycle back at the game's pace ({AnimalProduce.Read(c)?.TimeLeft.TotalSeconds:0.###} s)");

            // 4. an animal's own cycle: 5 s from its next cycle; goat B keeps 600 s
            try
            {
                var d = await Fresh(-6);
                AnimalProduce.SetCycle(d, TimeSpan.FromSeconds(5));
                var milk1 = MilkIn(d);
                AnimalProduce.SetTimeLeft(d, TimeSpan.FromSeconds(1));
                var s5 = await Until(d, 25 * 15, s => MilkIn(d) > milk1 && s.TimeLeft > TimeSpan.Zero);
                Obs($"own cycle 5 s: {Show(s5)}; {Mood(d)}; goat B {Show(AnimalProduce.Read(b))}");
                Check(s5 is { OwnCycle: true } && s5.Cycle == TimeSpan.FromSeconds(5) && s5.TimeLeft <= TimeSpan.FromSeconds(5), "goat D's own cycle: its next cycle is 5 s");
                var milk2 = MilkIn(d);
                await Steps(25 * 12);
                Obs($"goat D 12 s later: {Show(AnimalProduce.Read(d))}; {Mood(d)}");
                Check(MilkIn(d) >= milk2 + 2, $"goat D refills every 5 s ({milk2} -> {MilkIn(d)} in 12 s)");
                Check(AnimalProduce.Read(b)?.Cycle == TimeSpan.FromSeconds(600), "goat B keeps the template's 600 s");
                AnimalProduce.ResetCycle(d);
                Check(AnimalProduce.Read(d) is { OwnCycle: false } r && r.Cycle == TimeSpan.FromSeconds(600), "ResetCycle: goat D reads the template's 600 s again");
            }
            catch (Exception x) { Check(false, $"SetCycle: {x.GetType().Name}: {x.Message}"); }

            // 5. a template's cycle and count, on a fresh goat E (no own cycle) from its next cycle
            try
            {
                var e = await Fresh(6);
                var tpl = AnimalProduce.Read(e)!.Template;
                AnimalProduce.SetTemplateCycle(tpl, TimeSpan.FromSeconds(20));
                AnimalProduce.SetTemplateItem(tpl, 0, perCycle: 2, max: 16);
                var t = AnimalProduce.Template(tpl);
                Obs($"template after the edit: {t?.Cycle.TotalSeconds} s, [{string.Join(", ", t?.Items.Select(i => $"{i.DisplayName} +{i.PerCycle}/{i.Max}") ?? [])}]");
                Check(t is not null && t.Cycle == TimeSpan.FromSeconds(20) && t.Items[0].PerCycle == 2 && t.Items[0].Max == 16, "the template reads the mod's cycle and count");
                var milkE = MilkIn(e);
                AnimalProduce.SetTimeLeft(e, TimeSpan.FromSeconds(1));
                var s6 = await Until(e, 25 * 15, s => MilkIn(e) > milkE && s.TimeLeft > TimeSpan.Zero);
                Obs($"goat E after the template edit: {Show(s6)}; {Mood(e)}");
                Check(s6 is not null && MilkIn(e) == milkE + 2, $"goat E's refill added 2 Milk ({milkE} -> {MilkIn(e)})");
                Check(s6 is not null && s6.TimeLeft <= TimeSpan.FromSeconds(20), "goat E's next cycle is the template's 20 s");
                Check(AnimalProduce.ResetTemplate(tpl) && AnimalProduce.Template(tpl)?.Cycle == TimeSpan.FromSeconds(600), "ResetTemplate restores 600 s");
            }
            catch (Exception x) { Check(false, $"template edit: {x.GetType().Name}: {x.Message}"); }

            // 6. an Unhappy animal's timer stands still (re 10): goat A, a few minutes old by now
            Obs($"goat A now: {Show(AnimalProduce.Read(a))}; {Mood(a)}");
            if (PlayerStates.Check(a, PlayerStateId.Unhappy) == true)
            {
                var before = AnimalProduce.Read(a)!.TimeLeft;
                await Steps(25 * 4);
                var after = AnimalProduce.Read(a)!.TimeLeft;
                Check(after == before, $"an Unhappy goat's timer stands still ({before.TotalSeconds:0.###} -> {after.TotalSeconds:0.###} s in 4 s)");
            }
            else Obs("goat A is not Unhappy: the pause is not shown");
        }
        catch (Exception x)
        {
            Check(false, $"the probe threw {x.GetType().Name}: {x.Message}");
        }
        finally
        {
            Log.Info($"animal-produce done: {_pass} PASS, {_fail} FAIL");
        }
    }
}
