// SPDX-License-Identifier: MIT
using Kiln;
using Xunit;

namespace ReplicationTests;

/// <summary>0.2.0-dev.32.36.1 (HTR, 2026-12-10, "awful"): the remap's answers are asked on the server tick at a player's
/// join; their first ask read replication.json there and waited for a disk that answers in seconds. On the tick they now
/// answer at once with their defaults until the pool has read the file, then follow it.</summary>
[Collection("sidecars")]  // runs alone: it changes OffTickPoller.InlineForTests and WatchedFiles for the process
public sealed class RemapSlowDiskTests
{
    [Fact]
    public void The_remap_answers_on_the_tick_without_waiting_for_a_slow_disk_then_follow_the_file()
    {
        var dir = Directory.CreateTempSubdirectory("kiln-remap-slow").FullName;
        var saved = KilnPaths.Config;
        var inline = OffTickPoller.InlineForTests;
        var open = new ManualResetEventSlim(false);
        var tickThread = -1;
        var tickAsks = 0;
        try
        {
            KilnPaths.Config = dir;
            OffTickPoller.InlineForTests = false;  // as in a game
            WatchedFiles.ResetForTests();
            File.WriteAllText(Path.Combine(dir, "replication.json"), """{ "kilnClientsMissingItems": "hide", "vanillaWithoutRemap": "allow" }""");
            WatchedFiles.OnTickThread = () => Environment.CurrentManagedThreadId == Volatile.Read(ref tickThread);
            WatchedFiles.StampOf = path =>
            {
                if (Environment.CurrentManagedThreadId == Volatile.Read(ref tickThread)) Interlocked.Increment(ref tickAsks);
                open.Wait(TimeSpan.FromSeconds(30));
                return ConfigFile.DiskStamp(path);
            };

            bool show = false, allow = true;
            var t = new Thread(() =>
            {
                Volatile.Write(ref tickThread, Environment.CurrentManagedThreadId);
                show = ItemRemap.KilnClientsSeeMissingItems();
                allow = ItemRemap.AllowWithoutRemap();
            }) { IsBackground = true };
            t.Start();
            Assert.True(t.Join(3000), "the tick waited for a disk that did not answer");
            Assert.True(show);    // the defaults while the file is read off the tick: "show"
            Assert.False(allow);  // and "refuse" (fails closed)
            Assert.Equal(0, tickAsks);

            open.Set();
            var sw = System.Diagnostics.Stopwatch.StartNew();
            do
            {
                var u = new Thread(() =>
                {
                    Volatile.Write(ref tickThread, Environment.CurrentManagedThreadId);
                    show = ItemRemap.KilnClientsSeeMissingItems();
                    allow = ItemRemap.AllowWithoutRemap();
                });
                u.Start();
                Assert.True(u.Join(3000));
                if (!show && allow) break;
                Thread.Sleep(10);
            } while (sw.ElapsedMilliseconds < 10_000);
            Assert.False(show);  // the file's "hide"
            Assert.True(allow);  // the file's "allow"
            Assert.Equal(0, tickAsks);
        }
        finally
        {
            open.Set();
            WatchedFiles.ResetForTests();
            KilnPaths.Config = saved;
            OffTickPoller.InlineForTests = inline;
            try { Directory.Delete(dir, true); } catch (IOException) { }
        }
    }
}
