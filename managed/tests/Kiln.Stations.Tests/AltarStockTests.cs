// SPDX-License-Identifier: MIT
// GitHub #211: CraftSourceOptions.Altar on the real managed API against the kit's kiln.stations fake:
// the opt-in flag, its filtered counts, the Flame Altar / Flame upgrade snapshot a Kiln client gets
// (AltarStock: messages 14 and 15 on kiln:craftstock) and its screen-driven session and composition.
// The native server CraftRecipe -> RecipeApply -> InventoryPay payment and client preview/UI hooks
// are tested in native/services/items/tests/altar_sources_test.cpp.
using Kiln;
using Kiln.TestKit;
using Xunit;
namespace Kiln.StationsTests;

public sealed class AltarStockTests : IDisposable
{
    private const uint ShroudCore = 0x1001, Stone = 0x1002, Spark = 0x1003, BossHead = 0x1004;
    private long _now = 1_000;

    public AltarStockTests()
    {
        AltarStock.ResetForTests();
        AltarStock.Clock = () => _now;
    }

    public void Dispose() => AltarStock.ResetForTests();

    private static GameScreen Hud(HudScreen hud) =>
        GameScreen.None with { State = GameUiState.Play, Kind = hud == HudScreen.InGame ? ScreenKind.InGame : ScreenKind.Other, Hud = hud };

    private static Dictionary<uint, long> D(params (uint Item, long Count)[] rows) => rows.ToDictionary(r => r.Item, r => r.Count);

    [Fact]
    public void Altar_is_off_by_default_and_recorded_when_asked_for()
    {
        Assert.False(new CraftSourceOptions().Altar);
        using var h = new KilnHarness();
        var player = h.Players.Join("Flamebearer", rights: PlayerPermissions.AccessInventories);
        var visitor = h.Players.Join("Visitor");
        h.Step();
        var core = h.Items.AddItem("shroud_core", 100);
        var wood = h.Items.AddItem("wood", 100);
        var a = h.Entities.Create(); h.Items.AddContainer(a).Put(core, 3);
        var b = h.Entities.Create(); var inv = h.Items.AddContainer(b); inv.Put(core, 8); inv.Put(wood, 50);
        using var crafting = h.Run(() => Crafting.AddSource(player.Entity, a));
        using var altar = h.Run(() => Crafting.AddSource(player.Entity, b,
            new CraftSourceOptions { Altar = true, Filter = CraftSourceFilter.Allow, Items = [core] }));
        using var refused = h.Run(() => Crafting.AddSource(visitor.Entity, b, new CraftSourceOptions { Altar = true }));
        Assert.Equal([false, true, true], h.Crafting.Sources.Select(s => s.Altar));
        Assert.Equal([false, false, false], h.Crafting.Sources.Select(s => s.Locks || s.Fills || s.Building || s.Respec || s.Gems));
        // crafting counts every link; Altar only the opted-in one, through its filter
        Assert.Equal(11, h.Crafting.Stock(player.Entity)[core]);
        Assert.Equal(8, Assert.Single(h.Crafting.AltarStock(player.Entity)).Value);
        Assert.Empty(h.Crafting.AltarStock(visitor.Entity));  // no AccessInventories
        // the kit has no altar recipe catalog: source_stock's Altar rows are unavailable, as where crafting.altar_sources is off
        Assert.Equal(StationsNative.Unavailable, h.Run(() => CraftingCore.AltarStockRows(player.Entity)).Rc);
        Assert.False(h.Run(() => Capabilities.Is(Crafting.AltarSourcesCapability)));
        Assert.True(AltarStock.HasLinks(player.Entity));
        altar.Dispose();
        Assert.False(AltarStock.HasLinks(player.Entity));
        Assert.Empty(h.Crafting.AltarStock(player.Entity));
    }

    [Fact]
    public void Altar_compose_sums_bag_base_chests_and_altar_links_for_every_altar_input_only_when_links_contribute()
    {
        var links = new[]
        {
            new StationsNative.Stack { Item = ShroudCore, Count = 2 },
            new StationsNative.Stack { Item = Stone, Count = 0 },
            new StationsNative.Stack { Item = Spark, Count = 4 },
            new StationsNative.Stack { Item = BossHead, Count = 0 },
        };
        // Stone is in bag alone (link count 0), ShroudCore spans bag + chest + link, Spark is in link alone, BossHead is 0 everywhere.
        var composed = AltarStock.Compose(links, D((ShroudCore, 1), (Stone, 10)), D((ShroudCore, 2)));
        Assert.True(composed.Supported);
        Assert.Equal(
            [new CraftStockRow(ShroudCore, 5), new CraftStockRow(Stone, 10), new CraftStockRow(Spark, 4), new CraftStockRow(BossHead, 0)],
            composed.Rows);

        // When Altar links hold 0 of every altar/flame input, returns Off so client keeps native counts
        var emptyLinks = new[]
        {
            new StationsNative.Stack { Item = ShroudCore, Count = 0 },
            new StationsNative.Stack { Item = Stone, Count = 0 },
        };
        Assert.False(AltarStock.Compose(emptyLinks, D((ShroudCore, 5), (Stone, 10)), D()).Supported);
    }

    [Fact]
    public void The_altar_session_tracks_hellos_link_changes_keep_alives_and_expiry()
    {
        var sent = new List<(EntityId Player, AltarStockRows Message)>();
        var current = new AltarStockRows(true, [new(ShroudCore, 5), new(Stone, 10)]);
        AltarStock.BuildHook = _ => current;
        AltarStock.SendHook = (p, m) => { sent.Add((p, m)); return true; };

        var player = new EntityId(7);
        var link = AltarStock.Track(player);
        AltarStock.Enqueue(player, true);
        AltarStock.Pump(100);
        Assert.True(AltarStock.SessionOf(player).Open);
        Assert.Equal([new CraftStockRow(ShroudCore, 5), new CraftStockRow(Stone, 10)], Assert.Single(sent).Message.Rows);

        // Unchanged on next tick: nothing sent
        AltarStock.Pump(110);
        Assert.Single(sent);

        // Link changes mark open screen session due immediately
        current = new AltarStockRows(true, [new(ShroudCore, 8), new(Stone, 10)]);
        AltarStock.Untrack(player, link);
        AltarStock.Pump(111);
        Assert.Equal(2, sent.Count);
        Assert.Equal(8u, sent[^1].Message.Rows[0].Count);

        // Keep-alive keeps session alive past 15 s
        _now += 10_000;
        AltarStock.Enqueue(player, true);
        AltarStock.Pump(120);
        Assert.True(AltarStock.SessionOf(player).Open);

        // Past 15 s without hello: session expires
        _now += 16_000;
        AltarStock.Pump(121);
        Assert.False(AltarStock.SessionOf(player).Open);

        // Close hello ends session immediately
        AltarStock.Enqueue(player, true);
        AltarStock.Pump(122);
        Assert.True(AltarStock.SessionOf(player).Open);
        AltarStock.Enqueue(player, false);
        AltarStock.Pump(123);
        Assert.False(AltarStock.SessionOf(player).Open);
    }

    [Fact]
    public void The_wire_messages_round_trip_and_the_client_opens_on_FlameAltar_AltarUpgrade_and_FlameUpgrade()
    {
        Assert.Equal(14, AltarStockHello.Id);
        Assert.Equal(15, AltarStockRows.Id);

        var wh = new NetWriter();
        AltarStockHello.Encode(new AltarStockHello(true), wh);
        var rh = new NetReader(wh.WrittenSpan);
        Assert.True(AltarStockHello.Decode(ref rh).Open);

        var w = new NetWriter();
        AltarStockRows.Encode(new AltarStockRows(true, [new(ShroudCore, 5), new(Spark, 4)]), w);
        var r = new NetReader(w.WrittenSpan);
        var back = AltarStockRows.Decode(ref r);
        Assert.True(back.Supported);
        Assert.Equal([new CraftStockRow(ShroudCore, 5), new CraftStockRow(Spark, 4)], back.Rows);

        // Duplicate item, oversized list, item 0, and truncated buffers rejected
        var bad = new NetWriter();
        bad.Bool(true).UInt16(2).UInt32(ShroudCore).UInt32(1).UInt32(ShroudCore).UInt32(2);
        Assert.Throws<InvalidDataException>(() => { var rr = new NetReader(bad.WrittenSpan); AltarStockRows.Decode(ref rr); });
        var many = new NetWriter();
        many.Bool(true).UInt16((ushort)(AltarStock.MaxRows + 1));
        Assert.Throws<InvalidDataException>(() => { var rr = new NetReader(many.WrittenSpan); AltarStockRows.Decode(ref rr); });
        var zeroItem = new NetWriter();
        zeroItem.Bool(true).UInt16(1).UInt32(0).UInt32(3);
        Assert.Throws<InvalidDataException>(() => { var rr = new NetReader(zeroItem.WrittenSpan); AltarStockRows.Decode(ref rr); });
        Assert.ThrowsAny<Exception>(() => { var rr = new NetReader(ReadOnlySpan<byte>.Empty); AltarStockRows.Decode(ref rr); });
        Assert.ThrowsAny<Exception>(() => { var rr = new NetReader(ReadOnlySpan<byte>.Empty); AltarStockHello.Decode(ref rr); });
        var trunc = new NetWriter();
        trunc.Bool(true).UInt16(1).UInt32(ShroudCore);
        Assert.ThrowsAny<Exception>(() => { var rr = new NetReader(trunc.WrittenSpan); AltarStockRows.Decode(ref rr); });

        var hellos = new List<bool>();
        var applied = new List<(bool On, int Rows)>();
        AltarStock.HelloHook = hellos.Add;
        AltarStock.ApplyHook = (on, rows) => { applied.Add((on, rows.Length)); return StationsNative.Ok; };
        AltarStock.ServerSideHook = () => true;
        AltarStock.ClientSupportedHook = () => true;

        // Late snapshot before open is ignored
        Assert.False(AltarStock.ClientApply(back));
        Assert.Empty(applied);

        // Opening FlameAltar sends Hello(true); transitioning directly to AltarUpgrade or FlameUpgrade stays open without churn
        AltarStock.ClientChanged(Hud(HudScreen.InGame), Hud(HudScreen.FlameAltar));
        AltarStock.ClientChanged(Hud(HudScreen.FlameAltar), Hud(HudScreen.AltarUpgrade));
        AltarStock.ClientChanged(Hud(HudScreen.AltarUpgrade), Hud(HudScreen.FlameUpgrade));
        Assert.Equal([true], hellos);

        // Server rows apply while open
        Assert.True(AltarStock.ClientApply(back));
        Assert.Equal([(true, 2)], applied);

        // Leaving altar screens sends Hello(false) and clears native snapshot
        AltarStock.ClientChanged(Hud(HudScreen.FlameUpgrade), Hud(HudScreen.InGame));
        Assert.Equal([true, false], hellos);
        Assert.Equal([(true, 2), (false, 0)], applied);

        // Opening on a vanilla server does nothing
        AltarStock.ServerSideHook = () => false;
        AltarStock.ClientChanged(Hud(HudScreen.InGame), Hud(HudScreen.AltarUpgrade));
        Assert.Equal([true, false], hellos);
    }

    [Fact]
    public void Client_close_and_concurrent_apply_cannot_leave_native_altar_enabled()
    {
        using var entered = new ManualResetEventSlim();
        using var release = new ManualResetEventSlim();
        var applied = new List<(bool On, int Rows)>();
        var nativeOn = false;
        AltarStock.HelloHook = _ => { };
        AltarStock.ServerSideHook = () => true;
        AltarStock.ClientSupportedHook = () => true;
        AltarStock.ApplyHook = (on, rows) =>
        {
            if (on && !entered.IsSet)
            {
                entered.Set();
                release.Wait(TimeSpan.FromSeconds(5));
            }
            Volatile.Write(ref nativeOn, on);
            applied.Add((on, rows.Length));
            return StationsNative.Ok;
        };

        AltarStock.ClientChanged(Hud(HudScreen.InGame), Hud(HudScreen.AltarUpgrade));
        var back = new AltarStockRows(true, [new(ShroudCore, 5), new(Spark, 4)]);
        var apply = Task.Run(() => AltarStock.ClientApply(back));
        Assert.True(entered.Wait(TimeSpan.FromSeconds(5)));
        var close = Task.Run(() => AltarStock.ClientChanged(Hud(HudScreen.AltarUpgrade), Hud(HudScreen.InGame)));
        Thread.Sleep(50);
        release.Set();
        Task.WaitAll(apply, close);
        Assert.False(Volatile.Read(ref nativeOn));
        Assert.Equal([(true, 2), (false, 0)], applied);
    }

    [Fact]
    public void Pump_does_not_clobber_due_flag_when_links_change_during_deliver()
    {
        var sent = new List<AltarStockRows>();
        var current = new AltarStockRows(true, [new(ShroudCore, 5), new(Stone, 10)]);
        var player = new EntityId(7);
        object? link = null;
        AltarStock.BuildHook = _ => current;
        AltarStock.SendHook = (p, m) =>
        {
            sent.Add(m);
            if (sent.Count == 1)
            {
                current = new AltarStockRows(true, [new(ShroudCore, 8), new(Stone, 10)]);
                AltarStock.Untrack(p, link);
            }
            return true;
        };

        link = AltarStock.Track(player);
        AltarStock.Enqueue(player, true);
        AltarStock.Pump(100);
        Assert.Single(sent);
        // Before RefreshSteps (30) elapses, Untrack's Due=true must drive immediate resend on step 101
        AltarStock.Pump(101);
        Assert.Equal(2, sent.Count);
        Assert.Equal(8u, sent[1].Rows[0].Count);
    }

    [Fact]
    public void The_altar_flags_and_table_checkpoint_reach_kiln_stations()
    {
        Assert.Equal((32u, 64u, 1024), (StationsNative.SourceAltar, StationsNative.StockAltar, StationsNative.MaxAltarStock));
        Assert.False(CraftingCore.HasAltarMembers((uint)StationsNative.TableGems));
        Assert.True(CraftingCore.HasAltarMembers((uint)StationsNative.TableAltar));
        Assert.Equal(StationsNative.TableGems + sizeof(long), StationsNative.TableAltar);
        Assert.Equal("crafting.altar_sources", Crafting.AltarSourcesCapability);
    }
}
