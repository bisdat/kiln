// SPDX-License-Identifier: MIT
// kiln.abilities lab test (0.2.0-dev.32.37, native-pool), player-free, dedicated server: Kiln's natives take no key of the
// game's native registry (128 keys, 107 the game's); programs reach them through Kiln's routers "kiln.Route<argc>".
// With mods/tests/native-pool-helper (50 [ImpactNative] natives, 1..6 arguments) in kiln/mods:
//  1. the helper's 50 natives and Kiln's own are live, and the registry holds the game's keys plus one per router;
//  2. one program calls all 50 between Kiln's kiln.Signal and kiln.Log: 50 answers with the right values, in its start step;
//  3. the same program bytes again change nothing (no new route);
//  4. the helper unloads: its natives are taken off, the program stops at the first (0x1F) after its opening signal;
//  5. it loads again: the same program, unchanged, gets all 50 answers again (the routes kept naming the natives).
// PASS/FAIL lines in kiln.log ("native-pool-test: PASS ..."), then "native-pool-test: done".
using System.Diagnostics;
using System.Text;
using Kiln;

namespace NativePoolTest;

public sealed class NativePoolTestMod : Mod
{
    private const string Helper = "native-pool-helper";
    private const uint Sint32 = 0x9859f31e, HIn = 0xFFFF0000, HOut = 0xFFFF0001, TagStart = 0x900, TagEnd = 0x901;
    private static readonly Guid ProgramGuid = new("6e617469-7665-706f-6f6c-000000000001");
    private int _pass, _fail;
    private readonly List<ImpactSignalEvent> _signals = new();
    private readonly List<ImpactStartedEvent> _started = new();
    private readonly List<EntityId> _spawned = new();

    public override void OnLoad()
    {
        if (Client.IsDedicatedServer) _ = Run();
        else Info("not a dedicated server: nothing to do");
    }

    [Subscribe] private void OnSignal(ImpactSignalEvent e) => _signals.Add(e);
    [Subscribe] private void OnStarted(ImpactStartedEvent e) => _started.Add(e);

    private static int Argc(int k) => k % 6 + 1;
    private static int Expected(int k) => k * 1000 + (Argc(k) - 1);  // every input is In (1)
    private static uint HashOf(int k) => Abilities.HashOf($"{Helper}.N{k:00}");

    private async Task Steps(int n) { for (var i = 0; i < n; i++) await Context.Scheduler.NextTick(); }

    private async Task Run()
    {
        try
        {
            var sw = Stopwatch.StartNew();
            while (!Spawn.WorldRunning && sw.Elapsed.TotalSeconds < 240) await Context.Scheduler.NextTick();
            await Steps(30);
            while ((Abilities.Status?.ProgramsTotal ?? 0) < 571 && sw.Elapsed.TotalSeconds < 300) await Steps(10);
            // the helper's natives register in its first tick
            while (Enumerable.Range(0, 50).Any(k => Abilities.Natives.StateOf(HashOf(k)) != NativeState.Live) && sw.Elapsed.TotalSeconds < 330)
                await Steps(5);
            Info($"world and programs ready after {sw.Elapsed.TotalSeconds:F1} s: {Abilities.Status}");
            var anchor = FindAnchor();
            if (anchor is not { } a) { Fail("no anchor entity (flame altar / villager) in the world"); return; }
            var at = new WorldPosition(a.X + 30, a.Y + 0.5, a.Z + 30);

            TestLive();
            var program = BuildProgram();
            Abilities.Programs.Register(program, out var waiting);
            Check(!waiting, $"the program calling the 50 natives, kiln.Signal and kiln.Log goes in at once (waiting: {waiting})");
            var u0 = Abilities.Natives.Usage;
            await TestAllAnswer("loaded", at);
            var u1 = Abilities.Natives.Usage;
            Check(u0 is not null && u1 is not null && u1.RoutedCalls - u0.RoutedCalls >= 102,
                $"the routers handed {u1?.RoutedCalls - u0?.RoutedCalls} call(s) to Kiln natives for one run (50 natives, 51 kiln.Signal, 1 kiln.Log)");
            Abilities.Programs.Register(program, out _);
            Check(Abilities.Natives.Usage is { } u2 && u2.Routes == u1!.Routes,
                $"the same program bytes again: no new route ({u1?.Routes} before, {Abilities.Natives.Usage?.Routes} after)");

            // the helper unloads: its natives are taken off and the program stops at the first one
            var unload = await Kiln.Mods.UnloadAsync(Helper);
            await Steps(3);
            var dead = Enumerable.Range(0, 50).Count(k => Abilities.Natives.StateOf(HashOf(k)) == NativeState.Dead);
            var usage = Abilities.Natives.Usage;
            Check(unload.Ok && dead == 50 && usage is not null && !usage.PerMod.ContainsKey(Helper),
                $"after {Helper}'s unload ({unload.Ok} {unload.Message}) its 50 natives are taken off ({dead} Dead), " +
                $"natives per mod now: {Describe(usage)}");
            var c0 = Abilities.Natives.LabCounters;
            var (e, sigs) = await RunOnce(at with { X = at.X + 4 });
            var c1 = Abilities.Natives.LabCounters;
            var st = _started.FirstOrDefault(s => s.Impact.Self == e);
            var inst = st is null ? null : Abilities.Instance(st.Impact.ImpactId);
            Check(sigs.Count == 1 && sigs[0].Tag == TagStart && c1?.DeadCalls - c0?.DeadCalls == 1,
                $"unloaded: the program's opening kiln.Signal arrives and it stops at the first removed native (signals " +
                $"[{string.Join(", ", sigs.Select(s => $"0x{s.Tag:x}"))}], calls of removed natives {c1?.DeadCalls - c0?.DeadCalls}, " +
                $"instance {(inst is null ? "gone" : inst.Flags.ToString())})");

            // and loads again: the same program, not registered again, reaches all 50
            var load = await Kiln.Mods.LoadAsync(Helper);
            sw.Restart();
            while (Enumerable.Range(0, 50).Any(k => Abilities.Natives.StateOf(HashOf(k)) != NativeState.Live) && sw.Elapsed.TotalSeconds < 30)
                await Steps(2);
            Check(load.Ok && Enumerable.Range(0, 50).All(k => Abilities.Natives.StateOf(HashOf(k)) == NativeState.Live),
                $"{Helper} loads again ({load.Ok} {load.Message}): its 50 natives are live after {sw.Elapsed.TotalSeconds:F1} s");
            var routes = Abilities.Natives.Usage?.Routes;
            await TestAllAnswer("loaded again", at with { X = at.X + 8 });
            Check(Abilities.Natives.Usage?.Routes == routes, $"loaded again: the routes stay as they were ({routes})");
            Info($"usage at the end: {Describe(Abilities.Natives.Usage)}");
        }
        catch (Exception ex)
        {
            Fail($"threw: {ex}");
        }
        finally
        {
            foreach (var e in _spawned) try { if (Spawn.Exists(e)) Spawn.Destroy(e); } catch { }
            Info($"summary: {_pass} PASS, {_fail} FAIL");
            Log.Info("native-pool-test: done");
        }
    }

    // 1: live natives, the keys they take
    private void TestLive()
    {
        var all = Abilities.Natives.All;
        var mine = Enumerable.Range(0, 50).Select(k => all.FirstOrDefault(n => n.Hash == HashOf(k))).ToList();
        Check(mine.All(n => n is { Kind: ImpactNativeKind.Sync }) && mine.Select((n, k) => n!.Argc == Argc(k)).All(b => b),
            $"{Helper}'s 50 natives are listed, synchronous, with 1..6 arguments ({mine.Count(n => n is not null)} found)");
        var u = Abilities.Natives.Usage;
        if (u is null) { Fail("Abilities.Natives.Usage is null: kiln.abilities is older than 0.2.0-dev.32.37"); return; }
        Info($"usage: {Describe(u)}");
        Check(u.PerMod.GetValueOrDefault(Helper) == 50 && u.PerMod.GetValueOrDefault("kiln") >= 3 && u.KilnNatives >= 53,
            $"natives per mod: {Helper} 50, kiln {u.PerMod.GetValueOrDefault("kiln")} (kiln.Log, kiln.Signal, kiln.AimPoint, ...); " +
            $"{u.KilnNatives} of {u.KilnNativeLimit} slots");
        Check(u.GameKeys == 107 && u.RegistryKeyLimit == 128 && u.RegistryKeys <= u.GameKeys + u.Routers && u.Routers <= 8,
            $"the game's native registry holds {u.RegistryKeys} of the {u.RegistryKeyLimit} keys it takes: the game's " +
            $"{u.GameKeys} and {u.Routers} router(s), nothing per native ({u.RegistryKeysFree} left)");
        var routers = all.Where(n => n.Name.StartsWith("kiln.Route", StringComparison.Ordinal)).Select(n => n.Name).ToList();
        Info($"routers in the registry: {string.Join(", ", routers)}");
    }

    // 2 and 5: one run of the program; all 50 answer in its start step, between Kiln's kiln.Signal at both ends
    private async Task TestAllAnswer(string tag, WorldPosition p)
    {
        var (e, sigs) = await RunOnce(p);
        var st = _started.FirstOrDefault(s => s.Impact.Self == e);
        var wrong = new List<string>();
        for (var k = 0; k < 50; k++)
        {
            var s = sigs.FirstOrDefault(x => x.Tag == (uint)k);
            if (s is null || s.AsInt != Expected(k)) wrong.Add($"N{k:00}={s?.AsInt.ToString() ?? "none"} (want {Expected(k)})");
        }
        var start = sigs.FirstOrDefault(s => s.Tag == TagStart);
        var end = sigs.FirstOrDefault(s => s.Tag == TagEnd);
        var sameStep = st is not null && sigs.Count > 0 && sigs.All(s => s.Step == st.Step);
        Check(wrong.Count == 0 && start is not null && end is not null && sigs.Count == 52,
            $"{tag}: one program calls all 50 natives through the routers: 50 right answers between Kiln's kiln.Signal at " +
            $"both ends ({sigs.Count} signals{(wrong.Count > 0 ? "; wrong: " + string.Join(", ", wrong.Take(8)) : "")})");
        Check(sameStep, $"{tag}: every answer in the program's start step (synchronous natives through a router stay synchronous)");
        Check(sigs.Where(s => s.Tag < 50).All(s => s.Site == 0x7e572000u + s.Tag),
            $"{tag}: kiln.Signal sees the program's own call sites, not the routed ones ({string.Join(", ", sigs.Take(3).Select(s => $"0x{s.Site:x8}"))} ...)");
    }

    private async Task<(EntityId, List<ImpactSignalEvent>)> RunOnce(WorldPosition p)
    {
        _signals.Clear();
        _started.Clear();
        var e = await Abilities.RunProgram(ProgramGuid, p);
        _spawned.Add(e);
        await Steps(8);
        return (e, _signals.Where(s => s.Impact.Self == e).ToList());
    }

    // kiln.Signal(In, 0x900); for each native k: N_k(Out, In x (argc-1)); kiln.Signal(Out, k); kiln.Log(Out);
    // kiln.Signal(In, 0x901); HALT. Sites: 0x7e571000 + k (the natives), 0x7e572000 + k (their signals).
    private static byte[] BuildProgram()
    {
        uint signal = Abilities.HashOf("kiln.Signal"), log = Abilities.HashOf("kiln.Log");
        var code = new List<uint> { 11, TagStart, 11, HIn, 19, 0x7e570001, signal, 27 };
        for (var k = 0; k < 50; k++)
        {
            for (var i = 1; i < Argc(k); i++) code.AddRange([11, HIn]);
            code.AddRange([11, HOut, 19, 0x7e571000u + (uint)k, HashOf(k), 27]);
            code.AddRange([11, (uint)k, 11, HOut, 19, 0x7e572000u + (uint)k, signal, 27]);
        }
        code.AddRange([11, HOut, 19, 0x7e573000, log, 27]);
        code.AddRange([11, TagEnd, 11, HIn, 19, 0x7e570002, signal, 27, 30]);
        return Build(ProgramGuid, code.ToArray(), [30], [("In::value", Sint32, 4, BitConverter.GetBytes(1)), ("Out::value", Sint32, 4, new byte[4])]);
    }

    // a keen::ImpactProgram blob (as abilities-test's ProgramBuilder)
    private static byte[] Build(Guid guid, uint[] code, uint[] shutdown, (string Name, uint Type, int Size, byte[] Init)[] vars)
    {
        var names = vars.Select(v => Encoding.UTF8.GetBytes(v.Name)).ToArray();
        var dataSize = vars.Sum(v => v.Size);
        var codeOff = 64;
        var shutOff = codeOff + code.Length * 4;
        var layoutOff = shutOff + shutdown.Length * 4;
        var namesOff = layoutOff + vars.Length * 24;
        var dataOff = namesOff + names.Sum(n => n.Length);
        var b = new byte[(dataOff + dataSize + 3) & ~3];
        var g = guid.ToByteArray();
        BitConverter.GetBytes(Fnv(g)).CopyTo(b, 0);
        g.CopyTo(b, 4);
        BitConverter.GetBytes((ushort)256).CopyTo(b, 0x14);
        void Arr(int field, int target, int count)
        {
            BitConverter.GetBytes(count == 0 ? 0 : target - field).CopyTo(b, field);
            BitConverter.GetBytes(count).CopyTo(b, field + 4);
        }
        Arr(0x18, codeOff, code.Length);
        Arr(0x20, shutOff, shutdown.Length);
        Arr(0x28, layoutOff, vars.Length);
        Arr(0x30, dataOff, dataSize);
        Arr(0x38, 0, 0);
        for (var i = 0; i < code.Length; i++) BitConverter.GetBytes(code[i]).CopyTo(b, codeOff + i * 4);
        for (var i = 0; i < shutdown.Length; i++) BitConverter.GetBytes(shutdown[i]).CopyTo(b, shutOff + i * 4);
        int nameAt = namesOff, dataAt = 0;
        for (var i = 0; i < vars.Length; i++)
        {
            var e = layoutOff + i * 24;
            BitConverter.GetBytes(Fnv(names[i])).CopyTo(b, e);
            BitConverter.GetBytes(vars[i].Type).CopyTo(b, e + 8);
            BitConverter.GetBytes((ushort)vars[i].Size).CopyTo(b, e + 12);
            BitConverter.GetBytes((ushort)dataAt).CopyTo(b, e + 14);
            BitConverter.GetBytes(nameAt - (e + 16)).CopyTo(b, e + 16);
            BitConverter.GetBytes(names[i].Length).CopyTo(b, e + 20);
            names[i].CopyTo(b, nameAt);
            nameAt += names[i].Length;
            vars[i].Init.CopyTo(b, dataOff + dataAt);
            dataAt += vars[i].Size;
        }
        return b;
    }

    private static uint Fnv(ReadOnlySpan<byte> s)
    {
        var h = 0x811c9dc5u;
        foreach (var c in s) h = (h ^ c) * 0x01000193u;
        return h;
    }

    private static string Describe(NativeUsage? u) => u is null ? "none" :
        $"{u.KilnNatives}/{u.KilnNativeLimit} Kiln natives [{string.Join(", ", u.PerMod.Select(kv => $"{kv.Key} {kv.Value}"))}], " +
        $"{u.Routers} router(s), {u.Routes} route(s), registry {u.RegistryKeys}/{u.RegistryKeyLimit} keys ({u.GameKeys} the game's), " +
        $"routed calls {u.RoutedCalls}, misses {u.RouteMisses}, argc refused {u.RouteArgcRefused}";

    private WorldPosition? FindAnchor()
    {
        foreach (var f in new[] { "FlameAltar", "Altar", "Townsfolk", "NPC_" })
        {
            var id = Spawn.FindByName(f, max: 1).FirstOrDefault();
            if (!id.IsNone && Spawn.Inspect(id) is { } inf) return inf.Position;
        }
        return null;
    }

    private void Check(bool ok, string what) { if (ok) Pass(what); else Fail(what); }
    private void Pass(string s) { _pass++; Log.Info($"native-pool-test: PASS {s}"); }
    private void Fail(string s) { _fail++; Log.Error($"native-pool-test: FAIL {s}"); }
    private void Info(string s) => Log.Info($"native-pool-test: INFO {s}");
}
