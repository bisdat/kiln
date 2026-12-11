// SPDX-License-Identifier: MIT
// Animals lab (kiln#257, 0.2.0-dev.32.37), for a lab server with a bot player (tools/labbot; drive.py here). The game's
// animal behaviour (the bed search, the sleep task) runs only with a player within 150 m, so the lab waits for one and
// spawns, a few metres from it, what the items Captain Whiskers (a cat), Cat Pillow and Cat Bowl place: two cats, two
// pillows and a bowl with Cat Food. Then:
//   - the reads; the game's own feeder search finds the filled bowl; the game's own bed search links the pillows;
//   - AssignBed holds while the behaviour runs; a second cat given the pillow displaces the first;
//   - a stuck feeder search (status WaitForResult on a query the game does not know: what a lost query looks like) stays
//     stuck, and AutoRepair resets the cat, whose new search finds the bowl again;
//   - a stuck bed search (a bed query the game does not know) keeps the cat bedless beside a free pillow, and Reset
//     restarts it: the game's own search finds the pillow again;
//   - AnimalBedLostEvent and AnimalHungryChangedEvent; UnassignBed, SetHome; refusals at the call.
// The stuck states are made with raw stores at server 27235125's offsets (lab only; a mod never needs them): DynamicAnimal
// hungerState.foodSourceQueryInfo {status +128, queryId +132}, NpcCommon.queryId +56, AnimalSaved.needs +48.
// Output: "animals-lab: PASS <what>" / "FAIL <what>: <why>" lines in kiln.log, then "done: N PASS, M FAIL".
using Kiln;

namespace AnimalsLab;

public sealed class AnimalsLabMod : Mod
{
    private const uint CatItem = 1175895449, PillowItem = 654842831, BowlItem = 2982586489, CatFood = 1175242603;
    private const int FoodStatusAt = 128, FoodQueryAt = 132, BedQueryAt = 56, NeedsAt = 48;
    private const uint LostFoodQuery = 0x7ffffff0, LostBedQuery = 0x7ffffff1;

    private int _pass, _fail;
    private bool _running, _done, _waitSaid;
    private ulong _start;
    private readonly List<EntityId> _made = [];
    private readonly List<AnimalHungryChangedEvent> _hungry = [];
    private readonly List<AnimalBedLostEvent> _lost = [];

    private void Pass(string what) { _pass++; Log.Info($"animals-lab: PASS {what}"); }
    private void Fail(string what, string why) { _fail++; Log.Error($"animals-lab: FAIL {what}: {why}"); }
    private bool Check(bool ok, string what, string why = "") { if (ok) Pass(what); else Fail(what, why); return ok; }
    private void Note(string s) => Log.Info($"animals-lab: {s}");

    public override void OnLoad() => Context.Tick.Pre += OnPre;

    private void OnPre(in TickInfo tick)
    {
        if (_done || _running) return;
        if (_start == 0) _start = tick.Step;
        if (!Lifecycle.IsServerRunning || tick.Step < Lifecycle.StartedAtStep + 100) return;
        var player = Players.All.FirstOrDefault(p => p.Position is not null);
        if (player is null)
        {
            if (!_waitSaid) Note("waiting for a player (a lab bot: drive.py)");
            _waitSaid = true;
            if (tick.Step - _start > 40000)
            {
                Fail("a player came", "none in 40000 steps");
                _done = true;
            }
            return;
        }
        _running = true;
        _ = RunAll(player.Position!.Value);
    }

    // awaited on the mod's own context, so the clean-up runs on the tick thread
    private async Task RunAll(WorldPosition p)
    {
        try { await Run(p); }
        catch (Exception e) { Fail("run", e.GetBaseException().ToString()); }
        foreach (var made in _made)
        {
            try { Spawn.Destroy(made); }
            catch (Exception e) { Note($"destroy {made}: {e.Message}"); }
        }
        Note($"done: {_pass} PASS, {_fail} FAIL");
        _done = true;
    }

    private async Task Steps(int n)
    {
        for (var i = 0; i < n; i++) await Context.Scheduler.NextTick();
    }

    private async Task<bool> Until(Func<bool> ok, int steps)
    {
        for (var i = 0; i < steps; i++)
        {
            if (ok()) return true;
            await Context.Scheduler.NextTick();
        }
        return ok();
    }

    private static string A(AnimalInfo? a) => a is null ? "null" :
        $"{a.DisplayName} [{a.TemplateName}] kind {a.Kind}/{a.KindName} pet={a.IsPet} state {a.State} needs {a.Needs} mealDue={a.MealDue} " +
        $"feeders [{string.Join(",", a.Feeders)}] search {a.FeederSearch} bed {a.Bed} unreachable [{string.Join(",", a.UnreachableBeds)}] " +
        $"target {a.Target} home {a.Home} bedRadius {a.BedRadius} searchRadius {a.SearchRadius}";

    private static string T(AnimalTargetInfo? t) => t is null ? "null" :
        $"{t.DisplayName} [{t.TemplateName}] bed={t.IsBed} food={t.IsFood} kinds [{string.Join(",", t.Kinds)}] available={t.Available} " +
        $"occupant {t.Occupant} at {t.Position} sheltered={t.Sheltered?.ToString() ?? "-"}";

    private static string R(AnimalResult r) =>
        $"ok={r.Ok} reason={r.Reason ?? "-"} bed {r.Bed} displaced {r.Displaced} writes [{string.Join("; ", r.Writes.Select(w => $"{w.Component} {w.Entity} {w.Status}"))}]";

    private static uint U32(EntityId e, string component, int at) =>
        World.ReadBytes(e, component) is { } b && b.Length >= at + 4 ? BitConverter.ToUInt32(b, at) : 0;

    private static string Q(EntityId e) =>
        $"bed query {U32(e, "NpcCommon", BedQueryAt):x}, food query {U32(e, "DynamicAnimal", FoodQueryAt):x} status " +
        $"{(World.ReadBytes(e, "DynamicAnimal") is { } d ? d[FoodStatusAt] : -1)}";

    private async Task<EntityId> Make(uint item, WorldPosition at, string what)
    {
        var tpl = Build.TemplateOf(item);
        if (tpl is null)
        {
            Fail($"the template {what} places", $"item {item} places none");
            return EntityId.None;
        }
        var e = await Spawn.Entity(tpl.Value, at);
        if (!e.IsNone) _made.Add(e);
        Note($"{what}: template {tpl} entity {e} components: " + string.Join(", ",
            new[] { "IsTame", "Animal", "DynamicAnimal", "AnimalSaved", "NpcCommon", "NetworkAnimal", "DynamicAnimalTarget", "Inventory", "DynamicShelter" }
                .Where(c => World.Has(e, c))));
        return e;
    }

    private async Task Run(WorldPosition p)
    {
        Note($"a player at {p}; capabilities: read {Animals.CanRead} ({Capabilities.Why(Animals.ReadCapability)}), write {Animals.CanWrite} ({Capabilities.Why(Animals.WriteCapability)})");
        if (!Check(Animals.CanRead, "animals.read is on", Capabilities.Why(Animals.ReadCapability))) return;
        if (!Check(Animals.CanWrite, "animals.write is on (kiln.creatures declared its writes)", Capabilities.Why(Animals.WriteCapability))) return;
        Note($"animals in the world at start: {Animals.List().Count}, beds and feeders: {Animals.Targets().Count}");
        using var s1 = Events.On<AnimalHungryChangedEvent>(_hungry.Add);
        using var s2 = Events.On<AnimalBedLostEvent>(_lost.Add);

        WorldPosition At(double dx, double dz) => new(p.X + dx, p.Y + 0.5, p.Z + dz);
        var cat = await Make(CatItem, At(4, 4), "Captain Whiskers");
        var cat2 = await Make(CatItem, At(2, 6), "a second cat");
        var pillow = await Make(PillowItem, At(7, 4), "Cat Pillow");
        var pillow2 = await Make(PillowItem, At(-3, 6), "a second Cat Pillow");
        var bowl = await Make(BowlItem, At(4, 8), "Cat Bowl");
        if (cat.IsNone || pillow.IsNone || bowl.IsNone || cat2.IsNone || pillow2.IsNone) return;
        await Steps(60);

        // ---- reads
        var a = Animals.Find(cat);
        Note($"cat: {A(a)}; {Q(cat)}");
        if (!Check(a is not null, "the placed cat is a tamed animal (Animals.Find)", "null")) return;
        Check(a!.Kind == AnimalKind.Cat && a.IsPet, "it is a pet of kind Cat", A(a));
        Check(Animals.List().Any(x => x.Entity == cat) && Animals.List().Any(x => x.Entity == cat2), "Animals.List has both cats");
        Check(a.BedRadius > 0 && a.SearchRadius > 0, "its template's search radii read", A(a));
        Note($"its home after a spawn: {a.Home?.ToString() ?? "none"}");
        var pt = Animals.Target(pillow);
        var bt = Animals.Target(bowl);
        Note($"pillow: {T(pt)}");
        Note($"bowl: {T(bt)}");
        Check(pt is { IsBed: true, IsFood: false } && pt.Fits(a) && pt.Fits(AnimalKind.Cat) && Animals.Fits(cat, pillow), "the pillow is a bed that serves the cat", T(pt));
        Check(bt is { IsFood: true, IsBed: false } && bt.Fits(a), "the bowl is a feeder that serves the cat", T(bt));
        Check(Animals.Targets().Any(t => t.Entity == pillow) && Animals.Targets().Any(t => t.Entity == bowl), "Animals.Targets has both");
        Note($"BedsFor(cat): [{string.Join(", ", Animals.BedsFor(cat).Select(b => b.Entity))}]");

        // ---- the game's own searches, with a player near
        var give = await Items.Give(bowl, new ItemId(CatFood), 20);
        Note($"20 Cat Food into the bowl: {give.Status} {give.Message}");
        var found = await Until(() => Animals.Find(cat)?.Feeders.Contains(bowl) == true, 900);
        Note($"cat after the bowl was filled: {A(Animals.Find(cat))}");
        Check(found, "the game's own feeder search finds the filled bowl", A(Animals.Find(cat)));
        // the search picks a pillow; its path check may then drop a freshly spawned one (recorded as unreachable)
        static bool Searched(AnimalInfo? x) => x is not null && (x.HasBed || x.UnreachableBeds.Count > 0);
        var searched = await Until(() => Searched(Animals.Find(cat)) && Searched(Animals.Find(cat2)), 900);
        Note($"after the game's bed search: cat {A(Animals.Find(cat))}; cat2 {A(Animals.Find(cat2))}");
        Check(searched, "the game's own bed search runs for both cats (a player is near): each picked a pillow",
            $"{A(Animals.Find(cat))} / {A(Animals.Find(cat2))}");

        // ---- AssignBed holds while the behaviour runs
        var r = await Animals.AssignBed(cat, pillow);
        Note($"AssignBed(cat, pillow): {R(r)}");
        Check(r.Ok, "AssignBed is taken", R(r));
        r = await Animals.AssignBed(cat2, pillow2);
        Check(r.Ok, "AssignBed of the second pillow to the second cat", R(r));
        Check(Animals.Find(cat)?.Bed == pillow && Animals.Target(pillow)?.Occupant == cat, "both ends name each other", $"{A(Animals.Find(cat))} / {T(Animals.Target(pillow))}");
        await Steps(300);
        Check(Animals.Find(cat)?.Bed == pillow && Animals.Target(pillow)?.Occupant == cat && Animals.Find(cat2)?.Bed == pillow2,
            "the game keeps both links for 300 steps with the behaviour running", $"{A(Animals.Find(cat))} / {T(Animals.Target(pillow))}");

        // ---- a displaced sleeper
        _lost.Clear();
        r = await Animals.AssignBed(cat2, pillow);
        Note($"AssignBed(cat2, pillow): {R(r)}; cat {A(Animals.Find(cat))}");
        Check(r.Ok && r.Displaced == cat, "the second cat displaces the first", R(r));
        Check(Animals.Find(cat2)?.Bed == pillow && Animals.Target(pillow)?.Occupant == cat2 && Animals.Target(pillow2)?.Occupant.IsNone == true,
            "the pillow is the second cat's on both ends; its old pillow is free", $"{A(Animals.Find(cat2))} / {T(Animals.Target(pillow2))}");
        var lostSeen = await Until(() => _lost.Any(e => e.Animal == cat && e.Bed == pillow), 120);
        Check(lostSeen, "AnimalBedLostEvent for the displaced cat", string.Join("; ", _lost.Select(e => $"{e.Animal} lost {e.Bed}")));
        // its own search runs again: it picks the free pillow (the game's path check may then drop a spawned one)
        var researched = await Until(() => Animals.Find(cat) is { } c && (c.Bed == pillow2 || c.UnreachableBeds.Contains(pillow2)), 900);
        Note($"the displaced cat after the game's search: {A(Animals.Find(cat))}");
        Check(researched, "the displaced cat's own search runs again and picks the free pillow", A(Animals.Find(cat)));

        // ---- a stuck feeder search, repaired by AutoRepair (the bed given by AssignBed: the game makes no path check for it)
        r = await Animals.AssignBed(cat, pillow2);
        Check(r.Ok, "AssignBed of the free pillow to the displaced cat", R(r));
        Note($"before the stuck feeder search: {Q(cat)}; {A(Animals.Find(cat))}");
        World.WriteRaw(cat, "DynamicAnimal", FoodQueryAt, LostFoodQuery);
        World.WriteRaw(cat, "DynamicAnimal", FoodStatusAt, (byte)2);
        await Steps(600);
        var stuckFood = Animals.Find(cat);
        Note($"after 600 steps on a lost feeder query: {A(stuckFood)}; {Q(cat)}");
        Check(stuckFood?.FeederSearch == AnimalSearch.Running && U32(cat, "DynamicAnimal", FoodQueryAt) == LostFoodQuery,
            "a feeder search on a lost query stays stuck (the game never starts another)", Q(cat));
        using (Animals.AutoRepair(TimeSpan.FromSeconds(5)))
        {
            var bedAtRepair = EntityId.None;
            var ended = await Until(() =>
            {
                if (U32(cat, "DynamicAnimal", FoodQueryAt) == LostFoodQuery) return false;
                if (bedAtRepair.IsNone) bedAtRepair = Animals.Find(cat)?.Bed ?? EntityId.None;
                return true;
            }, 900);
            Note($"AutoRepair ended the lost query: {A(Animals.Find(cat))}; {Q(cat)}");
            Check(ended, "AutoRepair resets the stuck cat: the lost feeder query is ended", Q(cat));
            Check(bedAtRepair == pillow2, "AutoRepair kept its bed (keepBed)", $"bed at the repair {bedAtRepair}; {A(Animals.Find(cat))}");
            var fedAgain = await Until(() => Animals.Find(cat)?.Feeders.Contains(bowl) == true, 900);
            Check(fedAgain, "its new feeder search finds the bowl", A(Animals.Find(cat)));
        }
        Check(Animals.AutoRepairAfter is null, "AutoRepair is off again after its dispose", $"{Animals.AutoRepairAfter}");

        // ---- a stuck bed search, repaired by Reset
        _lost.Clear();
        var hadBed = Animals.Find(cat)?.Bed ?? EntityId.None;
        Note($"before UnassignBed: {A(Animals.Find(cat))}");
        r = await Animals.UnassignBed(cat);
        Check(r.Ok && Animals.Find(cat)?.HasBed == false && Animals.Target(pillow2)?.Occupant.IsNone == true, "UnassignBed takes both ends", R(r));
        World.WriteRaw(cat, "NpcCommon", BedQueryAt, LostBedQuery);
        Check(hadBed.IsNone || await Until(() => _lost.Any(e => e.Animal == cat && e.Bed == hadBed), 120), "AnimalBedLostEvent after UnassignBed",
            $"had {hadBed}; events: " + string.Join("; ", _lost.Select(e => $"{e.Animal} lost {e.Bed}")));
        await Steps(600);
        Note($"after 600 steps on a lost bed query: {A(Animals.Find(cat))}; {Q(cat)}; pillow2 {T(Animals.Target(pillow2))}");
        Check(Animals.Find(cat)?.HasBed == false && U32(cat, "NpcCommon", BedQueryAt) == LostBedQuery,
            "a bed search on a lost query stays stuck beside a free pillow", Q(cat));
        r = await Animals.Reset(cat);
        Note($"Reset(cat): {R(r)}; {Q(cat)}");
        Check(r.Ok, "Reset is taken (every step of it)", R(r));
        Check(U32(cat, "NpcCommon", BedQueryAt) != LostBedQuery, "Reset ended the bed search's query through the game", Q(cat));
        var bedAgain = await Until(() => Animals.Find(cat)?.Bed == pillow2, 900);
        Note($"after Reset: {A(Animals.Find(cat))}; {Q(cat)}");
        Check(bedAgain, "the game's own bed search finds the free pillow again after Reset", A(Animals.Find(cat)));
        var fed = await Until(() => Animals.Find(cat)?.Feeders.Contains(bowl) == true, 900);
        Check(fed, "the feeder search Reset started finds the bowl", A(Animals.Find(cat)));

        // ---- Reset keeping the bed
        r = await Animals.Reset(cat2, keepBed: true);
        Check(r.Ok && Animals.Find(cat2)?.Bed == pillow && Animals.Target(pillow)?.Occupant == cat2, "Reset with keepBed keeps both ends", R(r));

        // ---- the hunger event (the needs bit set by a raw store, as the game sets it)
        _hungry.Clear();
        if (World.ReadBytes(cat2, "AnimalSaved") is { } saved)
            World.WriteRaw(cat2, "AnimalSaved", NeedsAt, (byte)(saved[NeedsAt] | 4));
        var hungrySeen = await Until(() => _hungry.Any(e => e.Animal == cat2 && e.Hungry), 120);
        Check(hungrySeen, "AnimalHungryChangedEvent when the Food need is set", string.Join("; ", _hungry.Select(e => $"{e.Animal} {e.Hungry} {e.Needs}")));
        Note($"the game after it: {A(Animals.Find(cat2))}; events {string.Join("; ", _hungry.Select(e => $"{e.Animal} {e.Hungry} {e.Needs}"))}");

        // ---- UnassignBed, SetHome
        r = await Animals.UnassignBed(cat2);
        Check(r.Ok && Animals.Find(cat2)?.HasBed == false && Animals.Target(pillow)?.Occupant.IsNone == true, "UnassignBed of the second cat", R(r));
        var home = new WorldPosition(p.X + 1.5, p.Y, p.Z + 1.25);
        r = await Animals.SetHome(cat, home);
        var h = Animals.Find(cat)?.Home;
        Check(r.Ok && h is { } hh && Math.Abs(hh.X - home.X) < 0.01 && Math.Abs(hh.Z - home.Z) < 0.01, "SetHome writes its home", $"{R(r)} home {h}");

        // ---- refusals at the call
        try { _ = Animals.AssignBed(cat, bowl); Fail("AssignBed of a bowl is refused", "no exception"); }
        catch (ArgumentException) { Pass("AssignBed of a bowl is refused at the call"); }
        try { _ = Animals.Reset(pillow); Fail("Reset of a pillow is refused", "no exception"); }
        catch (ArgumentException) { Pass("Reset of a pillow is refused at the call"); }
    }
}
