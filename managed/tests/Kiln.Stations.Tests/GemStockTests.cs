// SPDX-License-Identifier: MIT
// GitHub #210: CraftSourceOptions.Gems on the real managed API against the kit's kiln.stations fake:
// the opt-in flag, its filtered counts, the Shroud Forge linked-stock snapshot a Kiln client gets
// (GemStock: message 13 on kiln:craftstock) and its screen-gated hand-off to kiln-items.
// The native server payment and client price-test/display hooks are tested in
// native/services/items/tests/gem_sources_test.cpp and native/core/tests/ui_values_sources_test.inc.
using Kiln;
using Kiln.TestKit;
using Xunit;
namespace Kiln.StationsTests;

public sealed class GemStockTests : IDisposable
{
    private const uint Essence = 0x2b0cf1d5, Other = 0x11112222;

    public void Dispose() => GemStock.ResetForTests();

    private static GameScreen Hud(HudScreen hud) =>
        GameScreen.None with { State = GameUiState.Play, Kind = hud == HudScreen.InGame ? ScreenKind.InGame : ScreenKind.Other, Hud = hud };

    [Fact]
    public void Gems_is_off_by_default_and_recorded_when_asked_for()
    {
        Assert.False(new CraftSourceOptions().Gems);
        using var h = new KilnHarness();
        var player = h.Players.Join("Smith", rights: PlayerPermissions.AccessInventories);
        var visitor = h.Players.Join("Visitor");
        h.Step();
        var essence = h.Items.AddItem("essence", 100);
        var other = h.Items.AddItem("other", 100);
        var a = h.Entities.Create(); h.Items.AddContainer(a).Put(essence, 4);
        var b = h.Entities.Create(); var inv = h.Items.AddContainer(b); inv.Put(essence, 12); inv.Put(other, 5);
        using var crafting = h.Run(() => Crafting.AddSource(player.Entity, a));
        using var gems = h.Run(() => Crafting.AddSource(player.Entity, b,
            new CraftSourceOptions { Gems = true, Filter = CraftSourceFilter.Allow, Items = [essence] }));
        using var refused = h.Run(() => Crafting.AddSource(visitor.Entity, b, new CraftSourceOptions { Gems = true }));
        Assert.Equal([false, true, true], h.Crafting.Sources.Select(s => s.Gems));
        Assert.Equal([false, false, false], h.Crafting.Sources.Select(s => s.Locks || s.Fills || s.Building || s.Respec || s.Altar));
        // crafting counts every link; Gems only the opted-in one, through its filter
        Assert.Equal(16, h.Crafting.Stock(player.Entity)[essence]);
        Assert.Equal(12, Assert.Single(h.Crafting.GemStock(player.Entity)).Value);
        Assert.Empty(h.Crafting.GemStock(visitor.Entity));  // no AccessInventories
        // the kit has no forge payer: source_stock's Gems row is unavailable, as where crafting.gem_sources is off
        Assert.Equal(StationsNative.Unavailable, h.Run(() => CraftingCore.GemStockRows(player.Entity)).Rc);
        Assert.False(h.Run(() => Capabilities.Is(Crafting.GemSourcesCapability)));
        // the snapshot follows the player's Gems links
        Assert.Equal((true, 1), GemStock.SessionOf(player.Entity));
        gems.Dispose();
        Assert.Equal((true, 0), GemStock.SessionOf(player.Entity));  // closes on next tick after Off goes out
        Assert.Empty(h.Crafting.GemStock(player.Entity));
    }

    [Fact]
    public void The_gem_snapshot_goes_to_the_players_Kiln_client_while_a_link_is_opted_in()
    {
        var sent = new List<(EntityId Player, GemStockRows Message)>();
        GemStock.SendHook = (p, m) => { sent.Add((p, m)); return true; };
        GemStock.SupportedHook = () => true;
        var rows = new[] { new StationsNative.Stack { Item = Essence, Count = 10 }, new StationsNative.Stack { Item = Other, Count = 0 } };
        GemStock.RowsHook = _ => (StationsNative.Ok, rows);
        var player = new EntityId(5);
        var s = GemStock.Track(player);
        Assert.Equal((true, 1), GemStock.SessionOf(player));
        GemStock.Pump(100);
        // zero-count rows are dropped; positive rows go out sorted
        Assert.Equal([new CraftStockRow(Essence, 10)], Assert.Single(sent).Message.Rows);
        Assert.True(sent[0].Message.Supported);
        GemStock.Pump(110);
        Assert.Single(sent);  // unchanged, not due
        rows[0].Count = 25;
        GemStock.Pump(131);
        Assert.Equal(2, sent.Count);
        Assert.Equal([new CraftStockRow(Essence, 25)], sent[^1].Message.Rows);
        GemStock.RowsHook = _ => (StationsNative.Unavailable, []);
        GemStock.Pump(162);
        Assert.False(sent[^1].Message.Supported);
        GemStock.RowsHook = _ => (StationsNative.Ok, rows);
        GemStock.SupportedHook = () => false;
        GemStock.Pump(193);
        Assert.False(sent[^1].Message.Supported);
        GemStock.SupportedHook = () => true;
        // join into the slot resends; earlier session handle never closes later session
        GemStock.Joined(player);
        GemStock.Pump(194);
        Assert.True(sent[^1].Message.Supported);
        GemStock.Gone(player);
        var s2 = GemStock.Track(player);
        GemStock.Untrack(player, s);
        Assert.Equal((true, 1), GemStock.SessionOf(player));
        GemStock.Untrack(player, s2);
        GemStock.Pump(195);
        Assert.False(sent[^1].Message.Supported);
        Assert.Equal((false, 0), GemStock.SessionOf(player));
    }

    [Fact]
    public void The_wire_message_round_trips_and_the_client_applies_it_only_while_ShroudForge_is_open()
    {
        Assert.Equal(13, GemStockRows.Id);  // 1 to 12 are taken on kiln:craftstock
        var w = new NetWriter();
        GemStockRows.Encode(new GemStockRows(true, [new(Essence, 25)]), w);
        var reader = new NetReader(w.WrittenSpan);
        var back = GemStockRows.Decode(ref reader);
        Assert.True(back.Supported && back.Rows.Single() == new CraftStockRow(Essence, 25));
        // duplicate item rejected
        var bad = new NetWriter();
        bad.Bool(true).UInt16(2).UInt32(Essence).UInt32(1).UInt32(Essence).UInt32(2);
        Assert.Throws<InvalidDataException>(() => { var rr = new NetReader(bad.WrittenSpan); GemStockRows.Decode(ref rr); });
        // over max rows rejected
        var many = new NetWriter();
        many.Bool(true).UInt16((ushort)(GemStock.MaxRows + 1));
        Assert.Throws<InvalidDataException>(() => { var rr = new NetReader(many.WrittenSpan); GemStockRows.Decode(ref rr); });
        // item 0 rejected
        var zeroItem = new NetWriter();
        zeroItem.Bool(true).UInt16(1).UInt32(0).UInt32(5);
        Assert.Throws<InvalidDataException>(() => { var rr = new NetReader(zeroItem.WrittenSpan); GemStockRows.Decode(ref rr); });
        // truncated buffers rejected
        Assert.ThrowsAny<Exception>(() => { var rr = new NetReader(ReadOnlySpan<byte>.Empty); GemStockRows.Decode(ref rr); });
        var trunc = new NetWriter();
        trunc.Bool(true).UInt16(1).UInt32(Essence);
        Assert.ThrowsAny<Exception>(() => { var rr = new NetReader(trunc.WrittenSpan); GemStockRows.Decode(ref rr); });
        // Off round-trips
        var off = new NetWriter();
        GemStockRows.Encode(GemStock.Off, off);
        var ro = new NetReader(off.WrittenSpan);
        Assert.False(GemStockRows.Decode(ref ro).Supported);

        var applied = new List<(bool On, int Rows)>();
        GemStock.ApplyHook = (on, r) => { applied.Add((on, r.Length)); return StationsNative.Ok; };
        GemStock.ServerSideHook = () => true;

        // Receiving rows while forge is closed caches them without turning native stock on yet
        Assert.True(GemStock.ClientReceive(back));
        Assert.Empty(applied);

        // Opening ShroudForge immediately applies cached rows
        GemStock.ClientChanged(Hud(HudScreen.InGame), Hud(HudScreen.ShroudForge));
        Assert.Equal([(true, 1)], applied);

        // Server update while forge is open pushes immediately
        Assert.True(GemStock.ClientReceive(new GemStockRows(true, [new(Essence, 30), new(Other, 2)])));
        Assert.Equal([(true, 1), (true, 2)], applied);

        // Closing ShroudForge immediately clears native stock
        GemStock.ClientChanged(Hud(HudScreen.ShroudForge), Hud(HudScreen.InGame));
        Assert.Equal([(true, 1), (true, 2), (false, 0)], applied);

        // Opening on a vanilla server never turns native stock on
        GemStock.ServerSideHook = () => false;
        GemStock.ClientChanged(Hud(HudScreen.InGame), Hud(HudScreen.ShroudForge));
        Assert.Equal(3, applied.Count);
    }

    [Fact]
    public void World_change_to_menu_or_vanilla_clears_cached_gem_stock()
    {
        var applied = new List<(bool On, int Rows)>();
        GemStock.ApplyHook = (on, r) => { applied.Add((on, r.Length)); return StationsNative.Ok; };
        GemStock.ServerSideHook = () => true;
        var rows = new GemStockRows(true, [new(Essence, 25)]);

        // Receive cached rows on Server A while forge is closed, leave to PreGame/Load, join Server B (no Gems)
        Assert.True(GemStock.ClientReceive(rows));
        GemStock.ClientChanged(Hud(HudScreen.InGame), GameScreen.None with { State = GameUiState.PreGame });
        GemStock.ClientChanged(GameScreen.None with { State = GameUiState.PreGame }, Hud(HudScreen.InGame));
        GemStock.ClientChanged(Hud(HudScreen.InGame), Hud(HudScreen.ShroudForge));
        Assert.Empty(applied);

        // Messages arriving while not on a Kiln server are not cached for later worlds either
        GemStock.ClientChanged(Hud(HudScreen.ShroudForge), Hud(HudScreen.InGame));
        GemStock.ServerSideHook = () => false;
        Assert.True(GemStock.ClientReceive(rows));
        GemStock.ServerSideHook = () => true;
        GemStock.ClientChanged(Hud(HudScreen.InGame), Hud(HudScreen.ShroudForge));
        Assert.Empty(applied);
    }

    [Fact]
    public void Screen_close_and_concurrent_receive_cannot_leave_native_stock_enabled()
    {
        using var entered = new ManualResetEventSlim();
        using var release = new ManualResetEventSlim();
        var applied = new List<(bool On, int Rows)>();
        var nativeOn = false;
        GemStock.ServerSideHook = () => true;
        GemStock.ApplyHook = (on, r) =>
        {
            if (on && !entered.IsSet)
            {
                entered.Set();
                release.Wait(TimeSpan.FromSeconds(5));
            }
            Volatile.Write(ref nativeOn, on);
            applied.Add((on, r.Length));
            return StationsNative.Ok;
        };

        GemStock.ClientChanged(Hud(HudScreen.InGame), Hud(HudScreen.ShroudForge));
        var rows = new GemStockRows(true, [new(Essence, 25)]);
        var recv = Task.Run(() => GemStock.ClientReceive(rows));
        Assert.True(entered.Wait(TimeSpan.FromSeconds(5)));
        var close = Task.Run(() => GemStock.ClientChanged(Hud(HudScreen.ShroudForge), Hud(HudScreen.InGame)));
        Thread.Sleep(50);
        release.Set();
        Task.WaitAll(recv, close);
        Assert.False(Volatile.Read(ref nativeOn));
        Assert.Equal([(true, 1), (false, 0)], applied);
    }

    [Fact]
    public void Pump_does_not_clobber_untrack_due_flag_during_deliver()
    {
        var sent = new List<GemStockRows>();
        var player = new EntityId(5);
        object? handle = null;
        GemStock.SupportedHook = () => true;
        GemStock.RowsHook = _ => (StationsNative.Ok, [new StationsNative.Stack { Item = Essence, Count = 10 }]);
        GemStock.SendHook = (p, m) =>
        {
            sent.Add(m);
            if (sent.Count == 1) GemStock.Untrack(p, handle);
            return true;
        };

        handle = GemStock.Track(player);
        GemStock.Pump(100);
        Assert.Single(sent);
        // Before RefreshSteps elapses, Untrack's Due=true must still drive immediate Off send and session cleanup
        GemStock.Pump(101);
        Assert.Equal(2, sent.Count);
        Assert.False(sent[1].Supported);
        Assert.Equal((false, 0), GemStock.SessionOf(player));
    }

    [Fact]
    public void The_gem_flags_and_table_checkpoint_reach_kiln_stations()
    {
        Assert.Equal((16u, 32u, 1024), (StationsNative.SourceGems, StationsNative.StockGems, StationsNative.MaxGemStock));
        Assert.False(CraftingCore.HasGemMembers((uint)StationsNative.TableRespecSources));
        Assert.True(CraftingCore.HasGemMembers((uint)StationsNative.TableGems));
        Assert.Equal(StationsNative.TableRespecSources + sizeof(long), StationsNative.TableGems);
        Assert.Equal("crafting.gem_sources", Crafting.GemSourcesCapability);
    }

    [Fact]
    public void Snapshot_arriving_during_loading_survives_non_play_transitions_until_ShroudForge_opens()
    {
        var applied = new List<(bool On, int Rows)>();
        GemStock.ApplyHook = (on, r) => { applied.Add((on, r.Length)); return StationsNative.Ok; };
        GemStock.ServerSideHook = () => true;

        var load = GameScreen.None with { State = GameUiState.Load };
        var intro = GameScreen.None with { State = GameUiState.LoreIntro };

        // Snapshot arrives while client is still on the loading screen
        GemStock.ClientChanged(GameScreen.None with { State = GameUiState.PreGame }, load);
        Assert.True(GemStock.ClientReceive(new GemStockRows(true, [new(Essence, 25)])));
        Assert.Empty(applied);

        // Additional non-Play transitions during join (e.g. Load -> LoreIntro -> Load) must NOT discard _latest
        GemStock.ClientChanged(load, intro);
        GemStock.ClientChanged(intro, load);
        GemStock.ClientChanged(load, Hud(HudScreen.InGame));
        Assert.Empty(applied);

        // Opening ShroudForge in Play immediately applies the cached snapshot
        GemStock.ClientChanged(Hud(HudScreen.InGame), Hud(HudScreen.ShroudForge));
        Assert.Equal([(true, 1)], applied);
    }

    [Fact]
    public void Aborting_load_to_menu_or_leaving_play_for_load_clears_cached_gem_stock()
    {
        var applied = new List<(bool On, int Rows)>();
        GemStock.ApplyHook = (on, r) => { applied.Add((on, r.Length)); return StationsNative.Ok; };
        GemStock.ServerSideHook = () => true;

        var load = GameScreen.None with { State = GameUiState.Load };
        var preGame = GameScreen.None with { State = GameUiState.PreGame };

        // Case 1: snapshot arrives during Load, then player cancels back to PreGame before entering Play
        Assert.True(GemStock.ClientReceive(new GemStockRows(true, [new(Essence, 25)])));
        GemStock.ClientChanged(load, preGame);
        GemStock.ClientChanged(preGame, load);
        GemStock.ClientChanged(load, Hud(HudScreen.InGame));
        GemStock.ClientChanged(Hud(HudScreen.InGame), Hud(HudScreen.ShroudForge));
        Assert.Empty(applied);

        // Case 2: snapshot in Play, then direct Play -> Load world switch without visiting PreGame
        Assert.True(GemStock.ClientReceive(new GemStockRows(true, [new(Essence, 25)])));
        GemStock.ClientChanged(Hud(HudScreen.InGame), Hud(HudScreen.ShroudForge));
        Assert.Equal([(true, 1)], applied);
        GemStock.ClientChanged(Hud(HudScreen.ShroudForge), load);
        Assert.Equal([(true, 1), (false, 0)], applied);
        GemStock.ClientChanged(load, Hud(HudScreen.InGame));
        GemStock.ClientChanged(Hud(HudScreen.InGame), Hud(HudScreen.ShroudForge));
        Assert.Equal(2, applied.Count);

        // Case 3: disconnect/server change clears cached snapshot during loading
        GemStock.ClientChanged(Hud(HudScreen.ShroudForge), Hud(HudScreen.InGame));
        GemStock.ClientChanged(Hud(HudScreen.InGame), preGame);
        GemStock.ClientChanged(preGame, load);
        Assert.True(GemStock.ClientReceive(new GemStockRows(true, [new(Essence, 25)])));
        GemStock.ClearClientCache();
        GemStock.ClientChanged(load, Hud(HudScreen.InGame));
        GemStock.ClientChanged(Hud(HudScreen.InGame), Hud(HudScreen.ShroudForge));
        Assert.Equal(2, applied.Count);

        // Case 4: ClientWorldSession change during Load clears stale snapshot
        var session = 1u;
        GemStock.WorldSessionHook = () => session;
        GemStock.ClientChanged(Hud(HudScreen.ShroudForge), preGame);
        GemStock.ClientChanged(preGame, load);
        Assert.True(GemStock.ClientReceive(new GemStockRows(true, [new(Essence, 25)])));
        session = 2u;
        GemStock.ClientChanged(load, GameScreen.None with { State = GameUiState.LoreIntro });
        GemStock.ClientChanged(GameScreen.None with { State = GameUiState.LoreIntro }, Hud(HudScreen.InGame));
        GemStock.ClientChanged(Hud(HudScreen.InGame), Hud(HudScreen.ShroudForge));
        Assert.Equal(2, applied.Count);
    }

    [Fact]
    public void Missing_snapshot_requests_resend_on_entering_play_or_opening_ShroudForge_even_when_unchanged()
    {
        Assert.Equal(16, GemStockHello.Id);
        var wh = new NetWriter();
        GemStockHello.Encode(new GemStockHello(true), wh);
        var rh = new NetReader(wh.WrittenSpan);
        Assert.True(GemStockHello.Decode(ref rh).Open);
        Assert.ThrowsAny<Exception>(() => { var rr = new NetReader(ReadOnlySpan<byte>.Empty); GemStockHello.Decode(ref rr); });

        var sent = new List<GemStockRows>();
        var player = new EntityId(5);
        GemStock.SupportedHook = () => true;
        GemStock.RowsHook = _ => (StationsNative.Ok, [new StationsNative.Stack { Item = Essence, Count = 10 }]);
        GemStock.SendHook = (_, m) => { sent.Add(m); return true; };

        var applied = new List<(bool On, int Rows)>();
        var hellos = new List<bool>();
        GemStock.ServerSideHook = () => true;
        GemStock.ApplyHook = (on, r) => { applied.Add((on, r.Length)); return StationsNative.Ok; };
        GemStock.HelloHook = open =>
        {
            hellos.Add(open);
            GemStock.EnqueueHello(player);
        };

        // Server sent initial snapshot while client was not caching it (e.g. lost during transition)
        _ = GemStock.Track(player);
        GemStock.Pump(100);
        Assert.Single(sent);
        // Without a hello, unchanged stock is deduplicated
        GemStock.Pump(131);
        Assert.Single(sent);

        // Client enters Play without a cached snapshot -> requests resend, server delivers even with unchanged stock
        GemStock.ClientChanged(GameScreen.None with { State = GameUiState.Load }, Hud(HudScreen.InGame));
        Assert.Equal([false], hellos);
        GemStock.Pump(132);
        Assert.Equal(2, sent.Count);
        Assert.True(GemStock.ClientReceive(sent[^1]));

        // Once cached, opening ShroudForge applies immediately without requesting another hello
        GemStock.ClientChanged(Hud(HudScreen.InGame), Hud(HudScreen.ShroudForge));
        Assert.Equal([false], hellos);
        Assert.Equal([(true, 1)], applied);
    }

    [Fact]
    public void Spamming_GemStockHello_coalesces_per_peer_without_starving_others_and_rate_limits_resends()
    {
        var sent = new List<(EntityId Player, GemStockRows Rows)>();
        var p1 = new EntityId(10);
        var p2 = new EntityId(11);
        GemStock.SupportedHook = () => true;
        GemStock.RowsHook = _ => (StationsNative.Ok, [new StationsNative.Stack { Item = Essence, Count = 10 }]);
        GemStock.SendHook = (p, m) => { sent.Add((p, m)); return true; };

        _ = GemStock.Track(p1);
        _ = GemStock.Track(p2);
        GemStock.Pump(100);
        Assert.Equal(2, sent.Count);
        sent.Clear();

        // Attacker spams 2000 hellos before p2 sends one: p1 must coalesce to 1 slot so p2 is never dropped
        for (var i = 0; i < 2000; i++) GemStock.EnqueueHello(p1);
        GemStock.EnqueueHello(p2);
        GemStock.Pump(105);
        Assert.Equal([p1, p2], sent.Select(x => x.Player).OrderBy(p => p.Value));
        sent.Clear();

        // Repeated hellos within RefreshSteps are rate-limited (no per-tick resend DoS)
        GemStock.EnqueueHello(p1);
        GemStock.Pump(106);
        GemStock.EnqueueHello(p1);
        GemStock.Pump(120);
        Assert.Empty(sent);

        // After RefreshSteps cooldown, hello triggers resend cleanly
        GemStock.EnqueueHello(p1);
        GemStock.Pump(135);
        Assert.Single(sent);
        Assert.Equal(p1, sent[0].Player);
        sent.Clear();

        // A true PlayerJoinedEvent (Joined) bypasses hello cooldown immediately
        GemStock.Joined(p1);
        GemStock.Pump(136);
        Assert.Single(sent);
        Assert.Equal(p1, sent[0].Player);
    }
}
