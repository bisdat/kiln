// SPDX-License-Identifier: MIT
// Lab test of a station cycle's time (0.2.0-dev.32.37): Stations.SetTimeLeft, StationInfo.TimeLeft and StationCycleStartedEvent,
// and a per-base speed built on them as a mod would (docs/kiln/services/stations.md "A cycle's time"). Player-free: a dedicated
// server with a save that has a base (labs/dev29-sc2/savegame). Places a charcoal kiln and a Magic chest in the base, loads the
// kiln, and times its cycles (StationCraftedEvent, wall clock) against the recipe's duration at the world's speed:
//   T1 the game starts a cycle: StationCycleStartedEvent with the recipe, the base and a time left of about the whole cycle;
//   T2 SetTimeLeft(10 s) on that running cycle: TimeLeft reads 10 s and the cycle ends 10 s later;
//   T3 a per-base speed of 4, the mod's own: on each start SetTimeLeft(TimeLeft / 4): a whole cycle takes a quarter;
//   T4 SetTimeLeft on a stopped kiln is refused (no cycle), a negative time throws.
using System.Diagnostics;
using Kiln;

namespace StationSpeedTest;

public sealed class StationSpeedTestMod : Mod
{
    private const string Charcoal = "Material_T1_Charcoal";
    private const string KilnTemplate = "T1_Charcoal_Kiln_Factory", MagicChest = "Prop_Decoration_T1_Storage_24_Magic";
    private static readonly BuildOptions InBases = new() { Flags = BuildFlags.InBases };
    private int _pass, _fail;
    private readonly List<EntityId> _placed = new();
    private readonly List<double> _crafted = new();  // wall-clock seconds of each cycle's end
    private readonly List<(double At, StationCycleStartedEvent Event)> _started = new();
    private readonly Stopwatch _clock = Stopwatch.StartNew();
    private EntityId _kiln;
    private double _factor = 1;  // the mod's own per-base speed (T3)

    private void Info(string s) => Log.Info($"station-speed-test: INFO {s}");

    private bool Check(bool ok, string what)
    {
        if (ok) { _pass++; Log.Info($"station-speed-test: PASS {what}"); }
        else { _fail++; Log.Error($"station-speed-test: FAIL {what}"); }
        return ok;
    }

    public override void OnLoad()
    {
        if (!Client.IsDedicatedServer) return;
        _ = Run();
    }

    private async Task Steps(int n)
    {
        for (var i = 0; i < n; i++) await Context.Scheduler.NextTick();
    }

    private async Task<bool> Until(Func<bool> cond, double seconds)
    {
        var sw = Stopwatch.StartNew();
        while (!cond())
        {
            if (sw.Elapsed.TotalSeconds > seconds) return false;
            await Steps(1);
        }
        return true;
    }

    private async Task<EntityId> Place(string template, WorldPosition at)
    {
        EntityId e;
        try { e = Build.PlaceProp(template, at, null, 0, InBases); }
        catch (Exception x)
        {
            Info($"place {template}: {x.Message}");
            return EntityId.None;
        }
        if (!e.IsNone) _placed.Add(e);
        await Steps(10);
        return e;
    }

    private async Task Run()
    {
        try
        {
            var sw = Stopwatch.StartNew();
            while (!(Spawn.WorldRunning && Build.Available && Stations.Available) && sw.Elapsed.TotalSeconds < 240) await Context.Scheduler.NextTick();
            await Steps(150);
            await Suite();
        }
        catch (Exception e)
        {
            Check(false, $"exception: {e}");
        }
        _factor = 1;
        foreach (var e in _placed)
            try { if (World.Exists(e)) Build.RemoveProp(e, InBases); }
            catch (Exception x) { Info($"remove {e}: {x.Message}"); }
        await Steps(3);
        Log.Info($"station-speed-test done: {_pass} PASS, {_fail} FAIL");
    }

    private async Task<double> NextCraft(int after, double seconds)
    {
        await Until(() => _crafted.Count > after, seconds);
        return _crafted.Count > after ? _crafted[after] : double.NaN;
    }

    private async Task Suite()
    {
        if (!Check(Capabilities.Is(Stations.TimeLeftCapability), $"{Stations.TimeLeftCapability} is available ({Capabilities.Why(Stations.TimeLeftCapability)})")) return;
        Events.On<StationCraftedEvent>(e => { if (e.Station == _kiln) { _crafted.Add(_clock.Elapsed.TotalSeconds); Info($"crafted at {_clock.Elapsed.TotalSeconds:F2} s"); } });
        // the mod's per-base speed, built on the primitives: on each start, the time left divided by the factor
        Events.On<StationCycleStartedEvent>(e =>
        {
            if (e.Station != _kiln) return;
            _started.Add((_clock.Elapsed.TotalSeconds, e));
            Info($"started at {_clock.Elapsed.TotalSeconds:F2} s: {e}");
            if (_factor != 1 && e.TimeLeft is { } left) _ = Stations.SetTimeLeft(e.Station, left / _factor);
        });
        await Until(() => Bases.All.Count > 0, 90);  // the game's bases come a moment after the world runs
        var home = Bases.All.FirstOrDefault();
        if (!Check(home is not null, "a base in the lab save")) return;
        WorldPosition? spot = null;
        foreach (var s in Stations.All())
            if (Stations.Read(s) is { BaseIndex: >= 0 } info) { spot = info.Position; break; }
        if (spot is null && home!.Altars.Count > 0 && World.Position(home.Altars[0].Entity) is { } altar) spot = new WorldPosition(altar.X + 4, altar.Y, altar.Z);
        if (!Check(spot is not null, $"a spot in the base: {spot}")) return;
        var at = spot!.Value;
        var magic = await Place(MagicChest, new WorldPosition(at.X, at.Y, at.Z + 6));
        _kiln = await Place(KilnTemplate, new WorldPosition(at.X + 3, at.Y, at.Z + 6));
        if (!Check(!magic.IsNone && !_kiln.IsNone, $"placed a Magic chest {magic} and a kiln {_kiln}")) return;
        await Steps(40);
        var b = Bases.Of(_kiln);
        if (!Check(b is not null, $"the kiln stands in base {b?.Id}")) return;
        var charcoal = new ItemId(Content.Items.Get(Charcoal)?.Id ?? 0);
        var recipe = Stations.RecipesOf(_kiln).Select(Stations.Recipe).FirstOrDefault(r => r is not null && r.Outputs.Any(o => o.Item == charcoal));
        if (!Check(recipe is not null, $"the kiln's charcoal recipe 0x{recipe?.Id:x8}")) return;
        foreach (var i in Stations.ResolveInputs(recipe!.Id)) await Items.Give(magic, i.Item, i.Count * 20);
        await Stations.Stop(_kiln);
        await Stations.Select(_kiln, recipe.Id, keepStopped: true, allowLocked: true);
        await Stations.Fill(_kiln, new FillOptions { Crafts = 12 });
        await Steps(8);
        var d = Stations.Read(_kiln)!.Duration.TotalSeconds;  // the world's speed
        Info($"a cycle at the world's speed: {d:F2} s");

        // T4 first: a stopped kiln has no cycle; a negative time throws
        var refused = await Stations.SetTimeLeft(_kiln, TimeSpan.FromSeconds(5));
        Check(refused.Status == StationActionStatus.Refused, $"SetTimeLeft on a stopped kiln: {refused.Status} ({refused.Message})");
        Check(Stations.Read(_kiln)!.TimeLeft is null, "a stopped kiln has no TimeLeft");
        try { _ = Stations.SetTimeLeft(_kiln, TimeSpan.FromSeconds(-1)); Check(false, "a negative time left was taken"); }
        catch (ArgumentOutOfRangeException) { Check(true, "a negative time left throws"); }

        // T1: the game's start is an event
        await Stations.Resume(_kiln);
        await Until(() => _started.Count > 0, 10);
        var s1 = _started.Count > 0 ? _started[^1].Event : null;  // the resume's start (a fill may start one the stop then ends)
        Check(s1 is not null && s1.Recipe == recipe.Id && s1.Base == b.Id && s1.TimeLeft is { } l1 && Math.Abs(l1.TotalSeconds - d) < 1.0,
            $"StationCycleStartedEvent: recipe 0x{s1?.Recipe:x8}, base {s1?.Base}, TimeLeft {s1?.TimeLeft?.TotalSeconds:F2} s (cycle {d:F2} s)");

        // T2: SetTimeLeft on the running cycle
        await Steps(25);
        var nStarted = _started.Count;
        var set = await Stations.SetTimeLeft(_kiln, TimeSpan.FromSeconds(10));
        var tSet = _clock.Elapsed.TotalSeconds;
        var r2 = Stations.Read(_kiln)!;
        Check(set.Status == StationActionStatus.Done && r2.TimeLeft is { } l2 && Math.Abs(l2.TotalSeconds - 10) < 0.5,
            $"SetTimeLeft(10 s): {set.Status}, TimeLeft {r2.TimeLeft?.TotalSeconds:F2} s, Progress {r2.Progress:P1}");
        var end2 = await NextCraft(0, 30);
        Check(!double.IsNaN(end2) && Math.Abs(end2 - tSet - 10) < 1.0, $"the cycle ended {end2 - tSet:F2} s after the write (10 s)");
        await Until(() => _started.Count > nStarted, 5);  // the event comes in the step after the game's start
        Check(_started.Count == nStarted + 1 && _started[^1].At >= end2 - 0.5 && _started[^1].At - end2 < 1,
            $"the next cycle's start is an event too, {(_started.Count > nStarted ? _started[^1].At - end2 : double.NaN):F2} s after the craft; the write was not taken for a start ({_started.Count - nStarted} event(s) since the write)");

        // T3: a per-base speed of 4, the mod's own: on each start, TimeLeft / 4
        _factor = 4;
        var n0 = _crafted.Count;
        var t0 = await NextCraft(n0, d + 5);       // the cycle running now ends at its own time
        var t1 = await NextCraft(n0 + 1, d / 4 + 5);  // the next one started at 4
        var c1 = t1 - t0;
        Check(!double.IsNaN(c1) && Math.Abs(c1 - d / 4) < Math.Max(1.0, d / 4 * 0.1), $"a cycle at the mod's factor 4 took {c1:F2} s (world {d:F2} s, expected {d / 4:F2} s)");
        _factor = 1;
        await Stations.Stop(_kiln);
    }
}
