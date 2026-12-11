// SPDX-License-Identifier: MIT
// Mod attribute bonuses on items (lane modattr-equip, since 0.2.0-dev.32.37) on a fake kiln.combat.modattr table: a mod's
// bonuses queued from any thread and handed over on the tick, in order, under the mod's owner; reads on the server (the
// table, the items the applier set) and on a joined client (its copy of the server's table, the names of the server's
// attributes); the kiln:attributes item bonus and item name messages (their wire, parts over the channel's limit in order, a
// client assembling one generation, a table sent again or a part out of order); a bonus reads as the decimal a mod wrote.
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
        ModAttributeItems.ApplyRemote(5, 3, 0, new (uint, uint, double)[] { (0x5307d001, 0xa0d0a001, 0.25), (0x5307d001, 0xa0d0a002, 3.0) });
        Assert.Empty(Attributes.ItemBonuses(new ItemId(0x5307d001)));
        ModAttributeItems.ApplyRemote(5, 3, 2, new (uint, uint, double)[] { (0xc4e57001, 0xa0d0a001, 0.1) });
        Assert.Equal(5ul, ModAttributeItems.RemoteGeneration);
        Assert.Equal(2, Attributes.ItemBonuses(new ItemId(0x5307d001)).Count);
        Assert.Equal(0.1, Attributes.ItemBonuses(new ItemId(0xc4e57001)).Single().Value, 6);
        // a new generation replaces it whole; one that never completes changes nothing; an empty one clears it
        ModAttributeItems.ApplyRemote(6, 2, 0, new (uint, uint, double)[] { (0x5307d001, 0xa0d0a001, 0.5) });
        Assert.Equal(5ul, ModAttributeItems.RemoteGeneration);
        ModAttributeItems.ApplyRemote(7, 1, 0, new (uint, uint, double)[] { (0x77, 0xa0d0a001, 1.0) });
        Assert.Equal(7ul, ModAttributeItems.RemoteGeneration);
        Assert.Empty(Attributes.ItemBonuses(new ItemId(0x5307d001)));
        Assert.Single(Attributes.ItemBonuses(new ItemId(0x77)));
        ModAttributeItems.ApplyRemote(8, 0, 0, ReadOnlySpan<(uint, uint, double)>.Empty);
        Assert.Empty(Attributes.ItemBonuses(new ItemId(0x77)));
        // a part that does not fit its total is dropped; leaving the server forgets the copy
        ModAttributeItems.ApplyRemote(9, 1, 1, new (uint, uint, double)[] { (0x77, 0xa0d0a001, 1.0) });
        Assert.Empty(Attributes.ItemBonuses(new ItemId(0x77)));
        ModAttributeItems.ApplyRemote(10, 1, 0, new (uint, uint, double)[] { (0x77, 0xa0d0a001, 1.0) });
        ModAttributeItems.ForgetRemote();
        Assert.Empty(Attributes.ItemBonuses(new ItemId(0x77)));
        Assert.Equal(0ul, ModAttributeItems.RemoteGeneration);
    }

    [Fact]
    public void The_item_bonus_message_round_trips_and_splits_by_the_channel_s_limit()
    {
        var bonuses = Enumerable.Range(1, 200).Select(i => ((uint)i, 0xa0d0a001u, i / 10.0)).ToArray();
        var parts = ModAttributeRelay.ItemMessagesFor(bonuses, 9, 1024).ToList();
        Assert.True(parts.Count > 1);
        Assert.All(parts, p => Assert.Equal(200u, p.Total));
        Assert.All(parts, p => Assert.True(19 + 16 * p.Bonuses.Length <= 1024));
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
        Assert.Equal(20.0, Attributes.ItemBonuses(new ItemId(200)).Single().Value);   // a double on the wire: the server's number
        Assert.Equal(0.3, Attributes.ItemBonuses(new ItemId(3)).Single().Value);
        // a total over the limit, or a part past its total, is no message
        var bad = new NetWriter();
        ModAttributeRelay.EncodeItems(bad, new ModAttributeRelay.ItemBonusesMsg(1, 1, ModAttributeRelay.MaxItemBonuses + 1, 0, []));
        Assert.Throws<NetFormatException>(() =>
        {
            var r = new NetReader(bad.ToArray());
            ModAttributeRelay.DecodeItems(ref r);
        });
        var past = new NetWriter();
        ModAttributeRelay.EncodeItems(past, new ModAttributeRelay.ItemBonusesMsg(1, 1, 2, 2, [(1u, 2u, 3.0)]));
        Assert.Throws<NetFormatException>(() =>
        {
            var r = new NetReader(past.ToArray());
            ModAttributeRelay.DecodeItems(ref r);
        });
    }

    // review of lane modattr-equip: the parts of a table count once each, in order: a table sent again (a new peer served while the
    // whole-table send reached it too) starts over, a part out of order drops the table being assembled, never a mix of two sends
    [Fact]
    public void A_table_sent_twice_or_out_of_order_never_mixes()
    {
        _joined = true;
        static (uint, uint, double)[] A(uint item) => [(item, 0xa0d0a001u, 1.0)];
        ModAttributeItems.ApplyRemote(3, 3, 0, A(1));
        ModAttributeItems.ApplyRemote(3, 3, 1, A(2));
        ModAttributeItems.ApplyRemote(3, 3, 0, A(1));   // the same table again from its start (before it was complete)
        ModAttributeItems.ApplyRemote(3, 3, 1, A(2));
        Assert.Equal(0ul, ModAttributeItems.RemoteGeneration);   // two parts of three: not complete (a count of parts said three)
        ModAttributeItems.ApplyRemote(3, 3, 2, A(4));
        Assert.Equal(3ul, ModAttributeItems.RemoteGeneration);
        Assert.Single(Attributes.ItemBonuses(new ItemId(4)));
        // a gap: part 2 without part 1 drops the table; the copy stays the last whole one
        ModAttributeItems.ApplyRemote(4, 3, 0, A(5));
        ModAttributeItems.ApplyRemote(4, 3, 2, A(6));
        ModAttributeItems.ApplyRemote(4, 3, 1, A(7));
        Assert.Equal(3ul, ModAttributeItems.RemoteGeneration);
        Assert.Empty(Attributes.ItemBonuses(new ItemId(5)));
        // a part of another generation in the middle drops the one being assembled too
        ModAttributeItems.ApplyRemote(5, 2, 0, A(8));
        ModAttributeItems.ApplyRemote(6, 2, 1, A(9));
        ModAttributeItems.ApplyRemote(5, 2, 1, A(9));
        Assert.Equal(3ul, ModAttributeItems.RemoteGeneration);
    }

    // a joined client names an attribute only its server defines (a server-side mod's) as the server does: the names come before the
    // table (message 3); an entry whose id is not its key's is skipped; leaving the server forgets them
    [Fact]
    public void A_joined_client_names_a_server_only_attribute_as_the_server_does()
    {
        var echo = Attributes.Define("server-echo", new() { DisplayName = "Server Echo", Format = AttributeFormat.Percent });
        var bonuses = new (uint, uint, double)[]
        {
            (0x5307d001, echo.Id.Value, 0.15), (0x5307d001, echo.IdOf(ModAttributeSlot.Multiplier).Value, 0.2), (0x5307d001, 0x0badf00d, 2),
        };
        var msg = Assert.Single(ModAttributeRelay.NameMessagesFor(bonuses, 4096).ToList());
        Assert.Equal(2, msg.Names.Length);                       // the two ids this side defines; 0x0badf00d is nobody's
        var w = new NetWriter();
        ModAttributeRelay.EncodeNames(w, msg);
        var r = new NetReader(w.ToArray());
        var back = ModAttributeRelay.DecodeNames(ref r);
        Assert.Equal(msg.Names, back.Names);
        // small messages: one name each, every name sent
        Assert.Equal(2, ModAttributeRelay.NameMessagesFor(bonuses, 40).Sum(m => m.Names.Length));
        // the client never defined it
        ModAttributeRegistry.ResetForTests();
        _joined = true;
        Assert.Null(Attributes.FindMod(echo.Id));
        ModAttributeItems.ApplyRemoteNames(back.Names.Select(n => (n.Id ^ 1, n.Slot, n.Format, n.Key, "Forged")).ToArray());
        Assert.Empty(ModAttributeItems.RemoteNames);             // ids that are not their keys': skipped
        ModAttributeItems.ApplyRemoteNames(back.Names);
        ModAttributeItems.ApplyRemote(11, 3, 0, bonuses);
        var got = Attributes.ItemBonuses(new ItemId(0x5307d001));
        Assert.Contains(got, b => b.Attribute == echo.Id && b.Text == "+15% Server Echo" && b.DisplayName == "Server Echo" && b.ModAttribute is null);
        Assert.Contains(got, b => b.Slot == ModAttributeSlot.Multiplier && b.Text == "+20% Server Echo (base)" && b.DisplayName == "Server Echo (Multiplier)");
        Assert.Contains(got, b => b.Attribute.Value == 0x0badf00d && b.Text == "+2 " + new AttributeId(0x0badf00d).DisplayName);
        Assert.Equal("Server Echo", echo.Id.DisplayName);       // AttributeId names it too
        ModAttributeItems.ForgetRemote();
        Assert.Empty(ModAttributeItems.RemoteNames);
        Assert.NotEqual("Server Echo", echo.Id.DisplayName);
    }

    // kiln.combat keeps bonuses in fixed point (2^-28): a bonus reads as the decimal of its step a mod wrote, never the step's binary value
    [Fact]
    public void A_bonus_reads_as_the_decimal_a_mod_wrote()
    {
        static double Step(double v) => Math.Round(v * 268435456.0) / 268435456.0;   // modattr_core.h q_of, then of_q
        Assert.Equal(0.10000000149011612, Step(0.1));
        foreach (var v in new[] { 0.1, 0.3, 0.15, 2.0, -0.05, 12.5, 0.333, 1e-3, 123456.789 })
            Assert.Equal(v, ModAttributeItems.Tidy(Step(v)));
        Assert.Equal(0.15, ModAttributeItems.Tidy(Step(0.1 + 0.05)));              // two owners' values: summed as written, one step
        Assert.Equal(0.150000002, ModAttributeItems.Tidy(Step(0.1) + Step(0.05)));  // a sum of two steps is its own step (0.15000000224), shown as it is
        Assert.Equal(Step(0.1), Step(ModAttributeItems.Tidy(Step(0.1))));            // the same step: what is applied does not change
        Assert.Equal(double.PositiveInfinity, ModAttributeItems.Tidy(double.PositiveInfinity));
        var echo = Attributes.Define("tidy-echo", new() { DisplayName = "Echo", Format = AttributeFormat.Percent });
        Assert.Equal("+10% Echo", new ModAttributeBonus(echo.Id, Step(0.1)).Text);
        Assert.Equal(0.1, new ModAttributeBonus(echo.Id, Step(0.1)).Value);
    }
}
