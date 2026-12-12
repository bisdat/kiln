// SPDX-License-Identifier: MIT
// A station cycle's time (0.2.0-dev.32.37): Stations.SetTimeLeft's request to a fake kiln.stations (KILN_STATION_SET_TIME_LEFT,
// time_left_ns), its argument, thread and capability checks, StationInfo.TimeLeft from the station read, and
// StationCycleStartedEvent from the watch's records (with the time left read at the event). What the game does with the write
// is native (stations_test.cpp time_left_write) and docs/re/stations.md section 17. Also StationKind.Loom.
using System.Runtime.InteropServices;
using System.Text.Json;
using Kiln;
using Kiln.TestKit;
using Xunit;

namespace Kiln.StationsTests;

public sealed unsafe class TimeLeftTests : IDisposable
{
    private readonly StationsTests.Fake _fake = new();

    public TimeLeftTests() => StationsCore.UseBackend(_fake);

    public void Dispose() => StationsCore.UseBackend(null);

    private static KilnHarness Kit(bool timeLeft = true)
    {
        var k = new KilnHarness();
        foreach (var c in new[] { Stations.ReadCapability, Stations.ControlCapability, Stations.EventsCapability })
            k.Capabilities.Override(c, true);
        k.Capabilities.Override(Stations.TimeLeftCapability, timeLeft);
        return k;
    }

    [Fact]
    public void SetTimeLeft_submits_the_action_with_its_time_left()
    {
        using var h = Kit();
        h.Run(() => { _ = Stations.SetTimeLeft(new EntityId(3301), TimeSpan.FromSeconds(7.5)); });
        h.Run(() => { _ = Stations.SetTimeLeft(new EntityId(3301), TimeSpan.Zero); });
        h.Run(() => { _ = Stations.SetTimeLeft(new EntityId(3301), TimeSpan.MaxValue); });  // past the cap: the cap
        var r = _fake.Submitted.Select(x => x.Request).ToArray();
        Assert.Equal(3, r.Length);
        Assert.All(r, x => Assert.Equal((StationsNative.SetTimeLeftAction, 0u, 3301u, 0u, 0u), (x.Action, x.Flags, x.Station, x.Crafts, x.RecipeId)));
        Assert.Equal([7_500_000_000L, 0L, 1L << 61], r.Select(x => x.TimeLeftNs));
        Assert.Equal(TimeSpan.FromTicks((1L << 61) / 100), Stations.MaxTimeLeft);
    }

    [Fact]
    public void SetTimeLeft_checks_its_arguments_thread_and_capability()
    {
        using var h = Kit();
        Assert.Throws<InvalidOperationException>(() => { _ = Stations.SetTimeLeft(new EntityId(3301), TimeSpan.FromSeconds(1)); });  // not the tick thread
        h.Run(() => Assert.Throws<ArgumentOutOfRangeException>(() => { _ = Stations.SetTimeLeft(new EntityId(3301), TimeSpan.FromTicks(-1)); }));
        h.Run(() => Assert.Throws<ArgumentException>(() => { _ = Stations.SetTimeLeft(EntityId.None, TimeSpan.FromSeconds(1)); }));
        Assert.Empty(_fake.Submitted);
    }

    [Fact]
    public void SetTimeLeft_needs_its_capability()
    {
        using var off = Kit(timeLeft: false);
        var e = off.Run(() => Assert.Throws<KilnUnavailableException>(() => { _ = Stations.SetTimeLeft(new EntityId(3301), TimeSpan.FromSeconds(1)); }));
        Assert.Equal(Stations.TimeLeftCapability, e.Capability);
        Assert.Empty(_fake.Submitted);
    }

    [Fact]
    public void A_stations_time_left_comes_from_kiln_stations_when_it_says_so()
    {
        using var h = Kit();
        var s = new StationsNative.Station { Size = (uint)sizeof(StationsNative.Station), Entity = 3301, Workshop = 0x51, BaseIndex = -1, LeftNs = 45_500_000_000 };
        Assert.Null(h.Run(() => StationsCore.InfoOf(s).TimeLeft));            // no flag (no cycle, or an older kiln.stations)
        s.Flags = StationsNative.FlagTimeLeft;
        Assert.Equal(TimeSpan.FromSeconds(45.5), h.Run(() => StationsCore.InfoOf(s).TimeLeft));
        s.LeftNs = -5;                                                        // never below zero
        Assert.Equal(TimeSpan.Zero, h.Run(() => StationsCore.InfoOf(s).TimeLeft));
        s.Flags = StationsNative.FlagStopPending | StationsNative.FlagTimeLeft;
        Assert.True(h.Run(() => StationsCore.InfoOf(s).StopPending));
        Assert.Equal(192, (int)Marshal.OffsetOf<StationsNative.Station>("LeftNs"));  // reserved[2..3] before
        Assert.Equal(200, sizeof(StationsNative.Station));
    }

    [Fact]
    public void A_cycle_whose_scaled_duration_overflows_has_no_known_end()
    {
        using var h = Kit();
        var s = new StationsNative.Station
        {
            Size = (uint)sizeof(StationsNative.Station), Entity = 3301, Workshop = 0x51, BaseIndex = -1,
            DurationNs = long.MinValue, // the game's result for an out-of-range conversion
        };
        var info = h.Run(() => StationsCore.InfoOf(s));
        Assert.Equal(TimeSpan.Zero, info.Duration);
        Assert.Null(info.TimeLeft);
    }

    [Fact]
    public void A_cycle_start_record_becomes_an_event_with_the_time_left()
    {
        using var h = Kit();
        var started = new List<StationCycleStartedEvent>();
        h.Run(() => Events.On<StationCycleStartedEvent>(started.Add));
        h.Run(StationsCore.PumpOnce);
        Assert.Equal([true], _fake.Watches);  // the event alone turns the watch on
        _fake.StationRows[3301] = new StationsNative.Station
        {
            Size = (uint)sizeof(StationsNative.Station), Entity = 3301, Workshop = 0x51, BaseIndex = 0, Flags = StationsNative.FlagTimeLeft,
            LeftNs = 119_950_000_000,
        };
        _fake.Ring.Add(new StationsNative.Event
        {
            Size = (uint)sizeof(StationsNative.Event), Kind = StationsNative.EvCycleStarted, Seq = (ulong)_fake.Ring.Count + 1, Step = 200,
            Station = 3301, Workshop = 0x51, StateBefore = (byte)StationState.Running, StateAfter = (byte)StationState.Running,
            RunningBefore = 0xeef2875d, RunningAfter = 0xeef2875d, BaseIndex = 0, Base = StationsNative.IdOf(StationsTests.AltarGuid),
        });
        h.Run(StationsCore.PumpOnce);
        var e = Assert.Single(started);
        Assert.Equal((new EntityId(3301), 0xeef2875du, 0x51u, 0, new BaseId(StationsTests.AltarGuid)), (e.Station, e.Recipe, e.Workshop, e.BaseIndex, e.Base));
        Assert.Equal(TimeSpan.FromSeconds(119.95), e.TimeLeft);
        Assert.True(e.Involves(new EntityId(3301)));
        // the recipe on the per-base speed of a mod: its time left divided by the factor
        h.Run(() => { _ = Stations.SetTimeLeft(e.Station, e.TimeLeft!.Value / 4); });
        Assert.Equal(29_987_500_000L, Assert.Single(_fake.Submitted).Request.TimeLeftNs);
    }

    [Fact]
    public void The_loom_is_a_timed_station_kind()
    {
        Assert.Contains(StationKind.Loom, StationKind.All);
        Assert.Equal(("loom", "Prop_NPC_Loom", "T4_Loom_Factory", "0x3a3cc728", true),
            (StationKind.Loom.Key, StationKind.Loom.Item, StationKind.Loom.Template, StationKind.Loom.Workshop, StationKind.Loom.Timed));
        Assert.Equal(StationKind.All.Length, StationKind.All.Select(k => k.Key).Distinct().Count());
        Assert.Same(StationKind.Loom, JsonSerializer.Deserialize<StationKind>("\"loom\""));  // blocks' "kind": "loom"
    }
}
