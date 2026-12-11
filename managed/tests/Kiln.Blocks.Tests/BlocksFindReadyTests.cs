// SPDX-License-Identifier: MIT
// When a mod's own blocks are there, and from which threads Blocks.Find may ask (0.2.0-dev.32.37, the More Spells report): a mod's own
// blocks/*.json block is found in its OnLoad before the data pass reached it, every loaded mod's data files are compiled before the first
// Content.OnReady handlers, and off the tick thread Find reads without a lock and compiles nothing.
using Kiln;
using Xunit;

namespace BlocksFindReady;

public sealed class BlocksFindReadyTests : IDisposable
{
    private readonly List<string> _dirs = [];
    private readonly List<ModContext> _contexts = [];
    private readonly IModsBackend? _previous = ModsBackend.Current;

    private const string Keen = """{ "name": "Keen", "stat": "crit-chance", "stacks": false, "group": "edge", "tiers": [ { "min": 0.02, "max": 0.05 } ] }""";

    public void Dispose()
    {
        ModContext.CurrentMod = null;
        Blocks.TickThreadForTests = null;
        ModsBackend.Current = _previous;
        BlocksStartup.ResetStartForTests();
        foreach (var c in _contexts) c.Retire();
        foreach (var d in _dirs)
            try { Directory.Delete(d, recursive: true); }
            catch (IOException) { }
    }

    private (ModEntry Entry, ModContext Context) Mod(string id, string json)
    {
        var dir = Path.Combine(Path.GetTempPath(), $"kiln-find-ready-{Guid.NewGuid():N}");
        _dirs.Add(dir);
        Directory.CreateDirectory(Path.Combine(dir, "blocks"));
        File.WriteAllText(Path.Combine(dir, "blocks", "a.json"), json);
        var info = new ModInfo(id, id, "1", dir);
        var context = HostAccess.CreateContext(info, (ulong)(4100 + _contexts.Count), ".");
        _contexts.Add(context);
        return (new ModEntry(id, id, "1", dir, ModSide.Server, ModState.Loaded, null, [], 0, info), context);
    }

    private static string Uid(string prefix) => $"{prefix}-{Guid.NewGuid():N}"[..20];

    private static string TwoAffixes => $$"""{ "format": 1, "affixes": { "keen": {{Keen}}, "edge": {{Keen.Replace("Keen", "Edge")}} } }""";

    // A thread of its own that is not the tick thread, as a game job thread running an impact native or a SpellEvents handler.
    private static T OffTick<T>(Func<T> body)
    {
        T result = default!;
        Exception? failed = null;
        var t = new Thread(() =>
        {
            Blocks.TickThreadForTests = false;
            try { result = body(); }
            catch (Exception e) { failed = e; }
        });
        t.Start();
        t.Join();
        if (failed != null) throw new Xunit.Sdk.XunitException($"off the tick thread: {failed}");
        return result;
    }

    [Fact]
    public void A_mods_own_data_file_block_is_found_in_its_OnLoad_before_the_data_pass()
    {
        var id = Uid("own");
        var (entry, context) = Mod(id, TwoAffixes);
        ModsBackend.Current = new ListedMods(entry);
        Blocks.TickThreadForTests = true;

        ModContext.CurrentMod = context;  // the mod's OnLoad
        var keen = Blocks.Find("keen");
        ModContext.CurrentMod = null;
        Assert.NotNull(keen);
        Assert.Equal(id, keen.Mod);
        Assert.Null(Blocks.Find("edge", id));  // only the asked one: the data pass compiles the rest

        BlocksStartup.CompileLoaded();  // the data pass
        Assert.Same(keen, Blocks.Find("keen", id));  // the same handle: it was not compiled twice
        Assert.NotNull(Blocks.Find("edge", id));
    }

    // A block of the mod's own that names a block of a mod loaded before it (its dependency), asked in the mod's OnLoad: the mods
    // load before the first data pass, so the dependency's data files compile first (load order, as the data pass), then the asked one.
    [Fact]
    public void A_dependencys_data_file_blocks_compile_first_when_the_mod_asks_in_OnLoad()
    {
        var a = Uid("dep-a");
        var b = Uid("dep-b");
        var (ea, _) = Mod(a, """{ "format": 1, "effects": { "fine": { "heal": 1 }, "kind": { "heal": 2 } } }""");
        var (eb, cb) = Mod(b, $$"""{ "format": 1, "effects": { "uses": { "then": [ "{{a}}:fine" ] }, "other": { "heal": 3 } } }""");
        ModsBackend.Current = new ListedMods(ea, eb);
        Blocks.TickThreadForTests = true;

        ModContext.CurrentMod = cb;  // b's OnLoad, before any data pass
        var uses = Blocks.Find("uses");
        var fine = Blocks.Find("fine", a);
        ModContext.CurrentMod = null;
        Assert.NotNull(uses);  // red before: "no block fine in mod <a> (is it loaded before this one?)", null
        Assert.NotNull(fine);
        Assert.NotNull(Blocks.Find("kind", a));  // the dependency's whole data pass, in load order
        Assert.Null(Blocks.Find("other", b));    // b's other blocks wait for the data pass, after its code
        Assert.True(BlocksStartup.PassDue);

        BlocksStartup.CompileLoaded();
        Assert.Same(uses, Blocks.Find("uses", b));
        Assert.Same(fine, Blocks.Find("fine", a));
        Assert.NotNull(Blocks.Find("other", b));
        Assert.Empty(Blocks.Report()[a].Errors);
        Assert.Empty(Blocks.Report()[b].Errors);
    }

    [Fact]
    public void Content_ready_compiles_every_loaded_mods_data_files_before_its_handlers()
    {
        var a = Uid("ready-a");
        var b = Uid("ready-b");
        var (ea, _) = Mod(a, TwoAffixes);
        var (eb, _) = Mod(b, TwoAffixes);
        ModsBackend.Current = new ListedMods(ea, eb);
        Blocks.TickThreadForTests = true;
        Assert.True(BlocksStartup.PassDue);

        Content.Dispatch(1, reload: false);  // the world's content is ready: before any handler

        Assert.False(BlocksStartup.PassDue);
        foreach (var mod in new[] { a, b })
            foreach (var name in new[] { "keen", "edge" })
                Assert.NotNull(OffTick(() => Blocks.Find(name, mod)));  // a handler, or a job thread after it, finds them
    }

    [Fact]
    public void Off_the_tick_thread_Find_compiles_nothing_and_a_tick_thread_look_up_does()
    {
        var id = Uid("off");
        var (entry, context) = Mod(id, TwoAffixes);
        ModsBackend.Current = new ListedMods(entry);

        // an impact native of the mod, on a game job thread, before anything compiled: nothing, no ledger made, nothing compiled
        Assert.Null(OffTick(() =>
        {
            ModContext.CurrentMod = context;
            try { return Blocks.Find("keen"); }
            finally { ModContext.CurrentMod = null; }
        }));
        Assert.Null(OffTick(() => Blocks.Find("keen", id)));
        Assert.DoesNotContain(id, Blocks.Report().Keys);

        Blocks.TickThreadForTests = true;
        ModContext.CurrentMod = context;
        Assert.NotNull(Blocks.Find("keen"));
        ModContext.CurrentMod = null;
        Assert.Same(Blocks.Find("keen", id), OffTick(() => Blocks.Find("keen", id)));
    }

    // A miss off the tick thread is said once only when the name may still come (the mod's data files not compiled yet): a name the
    // mod's files do not have is a plain null, with no warning that blames the data pass (the lab's "no-such-block" read so).
    [Fact]
    public void Off_the_tick_thread_only_a_name_still_to_come_is_warned_about()
    {
        var id = Uid("warn");
        var (entry, context) = Mod(id, TwoAffixes);
        ModsBackend.Current = new ListedMods(entry);
        Blocks.TickThreadForTests = true;
        ModContext.CurrentMod = context;
        Assert.NotNull(Blocks.Find("keen"));  // the files are read; "edge" waits for the data pass
        ModContext.CurrentMod = null;

        Assert.Null(OffTick(() => Blocks.Find("no-such-block", id)));
        Assert.DoesNotContain($"{id}\0no-such-block", Blocks.Warned.Keys);
        Assert.Null(OffTick(() => Blocks.Find("edge", id)));
        Assert.Contains($"{id}\0edge", Blocks.Warned.Keys);
    }

    [Fact]
    public void A_job_thread_has_no_calling_mod_and_needs_the_mod_id()
    {
        var id = Uid("nomod");
        var (entry, context) = Mod(id, TwoAffixes);
        ModsBackend.Current = new ListedMods(entry);
        Blocks.TickThreadForTests = true;
        ModContext.CurrentMod = context;
        Assert.NotNull(Blocks.Find("keen"));
        ModContext.CurrentMod = null;

        Assert.Null(OffTick(() => Blocks.Find("keen")));  // no caller there: logged once, not thrown
        Assert.NotNull(OffTick(() => Blocks.Find("keen", id)));
    }

    [Fact]
    public void Find_is_safe_from_many_threads_while_the_mod_defines_its_blocks()
    {
        var id = Uid("many");
        var (entry, context) = Mod(id, """{ "format": 1 }""");
        ModsBackend.Current = new ListedMods(entry);
        Blocks.TickThreadForTests = true;
        const int Count = 300;
        var names = Enumerable.Range(0, Count).Select(i => $"a{i}").ToArray();
        var stop = 0;
        var errors = new System.Collections.Concurrent.ConcurrentQueue<Exception>();
        var readers = Enumerable.Range(0, 6).Select(r => new Thread(() =>
        {
            Blocks.TickThreadForTests = false;
            var rng = new Random(r);
            try
            {
                while (Volatile.Read(ref stop) == 0)
                    if (Blocks.Find(names[rng.Next(Count)], id) is { } h && h.Mod != id) throw new InvalidOperationException("another mod's block");
            }
            catch (Exception e) { errors.Enqueue(e); }
        })).ToList();
        foreach (var t in readers) t.Start();
        ModContext.CurrentMod = context;
        try
        {
            foreach (var n in names) Blocks.Define(n, BlockJson.Parse<AffixBlock>(Keen));
        }
        finally
        {
            ModContext.CurrentMod = null;
            Volatile.Write(ref stop, 1);
            foreach (var t in readers) t.Join();
        }
        Assert.Empty(errors);
        Assert.All(names, n => Assert.NotNull(OffTick(() => Blocks.Find(n, id))));
    }

    private sealed class ListedMods(params ModEntry[] entries) : IModsBackend
    {
        public IReadOnlyList<ModEntry> All => entries;
        public ModSide Side => ModSide.Server;
        public ModEntry? Get(string id) => Array.Find(entries, e => e.Id == id);
        public ModStats Stats(string id) => default;
        public bool Send(ModContext? sender, string targetId, string method, object? payload) => false;
        public Task<ModOperationResult> Request(ModOperation op, string arg) => throw new NotSupportedException();
        public void Request(ModOperation op, string arg, Action<ModOperationResult> done, ModContext? caller) => throw new NotSupportedException();
    }
}

/// <summary>A committed boot definition's handle (BootHandles) off the tick thread: the map is built by lowering, the tick thread's work, so
/// a job thread reads only a map the tick thread built (the data pass builds each loaded mod's).</summary>
[Collection("boot generation")]
public sealed class BootHandlesOffTickTests : IDisposable
{
    private const string Mod = "boot-off-tick";

    public void Dispose()
    {
        Blocks.TickThreadForTests = null;
        BootGeneration.Record(0, [], new Dictionary<string, IReadOnlyList<BootStaged>>());
    }

    private static BlockHandle? OffTick(string name)
    {
        BlockHandle? found = null;
        var t = new Thread(() =>
        {
            Blocks.TickThreadForTests = false;
            found = Blocks.Find(name, Mod);
        });
        t.Start();
        t.Join();
        return found;
    }

    [Fact]
    public void A_job_thread_reads_the_map_the_tick_thread_built_and_never_lowers()
    {
        var f = new BootContext(Mod, 1, BootRoles.DedicatedServer, new UnavailableGameData());
        Assert.True(BootDefinitions.For(f).Define("cold", new StatusBlock { Name = "Boot Cold", Seconds = 4 }).Ok);
        BootGeneration.Record(5, [new BootModReport(Mod, 5, BootModState.Committed, ["status/cold"], [])],
            new Dictionary<string, IReadOnlyList<BootStaged>> { [Mod] = f.Staged });

        Assert.Null(OffTick("cold"));  // not built yet: a job thread does not build it
        BootHandles.Warm(Mod);         // the data pass, on the tick thread
        var cold = OffTick("cold");
        Assert.NotNull(cold);
        Blocks.TickThreadForTests = true;
        Assert.Same(Blocks.Find("cold", Mod), cold);
    }
}

/// <summary>A perk's tooltip number is its <c>Value</c>, or none (0.2.0-dev.32.37, the More Spells report): nothing is guessed from a single
/// <c>Modifies</c> entry or an on-hit chance, which showed a mod attribute's code 8 as "+800%".</summary>
public sealed class PerkValueTests
{
    private static System.Text.Json.Nodes.JsonArray Rows(PerkBlock perk) =>
        Compiler.Lower(new ModBlocks("perk-value-test", 1) { ManifestClients = "kiln" }, "p", perk).Low.Json["perkRules"]!["uiValues"]!.AsArray();

    [Fact]
    public void A_perk_with_no_value_has_no_tooltip_number()
    {
        Assert.Empty(Rows(BlockJson.Parse<PerkBlock>("""{ "name": "Purge", "modifies": { "0c7b5b67-faa3-5138-b8f3-2ea12fd7d75f": 8 } }""")));
        Assert.Empty(Rows(new PerkBlock { Name = "Might", Modifies = { [Stat.Strength] = 5 } }));
        Assert.Empty(Rows(new PerkBlock { Name = "Chance", OnHit = [new EffectBlock { Chance = 0.3, Damage = Damage.Ice(1) }] }));
    }

    [Fact]
    public void A_perk_with_a_value_shows_it()
    {
        var row = Assert.Single(Rows(BlockJson.Parse<PerkBlock>("""{ "name": "Purge", "value": "10", "modifies": { "0c7b5b67-faa3-5138-b8f3-2ea12fd7d75f": 8 } }""")))!;
        Assert.Equal(10, (int)row["value"]!);
        Assert.Equal("Normal", (string?)row["valueFormat"]);
        Assert.Equal(12000, (int)Assert.Single(Rows(new PerkBlock { Name = "Balm", Value = "12s", Modifies = { [Stat.Strength] = 9 } }))!["value"]!);
    }
}
