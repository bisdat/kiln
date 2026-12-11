// SPDX-License-Identifier: MIT
using Xunit;

namespace Kiln.Api.Tests;

/// <summary>0.2.0-dev.32.36.1 (HTR, 2026-12-10, "awful"): a settings file's first read must never run on the tick thread.
/// The first ask for replication.json and network.json came on the server tick at a player's join and waited there for a
/// disk that answers in seconds. The tick gets a Pending answer at once; the pool reads the file.</summary>
public sealed class WatchedFilesTests : KilnTest
{
    private readonly string _dir = Path.Combine(Path.GetTempPath(), "kiln-watched-" + Guid.NewGuid().ToString("N"));

    public WatchedFilesTests()
    {
        Directory.CreateDirectory(_dir);
        WatchedFiles.ResetForTests();
        OffTickPoller.InlineForTests = false;  // as in a game
    }

    public override void Dispose()
    {
        WatchedFiles.ResetForTests();
        ModFolders.DirectoryExists = Directory.Exists;
        try { Directory.Delete(_dir, recursive: true); } catch (IOException) { }
        base.Dispose();
    }

    private string File1(string name, string text)
    {
        var path = Path.Combine(_dir, name);
        File.WriteAllText(path, text);
        return path;
    }

    // A disk that answers only when the test lets it, and counts who asked it on which thread.
    private sealed class SlowDisk : IDisposable
    {
        public readonly ManualResetEventSlim Open = new(false);
        public int TickAsks, OtherAsks;
        public int TickThread;

        public SlowDisk()
        {
            WatchedFiles.OnTickThread = () => Environment.CurrentManagedThreadId == Volatile.Read(ref TickThread);
            WatchedFiles.StampOf = path =>
            {
                Count();
                Open.Wait(TimeSpan.FromSeconds(30));
                return ConfigFile.DiskStamp(path);
            };
            WatchedFiles.ReadText = path =>
            {
                Count();
                Open.Wait(TimeSpan.FromSeconds(30));
                return File.ReadAllText(path);
            };
        }

        private void Count()
        {
            if (Environment.CurrentManagedThreadId == Volatile.Read(ref TickThread)) Interlocked.Increment(ref TickAsks);
            else Interlocked.Increment(ref OtherAsks);
        }

        public void Dispose() => Open.Set();
    }

    // Runs `ask` on a thread of its own that plays the tick; false when it did not return within the time (it waited for
    // the disk).
    private static bool OnTick(SlowDisk disk, Action ask, int withinMs = 3000)
    {
        var t = new Thread(() =>
        {
            Volatile.Write(ref disk.TickThread, Environment.CurrentManagedThreadId);
            ask();
        }) { IsBackground = true };
        t.Start();
        return t.Join(withinMs);
    }

    [Fact]
    public void The_first_ask_on_the_tick_never_waits_for_the_disk()
    {
        var path = File1("replication.json", """{ "vanillaWithoutRemap": "allow" }""");
        using var disk = new SlowDisk();
        WatchedFiles.Text? first = null;
        Assert.True(OnTick(disk, () => first = WatchedFiles.Get(path)), "the tick waited for a disk that did not answer");
        Assert.NotNull(first);
        Assert.True(first!.Pending);
        Assert.False(first.Exists);
        Assert.Null(first.Content);
        Assert.Equal(0, disk.TickAsks);

        // the disk answers: the pool's read publishes the file, and the tick sees it without touching the disk itself
        disk.Open.Set();
        WatchedFiles.Text? later = null;
        var sw = System.Diagnostics.Stopwatch.StartNew();
        do
        {
            Assert.True(OnTick(disk, () => later = WatchedFiles.Get(path)));
            if (later is { Pending: false }) break;
            Thread.Sleep(10);
        } while (sw.ElapsedMilliseconds < 10_000);
        Assert.NotNull(later);
        Assert.False(later!.Pending);
        Assert.Equal("""{ "vanillaWithoutRemap": "allow" }""", later.Content);
        Assert.Equal(0, disk.TickAsks);
        Assert.True(disk.OtherAsks >= 2);  // the stat and the read, on the pool
    }

    [Fact]
    public void A_watched_file_is_read_off_the_tick_before_the_tick_asks()
    {
        var path = File1("network.json", """{ "repl": { "peerBudget": 4096 } }""");
        using var disk = new SlowDisk();
        disk.Open.Set();
        WatchedFiles.Text? started = null;
        Assert.True(OnTick(disk, () => started = WatchedFiles.Watch(path)));  // a service's start, on the tick: no disk there
        Assert.True(started!.Pending);
        var sw = System.Diagnostics.Stopwatch.StartNew();
        WatchedFiles.Text? seen = null;
        do
        {
            Assert.True(OnTick(disk, () => seen = WatchedFiles.Get(path)));
            if (seen is { Pending: false }) break;
            Thread.Sleep(10);
        } while (sw.ElapsedMilliseconds < 10_000);
        Assert.Equal("""{ "repl": { "peerBudget": 4096 } }""", seen!.Content);
        Assert.Equal(0, disk.TickAsks);
    }

    [Fact]
    public void A_missing_file_seen_off_the_tick_is_no_file_not_pending()
    {
        var path = Path.Combine(_dir, "chat.json");
        WatchedFiles.OnTickThread = () => false;  // a load-time ask: read here, as before
        var t = WatchedFiles.Get(path);
        Assert.False(t.Pending);
        Assert.False(t.Exists);
    }

    [Fact]
    public void A_slow_disk_never_holds_a_tick_while_a_file_is_followed()
    {
        // ten seconds of a 60 Hz world asking for a file while every look at the disk takes forever: no ask waits
        var path = File1("pets.json", "[]");
        using var disk = new SlowDisk();
        Assert.True(OnTick(disk, () =>
        {
            for (var i = 0; i < 600; i++) _ = WatchedFiles.Get(path);
        }));
        Assert.Equal(0, disk.TickAsks);
    }

    [Fact]
    public void A_mods_folders_are_asked_at_its_load_and_never_on_the_tick_after()
    {
        // ModFolders.Prewarm runs where Kiln.Host loads a batch of mods; the passes on the server tick then find every answer
        var dir = Path.Combine(_dir, "mod");
        Directory.CreateDirectory(Path.Combine(dir, "blocks"));
        var info = new ModInfo("prewarmed", "prewarmed", "1", dir);
        var m = new ModEntry("prewarmed", "prewarmed", "1", dir, ModSide.Server, ModState.Loaded, null, [], 0, info);
        var asked = new List<string>();
        ModFolders.DirectoryExists = d =>
        {
            lock (asked) asked.Add(Path.GetFileName(d));
            return Directory.Exists(d);
        };
        ModFolders.Prewarm([m]);
        Assert.Equal(ModFolders.Known.Order(), asked.Order());
        lock (asked) asked.Clear();
        foreach (var folder in ModFolders.Known)
            for (var i = 0; i < 100; i++) _ = ModFolders.Has(m, folder);
        Assert.Empty(asked);
        Assert.True(ModFolders.Has(m, "blocks"));
        Assert.False(ModFolders.Has(m, "quests"));
    }

    // Review 32.36.1: only the tick during play is served Pending. A thread that is not the tick (a mod's task, a network
    // thread) acted on defaults while the pool's first read was still out; it reads the file itself, as before.
    [Fact]
    public void Another_thread_reads_a_file_whose_first_read_is_still_out()
    {
        var path = File1("network.json", "{ \"serverName\": \"HTR's world\" }");
        using var pool = new ManualResetEventSlim(false);
        WatchedFiles.OnTickThread = () => false;
        WatchedFiles.StampOf = p =>
        {
            if (Thread.CurrentThread.IsThreadPoolThread) pool.Wait(TimeSpan.FromSeconds(30));  // the pool's read hangs
            return ConfigFile.DiskStamp(p);
        };
        try
        {
            Assert.True(WatchedFiles.Watch(path).Pending);  // a service's start: the pool's read is out (and stays out)
            var seen = WatchedFiles.Get(path);              // not the tick: the file itself, now
            Assert.False(seen.Pending);
            Assert.Equal("{ \"serverName\": \"HTR's world\" }", seen.Content);
        }
        finally
        {
            pool.Set();
        }
    }

    // Review 32.36.1: the tick while Kiln loads (a mod's OnLoad, before ModsLoaded) may wait for the disk; Pending is for the
    // world's steps only.
    [Fact]
    public void The_tick_reads_a_file_itself_while_the_mods_load()
    {
        var path = File1("chat.json", "{ \"rich\": false }");
        var backend = Kiln.Backend.Current;
        var loaded = Lifecycle.ModsLoaded;
        try
        {
            Kiln.Backend.Current = new TickBackend();
            Lifecycle.ModsLoaded = false;
            var atLoad = WatchedFiles.Get(path);
            Assert.False(atLoad.Pending);
            Assert.Equal("{ \"rich\": false }", atLoad.Content);

            WatchedFiles.ResetForTests();
            Lifecycle.ModsLoaded = true;  // the world steps: the tick never waits for the disk
            Assert.True(WatchedFiles.Get(path).Pending);
        }
        finally
        {
            Kiln.Backend.Current = backend;
            Lifecycle.ModsLoaded = loaded;
        }
    }

    [Fact]
    public void Kilns_settings_files_are_the_services_paths()
    {
        var files = WatchedFiles.KilnSettings().ToList();
        Assert.Contains(Path.Combine(KilnPaths.Config, "replication.json"), files);
        Assert.Contains(Path.Combine(KilnPaths.Config, "network.json"), files);
        Assert.Contains(Path.Combine(KilnPaths.Config, "chat.json"), files);
        Assert.Contains(Path.Combine(KilnPaths.Server, "enshrouded_server.json"), files);
    }

    private sealed class TickBackend : IKilnBackend
    {
        public string Version => "test";
        public bool IsTickThread => true;
        public bool HasFeature(string name) => false;
        public void Log(ulong owner, LogLevel level, string text) { }
        public nint Service(string name, uint minVersion) => 0;
    }

    // 0.2.0-dev.32.36.1 (HTR, slow D: drive): the console folder's timer runs all session (menus and pauses too); four
    // looks a second were the most frequent file-system poll Kiln made
    [Fact]
    public void The_console_folder_is_looked_at_no_more_than_once_a_second() =>
        Assert.True(ConsoleControl.PollEveryMs >= 1000, $"the console folder is polled every {ConsoleControl.PollEveryMs} ms");
}
