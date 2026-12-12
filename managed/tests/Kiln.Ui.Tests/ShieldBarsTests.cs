// SPDX-License-Identifier: MIT
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Kiln.FakeUi;
using Xunit;

namespace Kiln.PlayerBarsTests;

[Collection(UiSerial.Name)]
public sealed unsafe class ShieldBarsTests : IDisposable
{
    private readonly Func<bool> _server = ShieldBarsRuntime.IsServer;
    private readonly Func<bool> _client = ShieldBarsRuntime.IsGameClient;
    private readonly Func<bool> _joined = ShieldBarsRuntime.IsJoined;
    private readonly Func<uint> _session = ShieldBarsRuntime.ClientSession;

    public ShieldBarsTests()
    {
        ShieldBarsRuntime.ResetForTests();
        ShieldBarsRuntime.IsServer = () => false;
        ShieldBarsRuntime.IsGameClient = () => true;
        ShieldBarsRuntime.IsJoined = () => true;
        ShieldBarsRuntime.ClientSession = () => 1;
    }

    public void Dispose()
    {
        ShieldBarsRuntime.IsServer = _server;
        ShieldBarsRuntime.IsGameClient = _client;
        ShieldBarsRuntime.IsJoined = _joined;
        ShieldBarsRuntime.ClientSession = _session;
        ShieldBarsRuntime.ResetForTests();
    }

    [Fact]
    public void First_snapshot_before_the_ui_tick_belongs_to_the_new_session()
    {
        ShieldBarsRuntime.OnShields(new(1, 1, [(42, 30, 1)]));
        ShieldBarsRuntime.Tick(1);
        Assert.True(ShieldBarsRuntime.TryShown(42, out var amount, out _));
        Assert.Equal(30, amount);
        ShieldBarsRuntime.ClientSession = () => 2;
        ShieldBarsRuntime.Tick(2);
        Assert.False(ShieldBarsRuntime.TryShown(42, out _, out _));
    }

    [Fact]
    public void An_unloading_mod_cannot_put_a_shield_back_after_cleanup()
    {
        var mod = HostAccess.CreateContext(new ModInfo("shield-test", "Shield", "1.0.0", Path.GetTempPath()), 42, Path.GetTempPath());
        mod.Retire(); // after Set's first alive check, before the write
        Assert.Throws<InvalidOperationException>(() => ShieldBarsRuntime.SetSource(ShieldBarsRuntime.SourceOf(mod), mod, 42, 1, 0));
        Assert.False(ShieldBarsRuntime.TryShown(42, out _, out _));
    }

    [Fact]
    public void At_the_client_limit_a_new_shield_gets_the_slot_freed_in_the_same_update()
    {
        var before = Enumerable.Range(1, ShieldBarsRuntime.MaxEntities).ToDictionary(id => (uint)id, id => (id, 1u));
        var after = new Dictionary<uint, (int, uint)>(before);
        after.Remove(1);
        after.Add(5000, (30, 1));
        foreach (var part in ShieldBarsRuntime.MessagesFor(before.Select(x => (x.Key, x.Value.id, 1u)).ToArray(), 1, 1024))
            ShieldBarsRuntime.OnShields(part);
        Assert.True(ShieldBarsRuntime.TryShown(1, out _, out _));
        var updates = ShieldBarsRuntime.Changes(before, after, full: false);
        Assert.Equal(2, updates.Count);
        foreach (var part in ShieldBarsRuntime.MessagesFor(updates.ToArray(), 0, 16))
            ShieldBarsRuntime.OnShields(part);
        Assert.False(ShieldBarsRuntime.TryShown(1, out _, out _));
        Assert.True(ShieldBarsRuntime.TryShown(5000, out var amount, out _));
        Assert.Equal(30, amount);
    }

    private static readonly HashSet<uint> Drawn = [];
    private static bool _failNext;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SetShield(uint entity, int amount, uint rgba)
    {
        if (_failNext) { _failNext = false; return 1; }
        if (amount <= 0) Drawn.Remove(entity);
        else if (Drawn.Count < 512 || Drawn.Contains(entity)) Drawn.Add(entity);
        else return 1;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SetOwnShield(int amount, uint rgba) => 0;

    [Fact]
    public void Native_rotation_frees_the_old_slot_first_and_retries_a_failed_write()
    {
        Drawn.Clear();
        _failNext = false;
        var table = new PlayerBarsNative.Table { SetShield = &SetShield, SetOwnShield = &SetOwnShield };
        for (uint id = 1; id <= 513; id++) ShieldBarsRuntime.SetSource("test", null, id, 20, 1);
        ShieldBarsRuntime.Push(1, 0, &table);
        Assert.Equal(512, Drawn.Count);
        Assert.DoesNotContain(513u, Drawn);
        ShieldBarsRuntime.SetSource("test", null, 1, 0, 0);
        ShieldBarsRuntime.Push(2, 0, &table);
        Assert.Contains(513u, Drawn);
        Assert.DoesNotContain(1u, Drawn);
        _failNext = true;
        ShieldBarsRuntime.SetSource("test", null, 2, 0, 0);
        ShieldBarsRuntime.Push(3, 0, &table);
        Assert.Contains(2u, Drawn);
        ShieldBarsRuntime.Push(4, 0, &table);
        Assert.DoesNotContain(2u, Drawn);
        _failNext = true;
        ShieldBarsRuntime.SetSource("test", null, 514, 10, 1);
        ShieldBarsRuntime.Push(5, 0, &table);
        Assert.DoesNotContain(514u, Drawn);
        ShieldBarsRuntime.Push(6, 0, &table);
        Assert.Contains(514u, Drawn);
    }
}
