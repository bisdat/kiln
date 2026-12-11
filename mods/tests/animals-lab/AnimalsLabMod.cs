// SPDX-License-Identifier: MIT
// Animals lab (kiln#257, 0.2.0-dev.32.37), for a lab server with no player. Spawns what the items Captain Whiskers (a cat),
// Cat Pillow and Cat Bowl place, a second cat, and fills the bowl with Cat Food; then:
//   - the reads: the cat is a tamed pet of kind Cat with a home; the pillow is a bed and the bowl a feeder that serve it;
//   - the game's own feeder search finds the bowl (animal_food_consumption runs without a player);
//   - AssignBed links both ends and the game's animal_target keeps the link (it drops a link whose animal does not name
//     the bed); a second cat given the same pillow displaces the first;
//   - Reset lets go of the bed and the bowl and restarts the feeder search, which finds the bowl again; keepBed keeps it;
//   - UnassignBed, SetHome.
// No player means the animals' behaviour (animal_behavior) pauses: the game's own bed search does not run here.
// Output: "animals-lab: PASS <what>" / "FAIL <what>: <why>" lines in kiln.log, then "done: N PASS, M FAIL".
using Kiln;

namespace AnimalsLab;

public sealed class AnimalsLabMod : Mod
{
    private const uint CatItem = 1175895449, PillowItem = 654842831, BowlItem = 2982586489, CatFood = 1175242603;
    private static readonly WorldPosition CatAt = new(3806, 835, 1504), Cat2At = new(3804, 835, 1506), PillowAt = new(3809, 835, 1504),
        BowlAt = new(3806, 835, 1508);

    private int _pass, _fail;
    private bool _running, _done;
    private ulong _start;
    private readonly List<EntityId> _made = [];

    private void Pass(string what) { _pass++; Log.Info($"animals-lab: PASS {what}"); }
    private void Fail(string what, string why) { _fail++; Log.Error($"animals-lab: FAIL {what}: {why}"); }
    private bool Check(bool ok, string what, string why = "") { if (ok) Pass(what); else Fail(what, why); return ok; }
    private void Note(string s) => Log.Info($"animals-lab: {s}");

    public override void OnLoad() => Context.Tick.Pre += OnPre;

    private void OnPre(in TickInfo tick)
    {
        if (_start == 0) _start = tick.Step;
        var ready = Lifecycle.IsServerRunning && tick.Step >= Lifecycle.StartedAtStep + 100;
        if (_done || _running || !(ready || tick.Step - _start > 12000)) return;
        _running = true;
        _ = Run().ContinueWith(t =>
        {
            if (t.Exception is { } e) Fail("run", e.GetBaseException().ToString());
            foreach (var made in _made) Spawn.Destroy(made);
            Note($"done: {_pass} PASS, {_fail} FAIL");
            _done = true;
        }, TaskScheduler.Current);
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
            new[] { "IsTame", "Animal", "DynamicAnimal", "AnimalSaved", "NpcCommon", "NetworkAnimal", "DynamicAnimalTarget", "Inventory", "DynamicShelter", "Wildlife", "DynamicWildlife" }
                .Where(c => World.Has(e, c))));
        return e;
    }

    private async Task Run()
    {
        Note($"capabilities: read {Animals.CanRead} ({Capabilities.Why(Animals.ReadCapability)}), write {Animals.CanWrite} ({Capabilities.Why(Animals.WriteCapability)})");
        if (!Check(Animals.CanRead, "animals.read is on", Capabilities.Why(Animals.ReadCapability))) return;
        Check(Animals.CanWrite, "animals.write is on (kiln.creatures declared its writes)", Capabilities.Why(Animals.WriteCapability));
        Note($"animals in the world at start: {Animals.List().Count}, beds and feeders: {Animals.Targets().Count}");

        var cat = await Make(CatItem, CatAt, "Captain Whiskers");
        var pillow = await Make(PillowItem, PillowAt, "Cat Pillow");
        var bowl = await Make(BowlItem, BowlAt, "Cat Bowl");
        var cat2 = await Make(CatItem, Cat2At, "a second cat");
        if (cat.IsNone || pillow.IsNone || bowl.IsNone || cat2.IsNone) return;
        await Steps(30);

        // ---- reads
        var a = Animals.Find(cat);
        Note($"cat: {A(a)}");
        if (!Check(a is not null, "the placed cat is a tamed animal (Animals.Find)", "null")) return;
        Check(a!.Kind == AnimalKind.Cat && a.IsPet, "it is a pet of kind Cat", A(a));
        Check(Animals.List().Any(x => x.Entity == cat) && Animals.List().Any(x => x.Entity == cat2), "Animals.List has both cats");
        Check(a.BedRadius > 0 && a.SearchRadius > 0, "its template's search radii read", A(a));
        Note($"its home after a spawn: {a.Home?.ToString() ?? "none"} (the game sets it at placement)");
        var p = Animals.Target(pillow);
        var b = Animals.Target(bowl);
        Note($"pillow: {T(p)}");
        Note($"bowl: {T(b)}");
        Check(p is { IsBed: true, IsFood: false } && p.Fits(a), "the pillow is a bed that serves the cat", T(p));
        Check(b is { IsFood: true, IsBed: false } && b.Fits(a), "the bowl is a feeder that serves the cat", T(b));
        Check(Animals.Targets().Any(t => t.Entity == pillow) && Animals.Targets().Any(t => t.Entity == bowl), "Animals.Targets has both");

        // ---- food in the bowl: the game's own search finds it (about every 256 steps)
        var give = await Items.Give(bowl, new ItemId(CatFood), 10);
        Note($"10 Cat Food into the bowl: {give.Status} {give.Message}");
        var found = await Until(() => Animals.Find(cat)?.Feeders.Contains(bowl) == true, 900);
        Note($"cat after the bowl was filled: {A(Animals.Find(cat))}");
        Check(found, "the game's own feeder search finds the filled bowl", A(Animals.Find(cat)));

        // ---- AssignBed: both ends, kept by the game's animal_target
        var r = await Animals.AssignBed(cat, pillow);
        Note($"AssignBed(cat, pillow): {R(r)}");
        Check(r.Ok && r.Displaced.IsNone, "AssignBed is taken", R(r));
        Check(Animals.Find(cat)?.Bed == pillow && Animals.Target(pillow)?.Occupant == cat, "both ends name each other", $"{A(Animals.Find(cat))} / {T(Animals.Target(pillow))}");
        await Steps(120);
        Check(Animals.Find(cat)?.Bed == pillow && Animals.Target(pillow)?.Occupant == cat, "the game keeps the link for 120 steps",
            $"{A(Animals.Find(cat))} / {T(Animals.Target(pillow))}");

        // ---- Reset keeping the bed
        r = await Animals.Reset(cat, keepBed: true);
        Note($"Reset(cat, keepBed): {R(r)}; cat {A(Animals.Find(cat))}");
        Check(r.Ok && Animals.Find(cat)?.Bed == pillow && Animals.Target(pillow)?.Occupant == cat, "Reset with keepBed keeps both ends", R(r));

        // ---- Reset: bed and bowl let go, the feeder search restarts and finds the bowl again
        r = await Animals.Reset(cat);
        var after = Animals.Find(cat);
        Note($"Reset(cat): {R(r)}; cat {A(after)}; pillow {T(Animals.Target(pillow))}");
        Check(r.Ok, "Reset is taken", R(r));
        Check(after is { HasBed: false } && Animals.Target(pillow)?.Occupant.IsNone == true, "Reset lets go of the bed on both ends", A(after));
        var searched = await Until(() => Animals.Find(cat)?.FeederSearch != AnimalSearch.Idle, 10) || Animals.Find(cat)?.Feeders.Contains(bowl) == true;
        Check(searched, "Reset starts a feeder search at once", A(Animals.Find(cat)));
        found = await Until(() => Animals.Find(cat) is { FeederSearch: AnimalSearch.Idle } c && c.Feeders.Contains(bowl), 300);
        Note($"cat after the reset's search: {A(Animals.Find(cat))}");
        Check(found, "the restarted search finds the bowl again (within 300 steps, not the game's 256-step cycle)", A(Animals.Find(cat)));

        // ---- a displaced sleeper
        r = await Animals.AssignBed(cat, pillow);
        Check(r.Ok, "AssignBed again", R(r));
        r = await Animals.AssignBed(cat2, pillow);
        Note($"AssignBed(cat2, pillow): {R(r)}; cat {A(Animals.Find(cat))}");
        Check(r.Ok && r.Displaced == cat, "the second cat displaces the first", R(r));
        Check(Animals.Find(cat)?.HasBed == false && Animals.Find(cat2)?.Bed == pillow && Animals.Target(pillow)?.Occupant == cat2,
            "the pillow is the second cat's on both ends; the first has none", $"{A(Animals.Find(cat))} / {T(Animals.Target(pillow))}");
        await Steps(60);
        Check(Animals.Target(pillow)?.Occupant == cat2, "the game keeps the second cat's link", T(Animals.Target(pillow)));

        // ---- UnassignBed
        r = await Animals.UnassignBed(cat2);
        Check(r.Ok && Animals.Find(cat2)?.HasBed == false && Animals.Target(pillow)?.Occupant.IsNone == true, "UnassignBed takes both ends", R(r));

        // ---- SetHome
        var home = new WorldPosition(3807.5, 835, 1505.25);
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
