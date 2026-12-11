// SPDX-License-Identifier: MIT
// kiln#116 (0.2.0-dev.32.37): Abilities.Impacts over the kit's fake server world (Kiln.TestKit ImpactsFake.cs): reading
// the pool and its instances, Release through the game's end path (the pool drops after the game's next step), tracks
// and their notes, a track's clean-up rule, a mod's tracks going with it, the pressure watch, and the table's layout
// against kiln_abilities.h. The native rules themselves: native/services/abilities/tests/impact_watch_test.cpp; the game:
// the lab (docs/kiln/services/abilities.md "Impact instances").
using System.Runtime.InteropServices;
using Kiln;
using Kiln.TestKit;
using Xunit;

namespace Kiln.AbilitiesTests;

public sealed class ImpactInstancesTests : IDisposable
{
    private static readonly Guid Melee = new("0c3a7176-9336-47a3-ae98-d9433ac5ffbb");
    private static readonly Guid Stamina = new("1704a6f1-a0a9-4c84-b31c-a95365b4d742");
    private static readonly Guid HitTemplate = new("5a1d0c3e-0000-4000-8000-00000000aa01");
    private readonly List<ModContext> _mods = [];

    public ImpactInstancesTests() => ImpactTracking.Reset();

    public void Dispose()
    {
        foreach (var m in _mods) m.Retire();
        ImpactTracking.Reset();
    }

    private ModContext Mod(string id, ulong owner)
    {
        var m = HostAccess.CreateContext(new ModInfo(id, id, "1.0.0", AppContext.BaseDirectory), owner, AppContext.BaseDirectory);
        _mods.Add(m);
        return m;
    }

    private static T As<T>(KilnHarness kiln, ModContext mod, Func<T> f) => kiln.Run(() =>
    {
        var outer = ModContext.CurrentMod;
        ModContext.CurrentMod = mod;
        try
        {
            return f();
        }
        finally
        {
            ModContext.CurrentMod = outer;
        }
    });

    [Fact]
    public void TheTableTailMatchesTheNativeHeader()
    {
        // kiln_abilities.h: impact_pool .. impact_notes after buff_apply_item (320), sizeof(KilnAbilitiesApi) == 384
        Assert.Equal(320, (int)Marshal.OffsetOf<AbilitiesNative.TableV3>(nameof(AbilitiesNative.TableV3.BuffApplyItem)));
        Assert.Equal(328, (int)Marshal.OffsetOf<AbilitiesNative.TableV3>(nameof(AbilitiesNative.TableV3.ImpactPool)));
        Assert.Equal(376, (int)Marshal.OffsetOf<AbilitiesNative.TableV3>(nameof(AbilitiesNative.TableV3.ImpactNotes)));
        Assert.Equal(384, Marshal.SizeOf<AbilitiesNative.TableV3>());
        Assert.Equal(88, Marshal.SizeOf<AbilitiesNative.ImpactInstanceRaw>());
        Assert.Equal(32, (int)Marshal.OffsetOf<AbilitiesNative.ImpactInstanceRaw>(nameof(AbilitiesNative.ImpactInstanceRaw.Fate)));
        Assert.Equal(56, (int)Marshal.OffsetOf<AbilitiesNative.ImpactInstanceRaw>(nameof(AbilitiesNative.ImpactInstanceRaw.Program)));
        Assert.Equal(72, (int)Marshal.OffsetOf<AbilitiesNative.ImpactInstanceRaw>(nameof(AbilitiesNative.ImpactInstanceRaw.Template)));
        Assert.Equal(48, Marshal.SizeOf<AbilitiesNative.ImpactPoolRaw>());
        Assert.Equal(32, Marshal.SizeOf<AbilitiesNative.ImpactTrackRaw>());
        Assert.Equal(8, (int)Marshal.OffsetOf<AbilitiesNative.ImpactTrackRaw>(nameof(AbilitiesNative.ImpactTrackRaw.Guid)));
        Assert.Equal(120, Marshal.SizeOf<AbilitiesNative.ImpactNoteRaw>());
        Assert.Equal(32, (int)Marshal.OffsetOf<AbilitiesNative.ImpactNoteRaw>(nameof(AbilitiesNative.ImpactNoteRaw.Instance)));
    }

    [Fact]
    public void LiveReadsEveryInstanceWithItsFateWhyAndNames()
    {
        using var kiln = new KilnHarness();
        kiln.Step();
        var hit = kiln.Impacts.Add(Melee, HitTemplate, root: 5001, target: 6001);
        var other = kiln.Impacts.Add(Stamina);
        kiln.Impacts.Orphan(hit, FakeImpactOrphan.EntityGone);

        var (live, orphans, pool, got, byProgram, byTemplate) = kiln.Run(() => (Abilities.Impacts.Live(), Abilities.Impacts.Orphaned(),
            Abilities.Impacts.Pool, Abilities.Impacts.Get(hit), Abilities.Impacts.Live(Stamina), Abilities.Impacts.Live(HitTemplate)));
        Assert.Equal(2, live.Count);
        Assert.Equal(2, pool!.Live);
        Assert.Equal(16L << 20, pool.CapacityBytes);
        var o = Assert.Single(orphans);
        Assert.Equal(hit, o.ImpactId);
        Assert.Equal((ImpactFate.Orphaned, ImpactOrphanReason.EntityGone), (o.Fate, o.Reason));
        Assert.Equal((new EntityId(5001), new EntityId(6001)), (o.Root, o.Target));
        Assert.Equal((Melee, HitTemplate), (o.Program, o.Template));
        // never empty: the template is not one kiln.spawn knows, so the program's shipped name
        Assert.Equal("Melee Hit", o.DisplayName);
        Assert.Equal(DisplayNameSource.Catalog, o.DisplayNameSource);
        Assert.Equal(hit, got!.ImpactId);
        Assert.Equal(other, Assert.Single(byProgram).ImpactId);
        Assert.Equal(hit, Assert.Single(byTemplate).ImpactId);
        var owned = live.Single(i => i.ImpactId == other);
        Assert.Equal((ImpactFate.Owned, ImpactOrphanReason.None, false), (owned.Fate, owned.Reason, owned.IsOrphaned));
        Assert.False(string.IsNullOrEmpty(owned.DisplayName));
        Assert.Null(kiln.Run(() => Abilities.Impacts.Get(0x7f000001)));
    }

    [Fact]
    public void ReleaseEndsAnOrphanThroughTheGamesEndPathAndThePoolDrops()
    {
        using var kiln = new KilnHarness();
        kiln.Step();
        var hit = kiln.Impacts.Add(Melee, HitTemplate);
        var keep = kiln.Impacts.Add(Melee, HitTemplate);
        kiln.Impacts.Orphan(hit);
        var released = new List<ImpactReleasedEvent>();
        using var sub = Events.On<ImpactReleasedEvent>(released.Add);

        Assert.Equal(ImpactReleaseResult.Released, kiln.Run(() => Abilities.Impacts.Release(hit)));
        Assert.Empty(kiln.Impacts.Ended);  // made in kiln.abilities' next Pre, not in the caller's code
        kiln.Step();                       // Pre: Kiln puts it on the game's end list
        Assert.Equal([hit], kiln.Impacts.Ended);
        Assert.Equal(ImpactReleaseResult.AlreadyEnding, kiln.Run(() => Abilities.Impacts.Release(hit)));
        kiln.Step();                       // the game's step drained it; the listener posts the event
        Assert.False(kiln.Impacts.IsLive(hit));
        Assert.True(kiln.Impacts.IsLive(keep));
        Assert.Equal(1, kiln.Run(() => Abilities.Impacts.Pool)!.Live);
        var e = Assert.Single(released);
        Assert.Equal(hit, e.Instance.ImpactId);
        Assert.Null(e.Track);
        Assert.Equal(ImpactReleaseResult.NotFound, kiln.Run(() => Abilities.Impacts.Release(hit)));
    }

    [Fact]
    public void ReleaseLeavesAnInstanceItsEntityStillRuns()
    {
        using var kiln = new KilnHarness();
        kiln.Step();
        var hit = kiln.Impacts.Add(Melee);
        Assert.Equal(ImpactReleaseResult.Owned, kiln.Run(() => Abilities.Impacts.Release(hit)));
        Assert.Equal(ImpactReleaseResult.Owned, kiln.Run(() => new ImpactInstance(hit).Release()));
        kiln.Step(3);
        Assert.Empty(kiln.Impacts.Ended);
        Assert.True(kiln.Impacts.IsLive(hit));
        // orphans whose entity (or an entity of its id) lives are not ended either: their entity is what to end
        kiln.Impacts.Orphan(hit, FakeImpactOrphan.Replaced);
        Assert.Equal(ImpactReleaseResult.EntityAlive, kiln.Run(() => Abilities.Impacts.Get(hit)!.Release()));
        kiln.Impacts.Orphan(hit, FakeImpactOrphan.ImpactGone);
        Assert.Equal(ImpactReleaseResult.EntityAlive, kiln.Run(() => Abilities.Impacts.Release(hit)));
        kiln.Step(2);
        Assert.Empty(kiln.Impacts.Ended);
        Assert.True(kiln.Impacts.IsLive(hit));
        // once its entity is gone it is released
        kiln.Impacts.Orphan(hit, FakeImpactOrphan.EntityGone);
        Assert.Equal(ImpactReleaseResult.Released, kiln.Run(() => Abilities.Impacts.Get(hit)!.Release()));
        kiln.Step(2);
        Assert.False(kiln.Impacts.IsLive(hit));
    }

    [Fact]
    public void ATrackNotesEachOfItsOrphansOnceAndNothingElse()
    {
        using var kiln = new KilnHarness();
        kiln.Step();
        var mod = Mod("impact-watcher", 0x7101);
        var mine = new List<ImpactOrphanedEvent>();
        var all = new List<ImpactOrphanedEvent>();
        using var sub = Events.On<ImpactOrphanedEvent>(all.Add);
        var tracker = As(kiln, mod, () => Abilities.Impacts.Track(Melee));
        tracker.Orphaned += mine.Add;
        var byTemplate = As(kiln, mod, () => Abilities.Impacts.Track(HitTemplate));
        var templated = new List<ImpactOrphanedEvent>();
        byTemplate.Orphaned += templated.Add;
        Assert.Equal(2, kiln.Impacts.Tracks);

        var hit = kiln.Impacts.Add(Melee);
        var stamina = kiln.Impacts.Add(Stamina);
        var templ = kiln.Impacts.Add(Stamina, HitTemplate);
        kiln.Impacts.Orphan(hit);
        kiln.Impacts.Orphan(stamina);
        kiln.Impacts.Orphan(templ, FakeImpactOrphan.ImpactGone);
        kiln.Step(5);

        var e = Assert.Single(mine);
        Assert.Equal((hit, ImpactOrphanReason.EntityGone), (e.Instance.ImpactId, e.Reason));
        Assert.True(e.Instance.Tracked);
        var t = Assert.Single(templated);
        Assert.Equal((templ, ImpactOrphanReason.ImpactGone, HitTemplate), (t.Instance.ImpactId, t.Reason, t.Template));
        Assert.Equal(2, all.Count);              // the untracked stamina orphan is nobody's
        Assert.Empty(kiln.Impacts.Ended);         // a track alone ends nothing
        Assert.Equal(3, kiln.Run(() => Abilities.Impacts.Pool)!.Live);
        tracker.Dispose();                        // off the tick thread: the track goes in the next tick
        Assert.False(tracker.Active);
        kiln.Step();
        Assert.Equal(1, kiln.Impacts.Tracks);
        kiln.Run(byTemplate.Dispose);             // on it: at once
        Assert.Equal(0, kiln.Impacts.Tracks);
    }

    [Fact]
    public void AutoReleaseEndsTheChosenOrphansAfterItsWait()
    {
        using var kiln = new KilnHarness();
        kiln.Step();
        var mod = Mod("impact-cleaner", 0x7102);
        var tracker = As(kiln, mod, () => Abilities.Impacts.AutoRelease(Melee, TimeSpan.FromSeconds(1)));
        var released = new List<ImpactReleasedEvent>();
        tracker.Released += released.Add;
        var gone = kiln.Impacts.Add(Melee);
        var replaced = kiln.Impacts.Add(Melee);
        var owned = kiln.Impacts.Add(Melee);
        kiln.Impacts.Orphan(gone, FakeImpactOrphan.EntityGone);
        kiln.Impacts.Orphan(replaced, FakeImpactOrphan.Replaced);

        kiln.Step(10);                            // 0.4 s of virtual time: not yet
        Assert.Empty(kiln.Impacts.Ended);
        kiln.Step(30);                            // past 1 s
        Assert.Equal([gone], kiln.Impacts.Ended);
        Assert.False(kiln.Impacts.IsLive(gone));
        Assert.True(kiln.Impacts.IsLive(replaced)); // its entity lives: never ended
        Assert.True(kiln.Impacts.IsLive(owned));
        var e = Assert.Single(released);
        Assert.Same(tracker, e.Track);
        Assert.Equal(gone, e.Instance.ImpactId);
        Assert.True(tracker.AutoRelease);
    }

    [Fact]
    public void AModsTracksAndCleanUpGoWhenItUnloads()
    {
        using var kiln = new KilnHarness();
        kiln.Step();
        var mod = Mod("impact-leaver", 0x7103);
        var tracker = As(kiln, mod, () => Abilities.Impacts.AutoRelease(Melee));
        Assert.Equal(1, kiln.Impacts.Tracks);
        kiln.Run(mod.Retire);
        Assert.False(tracker.Active);
        Assert.Equal(0, kiln.Impacts.Tracks);
        var hit = kiln.Impacts.Add(Melee);
        kiln.Impacts.Orphan(hit);
        kiln.Step(5);
        Assert.Empty(kiln.Impacts.Ended);         // its rule went with it
        Assert.True(kiln.Impacts.IsLive(hit));
    }

    [Fact]
    public void ThePressureWatchFiresOncePerCrossing()
    {
        using var kiln = new KilnHarness();
        kiln.Step();
        var mod = Mod("impact-pressure", 0x7104);
        var watch = As(kiln, mod, () => Abilities.Impacts.WatchPressure(50));
        var crossed = new List<ImpactPoolPressureEvent>();
        watch.Crossed += crossed.Add;
        kiln.Impacts.UsedBytes = 7L << 20;        // 43.75 %
        kiln.Step(30);
        Assert.Empty(crossed);
        kiln.Impacts.UsedBytes = 9L << 20;        // 56.25 %
        kiln.Step(30);
        var e = Assert.Single(crossed);
        Assert.Equal(50, e.Threshold);
        Assert.Equal(56.25, e.Pool.UsedPercent, 2);
        kiln.Impacts.UsedBytes = (long)(8.5 * (1 << 20)); // 53 %: still over, no repeat; not under the re-arm level
        kiln.Step(30);
        kiln.Impacts.UsedBytes = 7L << 20;        // under 45 %: re-armed
        kiln.Step(30);
        kiln.Impacts.UsedBytes = 9L << 20;
        kiln.Step(30);
        Assert.Equal(2, crossed.Count);
        watch.Dispose();
        kiln.Impacts.UsedBytes = 1L << 20;
        kiln.Step(30);
        kiln.Impacts.UsedBytes = 9L << 20;
        kiln.Step(30);
        Assert.Equal(2, crossed.Count);
    }

    // review fix: a threshold of 5 % or less used to default to re-arm below 0 %, so it fired once and never again
    [Fact]
    public void ALowThresholdReArmsAtHalfOfIt()
    {
        using var kiln = new KilnHarness();
        kiln.Step();
        var mod = Mod("impact-pressure-low", 0x7105);
        var watch = As(kiln, mod, () => Abilities.Impacts.WatchPressure(4));
        Assert.Equal(2, watch.RearmBelow);
        Assert.Equal(45, Abilities.Impacts.DefaultRearm(50));
        var crossed = new List<ImpactPoolPressureEvent>();
        watch.Crossed += crossed.Add;
        kiln.Impacts.UsedBytes = 1L << 20;        // 6.25 %
        kiln.Step(30);
        kiln.Impacts.UsedBytes = 1L << 18;        // 1.56 %: under 2 %, re-armed
        kiln.Step(30);
        kiln.Impacts.UsedBytes = 1L << 20;
        kiln.Step(30);
        Assert.Equal(2, crossed.Count);
        var once = As(kiln, mod, () => Abilities.Impacts.WatchPressure(4, 0));
        Assert.Equal(0, once.RearmBelow);
    }

    [Fact]
    public void WithoutAServerWorldTheMembersSaySo()
    {
        using var kiln = new KilnHarness();
        kiln.Step();
        kiln.Impacts.Available = false;
        Assert.False(kiln.Run(() => Abilities.Impacts.Available));
        Assert.Null(kiln.Run(() => Abilities.Impacts.Pool));
        Assert.Throws<KilnUnavailableException>(() => kiln.Run(() => Abilities.Impacts.Live()));
        kiln.Impacts.Available = true;
        Assert.True(kiln.Run(() => Abilities.Impacts.Available));
        Assert.Throws<ArgumentException>(() => kiln.Run(() => Abilities.Impacts.Track(Guid.Empty)));
        Assert.Throws<ArgumentOutOfRangeException>(() => kiln.Run(() => Abilities.Impacts.AutoRelease(Melee, TimeSpan.FromDays(2))));
        Assert.Throws<ArgumentOutOfRangeException>(() => kiln.Run(() => Abilities.Impacts.WatchPressure(0)));
    }
}
