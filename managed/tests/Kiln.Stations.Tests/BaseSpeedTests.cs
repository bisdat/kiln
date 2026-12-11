// SPDX-License-Identifier: MIT
// The per-base production speed (0.2.0-dev.32.37, Bases.SetProductionSpeedFactor) on a fake kiln.stations: what Kiln asks
// of set_base_speed (the calling mod's owner, the key, the factor), the argument, thread and capability errors, a mod's
// values going with the mod, the read-back, StationInfo.SpeedFactor, and StationKind.Loom. What the game does with the
// factor is native (stations_test.cpp speed_step) and docs/re/stations.md section 17.
using System.Text.Json;
using Kiln;
using Kiln.TestKit;
using Xunit;

namespace Kiln.StationsTests;

public sealed unsafe class BaseSpeedTests : IDisposable
{
    private static readonly Guid Home = StationsTests.AltarGuid;
    private readonly StationsTests.Fake _fake = new();

    public BaseSpeedTests()
    {
        StationsCore.UseBackend(_fake);
        BaseSpeedState.ResetForTests();
    }

    public void Dispose()
    {
        StationsCore.UseBackend(null);
        BaseSpeedState.ResetForTests();
    }

    private static KilnHarness Kit()
    {
        var k = new KilnHarness();
        k.Capabilities.Override(Stations.SpeedCapability, true);
        k.Capabilities.Override(Stations.ReadCapability, true);
        return k;
    }

    private sealed class SpeedMod : Mod
    {
        public override void OnLoad() => Bases.SetProductionSpeedFactor(new BaseId(Home), 1.4);
    }

    [Fact]
    public void A_mods_factor_goes_to_kiln_stations_under_its_owner_and_goes_with_the_mod()
    {
        using var h = Kit();
        var mod = h.Load<SpeedMod>(new ModManifest("speed-test"));
        h.Step(2);
        Assert.True(mod.IsLoaded, mod.Error);
        var (owner, key, factor) = Assert.Single(_fake.SpeedSets);
        Assert.NotEqual(0ul, owner);  // the mod's own owner, not Kiln's
        Assert.Equal(Home, key);
        Assert.Equal(1.4, factor);
        h.Unload(mod);
        Assert.Equal([owner], _fake.SpeedClears);  // its values go when it unloads
    }

    [Fact]
    public void Set_clear_and_read_back()
    {
        using var h = Kit();
        h.Run(() => Bases.SetProductionSpeedFactor(new BaseId(Home), 2.0));
        h.Run(() => Bases.SetProductionSpeedFactor(new BaseId(Home), 0.001));   // no Kiln clamp beyond > 0 and finite
        h.Run(() => Bases.SetProductionSpeedFactor(new BaseId(Home), 1000.0));
        h.Run(() => Bases.ClearProductionSpeedFactor(new BaseId(Home)));        // 1.0 removes
        Assert.Equal([2.0, 0.001, 1000.0, 1.0], _fake.SpeedSets.Select(s => s.Factor));
        h.Run(Bases.ClearProductionSpeedFactors);
        Assert.Single(_fake.SpeedClears);
        _fake.Speeds[Home] = 1.4 * 1.2;  // two mods' values, multiplied by kiln.stations
        Assert.Equal(1.4 * 1.2, Bases.ProductionSpeedFactor(new BaseId(Home)), 12);  // any thread
        Assert.Equal(1.0, Bases.ProductionSpeedFactor(new BaseId(Guid.NewGuid())));
        Assert.Equal(1.0, Bases.ProductionSpeedFactor(BaseId.None));
        _fake.HasSpeed = false;  // an older kiln.stations: nothing applies
        Assert.Equal(1.0, Bases.ProductionSpeedFactor(new BaseId(Home)));
    }

    [Fact]
    public void Arguments_thread_and_availability_are_checked()
    {
        using var h = Kit();
        Assert.Throws<InvalidOperationException>(() => Bases.SetProductionSpeedFactor(new BaseId(Home), 2.0));  // not the tick thread
        h.Run(() => Assert.Throws<ArgumentException>(() => Bases.SetProductionSpeedFactor(BaseId.None, 2.0)));
        foreach (var bad in new[] { 0.0, -1.0, double.NaN, double.PositiveInfinity, double.NegativeInfinity })
            h.Run(() => Assert.Throws<ArgumentOutOfRangeException>(() => Bases.SetProductionSpeedFactor(new BaseId(Home), bad)));
        Assert.Empty(_fake.SpeedSets);
        _fake.SpeedResult = StationsNative.Unavailable;  // stations.speed off on this build
        var e = h.Run(() => Assert.Throws<KilnUnavailableException>(() => Bases.SetProductionSpeedFactor(new BaseId(Home), 2.0)));
        Assert.Equal(Stations.SpeedCapability, e.Capability);
        h.Run(() => Bases.ClearProductionSpeedFactor(new BaseId(Home)));  // removing what cannot be set is no error
        _fake.SpeedResult = 0;
        _fake.HasSpeed = false;  // an older kiln.stations
        h.Run(() => Assert.Throws<KilnUnavailableException>(() => Bases.SetProductionSpeedFactor(new BaseId(Home), 2.0)));
        h.Run(() => Bases.ClearProductionSpeedFactor(new BaseId(Home)));
    }

    [Fact]
    public void A_stations_speed_factor_comes_from_kiln_stations()
    {
        using var h = Kit();
        var s = new StationsNative.Station { Size = (uint)sizeof(StationsNative.Station), Entity = 3301, Workshop = 0x51, BaseIndex = -1, Speed = 2.5f };
        Assert.Equal(2.5, h.Run(() => StationsCore.InfoOf(s).SpeedFactor));
        s.Speed = 0;  // a kiln.stations before 0.2.0-dev.32.37 (reserved, 0)
        Assert.Equal(1.0, h.Run(() => StationsCore.InfoOf(s).SpeedFactor));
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
        Assert.Equal(192, (int)System.Runtime.InteropServices.Marshal.OffsetOf<StationsNative.Station>("LeftNs"));  // reserved[1..2] before
        Assert.Equal(200, sizeof(StationsNative.Station));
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
