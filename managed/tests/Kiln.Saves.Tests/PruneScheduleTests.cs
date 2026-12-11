// SPDX-License-Identifier: MIT
// 0.2.0-dev.32.36.1 (HTR, 2026-12-10): the first pruning of a session read every manifest (about 200 files, 10-11 s on a
// hard drive) at the first autosave after load, while the game streamed the world in from the same disk. It now runs at
// the 3rd confirmation. The suite's pruning tests were written for the 1st, 11th, 21st...: they keep that schedule.
using System.Runtime.CompilerServices;
using Xunit;

namespace Kiln;

internal static class PruneScheduleForTests
{
    [ModuleInitializer]
    internal static void OldSchedule() => WorldStore.PruneFirst = 1;
}

[Collection("instance data")]
public sealed class PruneScheduleTests
{
    [Fact]
    public void The_first_pruning_waits_for_the_third_confirmation_then_every_tenth()
    {
        Assert.Equal(3, WorldStore.DefaultPruneFirst);
        var before = WorldStore.PruneFirst;
        try
        {
            WorldStore.PruneFirst = WorldStore.DefaultPruneFirst;
            var prunes = Enumerable.Range(1, 33).Where(WorldStore.PrunesAt).ToArray();
            Assert.Equal([3, 13, 23, 33], prunes);
        }
        finally
        {
            WorldStore.PruneFirst = before;
        }
    }

    [Fact]
    public void The_first_confirmations_after_load_do_not_prune()
    {
        var backend = Backend.Current;
        var before = WorldStore.PruneFirst;
        var log = new Lines();
        using var h = new InstanceHarness();
        try
        {
            Backend.Current = log;
            WorldStore.PruneFirst = WorldStore.DefaultPruneFirst;
            InstanceHarness.Store.GetBundleRaw("world/mod-0", "mod-0").Keys["state"] = new WorldStore.Slot { Json = "{\"v\":1}" };
            for (uint gen = 1; gen <= 3; gen++)
            {
                InstanceHarness.Store.Stage(gen, SaveReason.Autosave, late: false);
                InstanceHarness.Store.Commit(gen, 1000 + gen, SaveReason.Autosave);
                InstanceHarness.Written();
            }
            Assert.DoesNotContain("; pruning ", log.Confirmed(1));
            Assert.DoesNotContain("; pruning ", log.Confirmed(2));
            Assert.Contains("; pruning ", log.Confirmed(3));
        }
        finally
        {
            Backend.Current = backend;
            WorldStore.PruneFirst = before;
        }
    }

    private sealed class Lines : IKilnBackend
    {
        private readonly List<string> _lines = [];
        public string Version => "test";
        public bool IsTickThread => true;
        public bool HasFeature(string name) => false;
        public nint Service(string name, uint minVersion) => 0;

        public void Log(ulong owner, LogLevel level, string text)
        {
            lock (_lines) _lines.Add(text);
        }

        public string Confirmed(uint gen)
        {
            lock (_lines) return Assert.Single(_lines, l => l.StartsWith($"Kiln.Saves: confirmed mod data generation {gen} ", StringComparison.Ordinal));
        }
    }
}
