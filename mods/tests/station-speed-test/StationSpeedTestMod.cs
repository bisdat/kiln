// SPDX-License-Identifier: MIT
// Per-base production speed lab test (0.2.0-dev.32.37), player-free (a dedicated server with a save that has a base, such as
// labs/dev29-sc2/savegame (the plain lab2 save has none): one
// base). Places a charcoal kiln and a Magic chest in the base, loads the kiln, and times its cycles (StationCraftedEvent,
// wall clock) against the recipe's duration at the world's speed (StationRecipe.Duration x the world's factor, as
// StationInfo.Duration reports it with no base factor):
//   S1 at a base factor of 4 a cycle takes a quarter;
//   S2 the factor goes 4 -> 2 halfway through a cycle: the time left doubles (the cycle takes 3/8 of the world's);
//   S3 at 0.5 a cycle reports twice the time and starts at 0 % (not waited out);
//   S4 the read-back (by the base's id and by its altar's id) and StationInfo.SpeedFactor; clearing goes back to 1;
//   S5 (review 12-11) StationInfo.TimeLeft; then a cycle at 0.25 is left running with the factor set; at the next autosave its
//      position and time left go to save-phase.json in the mod's data folder ("AUTOSAVED") and the driver kills the server
//      (kill -9: no shutdown save);
//   P2 (the next start, stage "crash"): the same kiln after the load has the autosave's time left (the save keeps Kiln's moved
//      recipeStart); then a fresh cycle at 0.25 ("SIGINT-READY"), its time left at the mods' unload goes to the file, and the
//      driver stops the server (SIGINT: the mods unload, then the game's shutdown save);
//   P3 (stage "sigint"): the kiln's time left is the unload's at the world's speed (Kiln gave the cycle back its world-speed
//      time, share done kept, before the shutdown save), and the cycle ends when TimeLeft said.
using System.Diagnostics;
using System.Text.Json;
using Kiln;

namespace StationSpeedTest;

public sealed class StationSpeedTestMod : Mod
{
    private const string Logs = "Material_T1_Wood_Logs", Charcoal = "Material_T1_Charcoal";
    private const string KilnTemplate = "T1_Charcoal_Kiln_Factory", MagicChest = "Prop_Decoration_T1_Storage_24_Magic";
    private static readonly BuildOptions InBases = new() { Flags = BuildFlags.InBases };
    private int _pass, _fail;
    private readonly List<EntityId> _placed = new();
    private readonly List<double> _crafted = new();  // wall-clock seconds of each cycle's end
    private readonly Stopwatch _clock = Stopwatch.StartNew();
    private EntityId _kiln;
    private bool _keep;  // S5 leaves the kiln and the chest for the restart
    private string PhaseFile => Path.Combine(Context.DataDirectory, "save-phase.json");

    private sealed record SavePhase(string Stage, double X, double Y, double Z, double LeftSeconds, double WorldSeconds, double Factor);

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

    private static ItemId Id(string item) => new(Content.Items.Get(item)?.Id ?? throw new InvalidOperationException($"no item {item}"));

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
            if (File.Exists(PhaseFile)) await AfterRestart();
            else await Suite();
        }
        catch (Exception e)
        {
            Check(false, $"exception: {e}");
        }
        if (_keep)
        {
            Log.Info($"station-speed-test done: {_pass} PASS, {_fail} FAIL (phase 1; the kiln runs on for the restart)");
            return;
        }
        try { Bases.ClearProductionSpeedFactors(); } catch (Exception e) { Info($"clear: {e.Message}"); }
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
        if (!Check(Capabilities.Is(Stations.SpeedCapability), $"{Stations.SpeedCapability} is available ({Capabilities.Why(Stations.SpeedCapability)})")) return;
        Events.On<StationCraftedEvent>(e => { if (e.Station == _kiln) { _crafted.Add(_clock.Elapsed.TotalSeconds); Info($"event at {_clock.Elapsed.TotalSeconds:F2} s: {e}"); } });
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
        var id = b!.Id;
        var charcoal = Id(Charcoal);
        var logs = Id(Logs);
        var recipe = Stations.RecipesOf(_kiln).Select(Stations.Recipe).FirstOrDefault(r => r is not null && r.Outputs.Any(o => o.Item == charcoal));
        if (!Check(recipe is not null, $"the kiln's charcoal recipe: {recipe}")) return;
        foreach (var i in Stations.ResolveInputs(recipe!.Id)) await Items.Give(magic, i.Item, i.Count * 20);
        await Stations.Stop(_kiln);
        var sel = await Stations.Select(_kiln, recipe.Id, keepStopped: true, allowLocked: true);
        var fill = await Stations.Fill(_kiln, new FillOptions { Crafts = 12 });
        await Steps(8);
        var world = Stations.Read(_kiln)!;
        var d = world.Duration.TotalSeconds;  // the world's speed, no base factor yet
        Info($"select {sel.Status}, fill {fill.Status}: {world}; a cycle at the world's speed: {d:F2} s");
        Check(world.SpeedFactor == 1.0 && d > 0, $"no base factor yet: SpeedFactor {world.SpeedFactor}, duration {d:F2} s");

        // S1: factor 4 for every cycle the kiln starts from now on
        Bases.SetProductionSpeedFactor(id, 4.0);
        Check(Math.Abs(Bases.ProductionSpeedFactor(id) - 4.0) < 1e-9, $"read back by the base's id: {Bases.ProductionSpeedFactor(id)}");
        await Steps(40);  // the next Pre lists the kiln
        Check(Math.Abs(Bases.ProductionSpeedFactor(b.Altars[0].Id) - 4.0) < 1e-9, $"read back by its altar's id: {Bases.ProductionSpeedFactor(b.Altars[0].Id)}");
        await Stations.Resume(_kiln);
        await Steps(5);
        var s1 = Stations.Read(_kiln)!;
        Info($"after resume: {s1} speed {s1.SpeedFactor} duration {s1.Duration.TotalSeconds:F2} s");
        Check(s1.IsRunning && s1.SpeedFactor == 4.0 && Math.Abs(s1.Duration.TotalSeconds - d / 4) < 0.05 && s1.Progress < 0.1,
            $"the new cycle runs at 4: SpeedFactor {s1.SpeedFactor}, Duration {s1.Duration.TotalSeconds:F2} s, Progress {s1.Progress:P1}");
        var t0 = await NextCraft(0, d);  // the first cycle (started at 4) ends
        var t1 = await NextCraft(1, d);  // and a whole cycle at 4
        var c1 = t1 - t0;
        Check(!double.IsNaN(c1) && Math.Abs(c1 - d / 4) < Math.Max(1.0, d / 4 * 0.1), $"a whole cycle at 4 took {c1:F2} s (world {d:F2} s, expected {d / 4:F2} s)");

        // S2: halfway through the next cycle the factor goes to 2: the time left doubles
        await Until(() => _clock.Elapsed.TotalSeconds >= t1 + d / 8, d);
        var mid = Stations.Read(_kiln)!;
        Info($"halfway: progress {mid.Progress:P1}");
        Bases.SetProductionSpeedFactor(id, 2.0);
        await Steps(40);
        var after2 = Stations.Read(_kiln)!;
        Check(after2.SpeedFactor == 2.0 && Math.Abs(after2.Progress - mid.Progress) < 0.1,
            $"the running cycle now runs at 2, its share done kept: {mid.Progress:P1} -> {after2.Progress:P1}");
        var t2 = await NextCraft(2, d);
        var c2 = t2 - t1;
        Check(!double.IsNaN(c2) && Math.Abs(c2 - 3 * d / 8) < Math.Max(1.0, 3 * d / 8 * 0.1), $"that cycle took {c2:F2} s (expected 1/8 + 2/8 of {d:F2} s = {3 * d / 8:F2} s)");

        // S3: slower than the world, right after a cycle began at 2: it reports twice the world's time and stays near 0 %
        await Steps(5);
        var s2b = Stations.Read(_kiln)!;
        Bases.SetProductionSpeedFactor(id, 0.5);
        await Steps(40);
        var s3 = Stations.Read(_kiln)!;
        Info($"at 0.5: {s3} speed {s3.SpeedFactor} duration {s3.Duration.TotalSeconds:F2} s progress {s2b.Progress:P1} -> {s3.Progress:P1}");
        Check(s3.IsRunning && s3.SpeedFactor == 0.5 && Math.Abs(s3.Duration.TotalSeconds - 2 * d) < 0.05 && Math.Abs(s3.Progress - s2b.Progress) < 0.05,
            $"a cycle at 0.5: Duration {s3.Duration.TotalSeconds:F2} s (2 x {d:F2}), its share done kept ({s2b.Progress:P1} -> {s3.Progress:P1})");

        // S4: clearing the mod's value gives the cycle back the world's time left
        Bases.ClearProductionSpeedFactor(id);
        await Steps(40);
        var s4 = Stations.Read(_kiln)!;
        Check(Bases.ProductionSpeedFactor(id) == 1.0 && s4.SpeedFactor == 1.0 && Math.Abs(s4.Duration.TotalSeconds - d) < 0.05,
            $"cleared: read back {Bases.ProductionSpeedFactor(id)}, the cycle at {s4.SpeedFactor}, Duration {s4.Duration.TotalSeconds:F2} s");
        Check(s4.TimeLeft is { } l4 && Math.Abs(l4.TotalSeconds - s4.Duration.TotalSeconds * (1 - s4.Progress)) < 0.5,
            $"TimeLeft {s4.TimeLeft?.TotalSeconds:F2} s = Duration x (1 - Progress) at the game's own speed");
        await Stations.Stop(_kiln);
        await Steps(5);
        Check(Stations.Read(_kiln)!.TimeLeft is null, $"a stopped kiln has no TimeLeft ({Stations.Read(_kiln)!.TimeLeft})");

        // S5: a cycle at 0.25 runs on; the next autosave keeps it; the driver then kills the server (no shutdown save)
        await StartSlowCycle(id, d, "S5");
        _stage = "crash";
        Log.Info("station-speed-test: SAVE-READY (waiting for an autosave)");
    }

    // A fresh cycle at 0.25 (the factor stays set): its time left is checked against the time since the resume.
    private async Task StartSlowCycle(BaseId id, double d, string tag)
    {
        await Stations.Stop(_kiln);
        Bases.SetProductionSpeedFactor(id, 0.25);
        await Steps(40);
        await Stations.Resume(_kiln);
        var since = Stopwatch.StartNew();
        await Steps(25 * 10);
        var s5 = Stations.Read(_kiln)!;
        var expect = 4 * d - since.Elapsed.TotalSeconds;
        Check(s5.IsRunning && s5.SpeedFactor == 0.25 && s5.TimeLeft is { } l5 && Math.Abs(l5.TotalSeconds - expect) < 1.5,
            $"{tag}: a cycle at 0.25 {since.Elapsed.TotalSeconds:F1} s in: TimeLeft {s5.TimeLeft?.TotalSeconds:F2} s (expected {expect:F1} s), Progress {s5.Progress:P1}");
        _world = d;
        _keep = true;
        Events.On<WorldSavedEvent>(OnSaved);
    }

    private double _world;
    private string _stage = "";   // what the next start checks: "crash" (an autosave, then kill -9) or "sigint" (lab.sh stop)
    private bool _autosaved;

    private void OnSaved(WorldSavedEvent e)
    {
        if (_stage != "crash" || _autosaved || !e.Success || e.Reason != SaveReason.Autosave || Stations.Read(_kiln) is not { } k) return;
        _autosaved = true;
        WritePhase(k, k.TimeLeft?.TotalSeconds ?? -1);
        Log.Info($"station-speed-test: AUTOSAVED revision {e.Revision}: the kiln had {k.TimeLeft?.TotalSeconds:F2} s left at 0.25 (kill the server now)");
    }

    public override void OnUnload()
    {
        // a server stop (SIGINT): the time left at the mods' unload, before Kiln gives the cycle back its world-speed time
        if (_stage == "sigint" && !_kiln.IsNone && Stations.Read(_kiln) is { } k)
        {
            WritePhase(k, k.TimeLeft?.TotalSeconds ?? -1);
            Log.Info($"station-speed-test: UNLOAD the kiln had {k.TimeLeft?.TotalSeconds:F2} s left at 0.25");
        }
    }

    private void WritePhase(StationInfo k, double left)
    {
        var phase = new SavePhase(_stage, k.Position.X, k.Position.Y, k.Position.Z, left, _world, 0.25);
        Directory.CreateDirectory(Context.DataDirectory);
        File.WriteAllText(PhaseFile, JsonSerializer.Serialize(phase));
    }

    // After a restart: "crash" (kill -9 after an autosave: the autosave has Kiln's moved start) or "sigint" (a server stop: the
    // mods unload first, Kiln gives the cycle back the world's speed with its share done kept, then the game's shutdown save)
    private async Task AfterRestart()
    {
        var phase = JsonSerializer.Deserialize<SavePhase>(File.ReadAllText(PhaseFile))!;
        File.Delete(PhaseFile);
        Info($"after the restart: {JsonSerializer.Serialize(phase)}");
        StationInfo? kiln = null;
        await Until(() =>
        {
            foreach (var e in Stations.All())
                if (Stations.Read(e) is { } i && i.Template == KilnTemplate && Math.Abs(i.Position.X - phase.X) < 0.5 &&
                    Math.Abs(i.Position.Y - phase.Y) < 0.5 && Math.Abs(i.Position.Z - phase.Z) < 0.5)
                {
                    kiln = i;
                    return true;
                }
            return false;
        }, 60);
        if (!Check(kiln is not null, $"{phase.Stage}: the kiln is back after the restart")) return;
        _kiln = kiln!.Entity;
        _placed.Add(_kiln);  // removed at the end (the Magic chest S5 left stays in the lab's save)
        var t0 = _clock.Elapsed.TotalSeconds;
        Info($"the kiln after the load: {kiln} speed {kiln.SpeedFactor} duration {kiln.Duration.TotalSeconds:F2} s progress {kiln.Progress:P1} left {kiln.TimeLeft?.TotalSeconds:F2} s");
        var left = kiln.TimeLeft?.TotalSeconds ?? double.NaN;
        // the world's clock runs from the load to this read (some seconds), not while the server is down
        var expect = phase.Stage == "crash" ? phase.LeftSeconds : phase.LeftSeconds * phase.Factor;
        Check(kiln.IsRunning && left <= expect + 1 && left >= expect - 45,
            phase.Stage == "crash"
                ? $"crash: the autosave kept Kiln's moved start: {left:F1} s left after the load, {expect:F1} s at the autosave (the world's whole cycle is {phase.WorldSeconds:F0} s)"
                : $"sigint: the mods' unload gave the cycle the world's speed before the shutdown save: {left:F1} s left after the load, {phase.LeftSeconds:F1} s at 0.25 = {expect:F1} s at 1 at the unload");
        Check(kiln.SpeedFactor == 1.0, $"{phase.Stage}: Kiln has no record of it this session: SpeedFactor {kiln.SpeedFactor} (TimeLeft is the true time)");
        if (phase.Stage == "crash")
        {
            // and now a server stop: a fresh cycle at 0.25, then the driver stops the server (SIGINT)
            var b = Bases.Of(_kiln);
            if (!Check(b is not null, "the kiln is still in its base")) return;
            await StartSlowCycle(b!.Id, phase.WorldSeconds, "P2");
            _stage = "sigint";
            Log.Info("station-speed-test: SIGINT-READY");
            return;
        }
        Events.On<StationCraftedEvent>(e => { if (e.Station == _kiln) { _crafted.Add(_clock.Elapsed.TotalSeconds); Info($"event at {_clock.Elapsed.TotalSeconds:F2} s: {e}"); } });
        if (double.IsNaN(left)) return;
        var end = await NextCraft(0, left + 30);
        Check(!double.IsNaN(end) && Math.Abs(end - t0 - left) < Math.Max(2.0, left * 0.03),
            $"sigint: the cycle ended {end - t0:F1} s after the load's read (TimeLeft said {left:F1} s)");
        await Stations.Stop(_kiln);
    }
}
