// SPDX-License-Identifier: MIT
// Mod attribute bonuses on items (lane modattr-equip, since 0.2.0-dev.32.37) on a fake kiln.combat.modattr table: a mod's
// bonuses queued from any thread and handed over on the tick, in order, under the mod's owner; reads on the server (the
// table, the items the applier set) and on a joined client (its copy of the server's table); the kiln:attributes item
// bonus message (its wire, its parts over the channel's limit, a client assembling one generation, a new one starting over).
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Kiln;
using Xunit;

namespace Kiln.Contract.Tests;

[Collection("modattr")]
public sealed unsafe class ModAttributeItemTests : FakeTableTest
{
    private static readonly List<string> Calls = [];
    private static readonly SortedDictionary<(uint Item, uint Attribute), double> Table = new();
    private static ulong _gen;
    private static int _setRc;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeSet(ulong owner, uint item, uint attribute, double value)
    {
        if (_setRc != 0) return _setRc;
        Calls.Add($"set {owner} 0x{item:x8} 0x{attribute:x8} {value}");
        if (value == 0) Table.Remove((item, attribute));
        else Table[(item, attribute)] = value;
        _gen++;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeClear(ulong owner)
    {
        Calls.Add($"clear {owner}");
        Table.Clear();
        _gen++;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint FakeBonuses(uint item, ModAttributeNative.ItemBonus* outp, uint cap, ulong* gen)
    {
        if (gen != null) *gen = _gen;
        uint n = 0;
        foreach (var ((i, a), v) in Table)
        {
            if (item != 0 && i != item) continue;
            if (outp != null && n < cap) outp[n] = new ModAttributeNative.ItemBonus { Item = i, Attribute = a, Value = v };
            n++;
        }
        return n;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeEquipped(uint entity, ModAttributeNative.Equipped* e)
    {
        if (entity != 1) return ModAttributeNative.ErrNotFound;
        e->Items[0] = 0x5307d001;   // the sword in hand
        e->Items[3] = 0xc4e57001;   // the chest armour
        e->Step = 42;
        return 0;
    }

    private bool _joined;

    public ModAttributeItemTests()
    {
        Calls.Clear();
        Table.Clear();
        _gen = 0;
        _setRc = 0;
        ModAttributeRegistry.ResetForTests();
        ModAttributeItems.ResetForTests();
        var t = Alloc<ModAttributeNative.Table>();
        t->Header = new ServiceHeader { Size = (uint)sizeof(ModAttributeNative.Table), Version = 1 };
        t->SetItemBonus = &FakeSet;
        t->ClearItemBonuses = &FakeClear;
        t->ItemBonuses = &FakeBonuses;
        t->GetEquipped = &FakeEquipped;
        var table = (nint)t;
        Swap(typeof(ModAttributeItems), nameof(ModAttributeItems.Table), (Func<nint>)(() => table));
        Swap(typeof(ModAttributeItems), nameof(ModAttributeItems.IsJoinedClient), (Func<bool>)(() => _joined));
    }

    public override void Dispose()
    {
        ModAttributeItems.ResetForTests();
        ModAttributeRegistry.ResetForTests();
        base.Dispose();
    }

    [Fact]
    public void A_mod_s_bonuses_reach_the_table_on_the_tick_in_order_under_its_owner()
    {
        ModAttributeItems.Set(77, 0x5307d001, 0xa0d0a001, 0.25);
        ModAttributeItems.Set(77, 0x5307d001, 0xa0d0a002, 3);
        ModAttributeItems.Clear(77);
        ModAttributeItems.Set(77, 0xc4e57001, 0xa0d0a001, 0.1);
        ModAttributeItems.Pump();   // the tick (when the test thread counts as it, each call pumped at once: the same order)
        Assert.Equal(new[] { "set 77 0x5307d001 0xa0d0a001 0.25", "set 77 0x5307d001 0xa0d0a002 3", "clear 77", "set 77 0xc4e57001 0xa0d0a001 0.1" }, Calls);
        Assert.Throws<ArgumentException>(() => ModAttributeItems.Set(0, 1, 2, 3));        // a mod's own owner
        Assert.Throws<ArgumentException>(() => ModAttributeItems.Set(77, 1, 2, double.NaN));
        Assert.Throws<ArgumentException>(() => ModAttributeItems.Set(77, 0, 2, 1));
    }

    [Fact]
    public void A_refused_bonus_is_logged_and_the_rest_still_go()
    {
        _setRc = ModAttributeNative.ErrBufferTooSmall;
        ModAttributeItems.Set(77, 0x5307d001, 0xa0d0a001, 0.25);
        ModAttributeItems.Pump();
        _setRc = 0;
        ModAttributeItems.Set(77, 0x5307d001, 0xa0d0a002, 1);
        ModAttributeItems.Pump();
        Assert.Equal(new[] { "set 77 0x5307d001 0xa0d0a002 1" }, Calls);
    }

    [Fact]
    public void The_server_reads_its_table_and_what_the_applier_set()
    {
        var echo = Attributes.Define("spell-echo", new() { Format = AttributeFormat.Percent });
        ModAttributeItems.Set(77, 0x5307d001, echo.Id.Value, 0.15);
        ModAttributeItems.Set(77, 0x5307d001, echo.IdOf(ModAttributeSlot.Base).Value, 2);
        ModAttributeItems.Pump();
        var bonuses = Attributes.ItemBonuses(new ItemId(0x5307d001));
        Assert.Equal(2, bonuses.Count);
        Assert.Contains(bonuses, b => b.Attribute == echo.Id && b.Value == 0.15 && b.Text == "+15% Spell Echo" && b.Slot == ModAttributeSlot.Value);
        Assert.Contains(bonuses, b => b.Attribute == echo.IdOf(ModAttributeSlot.Base) && b.Slot == ModAttributeSlot.Base);
        Assert.Empty(Attributes.ItemBonuses(new ItemId(0x12345678)));
        Assert.Empty(Attributes.ItemBonuses(default));
        var items = Attributes.BonusItems(new EntityId(1));
        Assert.Equal(11, items.Count);
        Assert.Equal(new ItemId(0x5307d001), items[0]);
        Assert.Equal(new ItemId(0xc4e57001), items[3]);
        Assert.Equal(default, items[1]);
        Assert.Empty(Attributes.BonusItems(new EntityId(2)));   // an entity the applier has not looked at
        // an id no loaded mod defines still reads, by its number
        var stray = new ModAttributeBonus(new AttributeId(0x0badf00d), 2);
        Assert.Null(stray.ModAttribute);
        Assert.Equal("+2 " + new AttributeId(0x0badf00d).DisplayName, stray.Text);
    }

    [Fact]
    public void A_joined_client_reads_its_server_s_table_never_its_own()
    {
        ModAttributeItems.Set(77, 0x5307d001, 0xa0d0a001, 0.9);   // the client's own mod: not what it shows
        ModAttributeItems.Pump();
        _joined = true;
        Assert.Empty(Attributes.ItemBonuses(new ItemId(0x5307d001)));
        Assert.Empty(Attributes.BonusItems(new EntityId(1)));
        // the server's table in two parts of one generation: the copy is replaced once both are there
        ModAttributeItems.ApplyRemote(5, 3, 0, new (uint, uint, float)[] { (0x5307d001, 0xa0d0a001, 0.25f), (0x5307d001, 0xa0d0a002, 3f) });
        Assert.Empty(Attributes.ItemBonuses(new ItemId(0x5307d001)));
        ModAttributeItems.ApplyRemote(5, 3, 2, new (uint, uint, float)[] { (0xc4e57001, 0xa0d0a001, 0.1f) });
        Assert.Equal(5ul, ModAttributeItems.RemoteGeneration);
        Assert.Equal(2, Attributes.ItemBonuses(new ItemId(0x5307d001)).Count);
        Assert.Equal(0.1, Attributes.ItemBonuses(new ItemId(0xc4e57001)).Single().Value, 6);
        // a new generation replaces it whole; one that never completes changes nothing; an empty one clears it
        ModAttributeItems.ApplyRemote(6, 2, 0, new (uint, uint, float)[] { (0x5307d001, 0xa0d0a001, 0.5f) });
        Assert.Equal(5ul, ModAttributeItems.RemoteGeneration);
        ModAttributeItems.ApplyRemote(7, 1, 0, new (uint, uint, float)[] { (0x77, 0xa0d0a001, 1f) });
        Assert.Equal(7ul, ModAttributeItems.RemoteGeneration);
        Assert.Empty(Attributes.ItemBonuses(new ItemId(0x5307d001)));
        Assert.Single(Attributes.ItemBonuses(new ItemId(0x77)));
        ModAttributeItems.ApplyRemote(8, 0, 0, ReadOnlySpan<(uint, uint, float)>.Empty);
        Assert.Empty(Attributes.ItemBonuses(new ItemId(0x77)));
        // a part that does not fit its total is dropped; leaving the server forgets the copy
        ModAttributeItems.ApplyRemote(9, 1, 1, new (uint, uint, float)[] { (0x77, 0xa0d0a001, 1f) });
        Assert.Empty(Attributes.ItemBonuses(new ItemId(0x77)));
        ModAttributeItems.ApplyRemote(10, 1, 0, new (uint, uint, float)[] { (0x77, 0xa0d0a001, 1f) });
        ModAttributeItems.ForgetRemote();
        Assert.Empty(Attributes.ItemBonuses(new ItemId(0x77)));
        Assert.Equal(0ul, ModAttributeItems.RemoteGeneration);
    }

    [Fact]
    public void The_item_bonus_message_round_trips_and_splits_by_the_channel_s_limit()
    {
        var bonuses = Enumerable.Range(1, 200).Select(i => ((uint)i, 0xa0d0a001u, i / 10f)).ToArray();
        var parts = ModAttributeRelay.ItemMessagesFor(bonuses, 9, 1024).ToList();
        Assert.True(parts.Count > 1);
        Assert.All(parts, p => Assert.Equal(200u, p.Total));
        Assert.All(parts, p => Assert.True(19 + 12 * p.Bonuses.Length <= 1024));
        Assert.Equal(200, parts.Sum(p => p.Bonuses.Length));
        _joined = true;
        foreach (var p in parts)
        {
            var w = new NetWriter();
            ModAttributeRelay.EncodeItems(w, p);
            var r = new NetReader(w.ToArray());
            var back = ModAttributeRelay.DecodeItems(ref r);
            Assert.Equal((p.Generation, p.Total, p.First), (back.Generation, back.Total, back.First));
            Assert.Equal(p.Bonuses, back.Bonuses);
            ModAttributeItems.ApplyRemote(back.Generation, back.Total, back.First, back.Bonuses);
        }
        Assert.Equal(9ul, ModAttributeItems.RemoteGeneration);
        Assert.Equal(20f, (float)Attributes.ItemBonuses(new ItemId(200)).Single().Value, 3);
        // a total over the limit, or a part past its total, is no message
        var bad = new NetWriter();
        ModAttributeRelay.EncodeItems(bad, new ModAttributeRelay.ItemBonusesMsg(1, 1, ModAttributeRelay.MaxItemBonuses + 1, 0, []));
        Assert.Throws<NetFormatException>(() =>
        {
            var r = new NetReader(bad.ToArray());
            ModAttributeRelay.DecodeItems(ref r);
        });
        var past = new NetWriter();
        ModAttributeRelay.EncodeItems(past, new ModAttributeRelay.ItemBonusesMsg(1, 1, 2, 2, [(1u, 2u, 3f)]));
        Assert.Throws<NetFormatException>(() =>
        {
            var r = new NetReader(past.ToArray());
            ModAttributeRelay.DecodeItems(ref r);
        });
    }
}
