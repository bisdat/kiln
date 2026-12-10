// SPDX-License-Identifier: MIT
// Kiln's item ids (kiln#247; ItemUid.cs, InstanceStore.Uid.cs): a random id per item, drawn on the server the first time a
// mod asks, kept as a value of Kiln's own owner kiln:uid on the item's instance record, so it rides the same bundles and is
// matched, set aside and dropped by InstanceData's rules. Over the real store, its generations on disk and the fake game.
using System.Text.Json;
using System.Text.Json.Nodes;
using Xunit;
using static Kiln.InstanceHarness;

namespace Kiln;

[Collection("instance data")]
public sealed partial class ItemUidTests : IDisposable
{
    private readonly InstanceHarness _h = new("item-uids");
    private readonly List<KilnEvent> _uids = [];
    private readonly List<IDisposable> _subscriptions = [];
    private static readonly InstanceFields Sword = Rec.Of(Rec.Sword);
    private static readonly string UidScope = "instances/" + InstanceStore.UidOwner;

    public ItemUidTests()
    {
        _subscriptions.Add(Events.On<ItemUidRestoredEvent>(_uids.Add));
        _subscriptions.Add(Events.On<ItemUidParkedEvent>(_uids.Add));
        _subscriptions.Add(Events.On<ItemUidLostEvent>(_uids.Add));
    }

    public void Dispose()
    {
        InstanceData.JoinedClientOverride = null;
        foreach (var s in _subscriptions) s.Dispose();
        Commands.Unregister(InstanceCommand.Name);
        InstanceCommand.ResetForTests();
        _h.Dispose();
    }

    private static ItemUid Uid(ItemInstanceRef item) => item.GetUid();

    private static ItemUid? TryUid(ItemInstanceRef item) => item.TryGetUid(out var uid) ? uid : null;

    private static ItemInstanceRef? Find(ItemUid uid) => InstanceData.FindUid(uid);

    private List<T> Of<T>() where T : KilnEvent => _uids.OfType<T>().ToList();

    private static JsonArray Records(JsonObject bundle) => bundle["holders"]![0]!["records"]!.AsArray();

    [Fact]
    public void An_id_is_drawn_once_and_comes_back_on_the_same_item_after_a_save_and_a_restart()
    {
        var w = _h.World;
        var chest = w.Chest(ChestTemplate, A);
        var sword = w.Give(chest, 3, Sword);
        var ring = w.Give(chest, 4, Rec.Of(Rec.Ring));
        Assert.Null(TryUid(sword));                     // never asked: none, and asking does not draw one
        var id = Uid(sword);
        Assert.False(id.IsNone);
        Assert.Equal(4, id.Value.Version);              // a random (version 4) GUID
        Assert.Equal(id, Uid(sword));                   // asked again: the same
        Assert.Equal(id, TryUid(sword));
        Assert.Null(TryUid(ring));                      // nothing drawn for another item
        Assert.Equal(sword, Find(id));
        _h.Save(1);
        // Kiln's owner, beside (never inside) the mods' item data
        var rec = Assert.Single(Records(_h.Bundle(1, UidScope)!))!;
        Assert.Equal(3, rec["slot"]!.GetValue<int>());
        Assert.Equal(id.ToString(), rec["keys"]!["id"]!["id"]!.GetValue<string>());
        Assert.DoesNotContain("instances/sword-mod", _h.Scopes(1));

        Assert.Equal(DataMatch.Exact, _h.Restart(1, FakeInstanceWorld.Load(w.SaveGame())));
        w = _h.World;
        var holder = w.HolderAt(ChestTemplate, A);
        var back = w.At(holder, 3);
        Assert.Equal(back, Find(id));                   // found by its id before anything asked the item
        var restored = Assert.Single(Of<ItemUidRestoredEvent>());
        Assert.Equal((id, back, InstanceMatch.Exact), (restored.Uid, restored.Item, restored.Match));
        Assert.Equal(id, TryUid(back));
        Assert.Equal(id, Uid(back));                    // nothing new is drawn for it
        Assert.Null(TryUid(w.At(holder, 4)));
        Assert.Empty(Of<ItemUidLostEvent>());
    }

    [Fact]
    public void The_id_follows_moves_between_a_chest_and_a_player_across_restarts_and_a_rejoin()
    {
        var w = _h.World;
        var chest = w.Chest(ChestTemplate, A);
        var p = w.Join(Hero);
        _h.Tick();
        var sword = w.Give(chest, 3, Sword);
        var id = Uid(sword);
        w.Move(sword, p, 14);                           // a move Kiln sees
        Assert.Equal(sword, Find(id));
        _h.Save(1);
        Assert.NotNull(_h.Bundle(1, $"character-instances/{Hero.Text}/{InstanceStore.UidOwner}"));
        Assert.Null(_h.Bundle(1, UidScope));            // one record: nothing is copied

        _h.Restart(1, FakeInstanceWorld.Load(w.SaveGame()));
        Assert.Null(Find(id));                          // the player is not in game: the id waits with the character
        p = _h.World.Join(Hero);
        _h.Tick();
        var back = _h.World.At(p, 14);
        Assert.Equal(back, Find(id));
        Assert.Equal(id, TryUid(back));

        _h.Save(2);
        _h.World.Leave(p);                              // leaves from the menu: the id waits with the character
        _h.Tick();
        var parked = Assert.Single(Of<ItemUidParkedEvent>());
        Assert.Equal((id, InstanceParkReason.PlayerLeft, Hero, 14), (parked.Uid, parked.Reason, parked.Character, parked.FlatSlot));
        Assert.Null(Find(id));
        p = _h.World.Join(Hero);
        _h.Tick();
        back = _h.World.At(p, 14);
        Assert.Equal(back, Find(id));

        _h.World.Move(back, _h.World.HolderAt(ChestTemplate, A), 0);  // and back into the chest
        _h.Save(3);
        _h.Restart(3, FakeInstanceWorld.Load(_h.World.SaveGame()));
        var inChest = _h.World.At(_h.World.HolderAt(ChestTemplate, A), 0);
        Assert.Equal(inChest, Find(id));
        Assert.Equal(id, TryUid(inChest));
        Assert.Empty(Of<ItemUidLostEvent>());
    }

    [Fact]
    public void Two_identical_items_keep_their_own_ids_through_a_swap_a_save_and_a_restart()
    {
        var w = _h.World;
        var chest = w.Chest(ChestTemplate, A);
        var s1 = w.Give(chest, 3, Sword);
        var s2 = w.Give(chest, 5, Sword);
        var u1 = Uid(s1);
        var u2 = Uid(s2);
        Assert.NotEqual(u1, u2);
        w.Swap(s1, s2);
        _h.Save(1);
        _h.Restart(1, FakeInstanceWorld.Load(w.SaveGame()));
        var holder = _h.World.HolderAt(ChestTemplate, A);
        Assert.Equal(u2, TryUid(_h.World.At(holder, 3)));
        Assert.Equal(u1, TryUid(_h.World.At(holder, 5)));
        Assert.Equal(_h.World.At(holder, 5), Find(u1));
        Assert.Equal(_h.World.At(holder, 3), Find(u2));
    }

    [Fact]
    public void A_copy_or_a_replacement_has_no_id_until_asked_and_then_another_one()
    {
        var w = _h.World;
        var chest = w.Chest(ChestTemplate, A);
        var sword = w.Give(chest, 3, Sword);
        var id = Uid(sword);
        var copy = w.Give(chest, 4, Sword);             // an identical item made beside it (crafted, duplicated)
        Assert.Null(TryUid(copy));
        w.Destroy(sword);                               // Items.Replace: the old item is taken, a new one made in its slot
        var replacement = w.Give(chest, 3, Sword);
        var lost = Assert.Single(Of<ItemUidLostEvent>());
        Assert.Equal((id, InstanceLossReason.Destroyed, sword, Rec.Sword), (lost.Uid, lost.Reason, lost.LastRef, lost.Item));
        Assert.Null(TryUid(replacement));
        Assert.Null(Find(id));
        _h.Save(1);
        Assert.Null(_h.Bundle(1, UidScope));            // no item carries an id now
        _h.Restart(1, FakeInstanceWorld.Load(w.SaveGame()));
        var holder = _h.World.HolderAt(ChestTemplate, A);
        Assert.Null(TryUid(_h.World.At(holder, 3)));
        Assert.Null(TryUid(_h.World.At(holder, 4)));
        var fresh = Uid(_h.World.At(holder, 3));
        Assert.NotEqual(id, fresh);
        Assert.Null(Find(id));
    }

    /// <summary>Two identical swords with ids and kill counts, moved where Kiln did not see it: both records set aside;
    /// the swords now sit in slots 4 and 6 with nothing on them.</summary>
    private (ItemInstanceRef At4, ItemInstanceRef At6, ItemUid Two, ItemUid Three) SetAside(bool tag = true)
    {
        var w = _h.World;
        var chest = w.Chest(ChestTemplate, A);
        var a = w.Give(chest, 4, Sword);
        var b = w.Give(chest, 5, Sword);
        if (tag)
        {
            _h.Tag(a, 2);
            _h.Tag(b, 3);
        }
        var two = Uid(a);
        var three = Uid(b);
        _h.Save(1);
        var snap = w.SaveGame();
        _h.Restart(2, FakeInstanceWorld.Load(new FakeInstanceWorld.Snapshot([(snap.World[0].Holder, [(4, Sword), (6, Sword)])], [])));
        var holder = _h.World.HolderAt(ChestTemplate, A);
        return (_h.World.At(holder, 4), _h.World.At(holder, 6), two, three);
    }

    [Fact]
    public void An_ambiguous_load_sets_the_ids_aside_and_never_puts_them_on_another_item()
    {
        var (at4, at6, two, three) = SetAside();
        Assert.Null(TryUid(at4));
        Assert.Null(TryUid(at6));
        Assert.Null(Find(two));
        Assert.Null(Find(three));
        var lost = Of<ItemUidLostEvent>();
        Assert.Equal(new HashSet<ItemUid> { two, three }, lost.Select(e => e.Uid).ToHashSet());
        Assert.All(lost, e => Assert.Equal(InstanceLossReason.Ambiguous, e.Reason));
        Assert.Empty(Of<ItemUidRestoredEvent>());
        var drawn = Uid(at4);                           // asked now: a new id, never one set aside
        Assert.NotEqual(two, drawn);
        Assert.NotEqual(three, drawn);
        _h.Save(3);
        _h.Restart(3, FakeInstanceWorld.Load(_h.World.SaveGame()));
        var holder = _h.World.HolderAt(ChestTemplate, A);
        Assert.Equal(drawn, TryUid(_h.World.At(holder, 4)));
        Assert.Null(TryUid(_h.World.At(holder, 6)));    // still set aside, also on the next load
        Assert.Null(Find(two));
        Assert.Null(Find(three));
    }

    [Fact]
    public void The_id_survives_a_claim_and_the_next_restart()
    {
        var (at4, at6, _, three) = SetAside();
        _uids.Clear();
        var parked = _h.Parked().Single(p => p.Value!.Count == 3);
        var r = TestMods.As(_h.Mod, () => InstanceData.Claim(parked, at6));
        Assert.True(r.Ok, r.ToString());
        Assert.Equal(["kills"], r.Keys);                // the mod's result names its own keys only
        Assert.Equal(three, TryUid(at6));
        Assert.Equal(at6, Find(three));
        var restored = Assert.Single(Of<ItemUidRestoredEvent>());
        Assert.Equal((three, at6, InstanceMatch.Claimed), (restored.Uid, restored.Item, restored.Match));
        Assert.Null(TryUid(at4));
        _h.Save(3);
        _h.Restart(3, FakeInstanceWorld.Load(_h.World.SaveGame()));
        var holder = _h.World.HolderAt(ChestTemplate, A);
        Assert.Equal(three, TryUid(_h.World.At(holder, 6)));
        Assert.Equal(3, _h.Count(_h.World.At(holder, 6)));
    }

    [Fact]
    public void A_claim_onto_an_item_with_an_id_of_its_own_moves_the_values_and_leaves_the_records_id_parked()
    {
        var (_, at6, _, three) = SetAside();
        var own = Uid(at6);
        var parked = _h.Parked().Single(p => p.Value!.Count == 3);
        _uids.Clear();
        Assert.True(TestMods.As(_h.Mod, () => InstanceData.Claim(parked, at6)).Ok);
        Assert.Equal(3, _h.Count(at6));
        Assert.Equal(own, TryUid(at6));                 // never two ids on one item
        Assert.Null(Find(three));                       // the record keeps it, set aside
        Assert.Empty(Of<ItemUidRestoredEvent>());
        var listing = Store.Instances.Listing();
        Assert.Contains(listing, l => l.Contains("set aside") && l.Contains($"id={three}"));
    }

    [Fact]
    public void The_admin_claims_a_record_that_holds_only_an_id_and_cannot_put_it_on_an_item_that_has_one()
    {
        _ = typeof(Commands).Assembly;
        Commands.Unregister(InstanceCommand.Name);
        InstanceCommand.ResetForTests();
        Assert.True(InstanceCommand.TryRegister(final: true));
        var (at4, at6, two, three) = SetAside(tag: false);
        var holder = _h.World.HolderAt(ChestTemplate, A);
        var records = Store.Instances.Holders.SelectMany(h => h.Records).ToDictionary(r => InstanceStore.UidIn(r.Values)!.Value, r => r.Id);
        Assert.Contains(Commands.Execute(CommandSource.Console, "/instances").Output, l => l.Contains($"id={two}"));
        Uid(at4);
        var refused = Commands.Execute(CommandSource.Console, $"/instances claim {records[two.Value]} {holder.Value} 4");
        Assert.Contains("an item id of its own already", string.Join(" ", refused.Output.Append(refused.Error ?? "")));
        Assert.Null(Find(two));
        var claim = Commands.Execute(CommandSource.Console, $"/instances claim {records[three.Value]} {holder.Value} 6");
        Assert.True(claim.Ok, claim.Text);
        Assert.Contains("claimed record", claim.Output[0]);
        Assert.Equal(three, TryUid(at6));
        Assert.Equal(at6, Find(three));
        var discard = Commands.Execute(CommandSource.Console, $"/instances discard {records[two.Value]}");
        Assert.True(discard.Ok, discard.Text);
        Assert.Contains(Of<ItemUidLostEvent>(), e => e.Uid == two && e.Reason == InstanceLossReason.Discarded);
    }

    [Fact]
    public void A_damaged_save_with_one_id_on_two_records_keeps_it_on_one_item_and_sets_the_other_aside()
    {
        var w = _h.World;
        var a = w.Chest(ChestTemplate, A);
        var b = w.Chest(ChestTemplate, B);
        var s1 = w.Give(a, 3, Sword);
        var s2 = w.Give(b, 3, Sword);
        _h.Tag(s1, 1);
        _h.Tag(s2, 2);
        var u1 = Uid(s1);
        Uid(s2);
        _h.Save(1);
        _h.Restart(1, FakeInstanceWorld.Load(w.SaveGame()), tick: false);
        // the generation as an edited or damaged save would bring it: chest B's record carries chest A's id
        foreach (var r in Store.Instances.Holders.SelectMany(h => h.Records))
            r.Values.ByMod[InstanceStore.UidOwner][InstanceStore.UidKeyName].Json = InstanceStore.UidJson(u1.Value);
        _h.Tick();
        var x = _h.World.At(_h.World.HolderAt(ChestTemplate, A), 3);
        var y = _h.World.At(_h.World.HolderAt(ChestTemplate, B), 3);
        var carriers = new[] { x, y }.Where(i => TryUid(i) == u1).ToList();
        var carrier = Assert.Single(carriers);           // never on two items
        Assert.Equal(carrier, Find(u1));
        var other = carrier == x ? y : x;
        Assert.Null(TryUid(other));
        Assert.Equal(1, _h.Count(x));                   // the records' other values are on their items
        Assert.Equal(2, _h.Count(y));
        var lost = Assert.Single(Of<ItemUidLostEvent>());
        Assert.Equal((u1, InstanceLossReason.Ambiguous), (lost.Uid, lost.Reason));
        Assert.Contains("on another item already", lost.Detail);
        Assert.Single(Of<ItemUidRestoredEvent>());
        _h.Save(2);
        _h.Restart(2, FakeInstanceWorld.Load(_h.World.SaveGame()));
        x = _h.World.At(_h.World.HolderAt(ChestTemplate, A), 3);
        y = _h.World.At(_h.World.HolderAt(ChestTemplate, B), 3);
        Assert.Single(new[] { x, y }, i => TryUid(i) == u1);
        Assert.Single(new[] { x, y }, i => TryUid(i) is null);
    }

    [Fact]
    public void A_set_aside_copy_of_an_id_is_not_claimed_while_its_own_record_waits_for_its_item()
    {
        // a damaged save gives two records one id: one item keeps it, the other copy is set aside (as above)
        var w = _h.World;
        w.Chest(ChestTemplate, A);
        w.Chest(ChestTemplate, B);
        var u1 = Uid(w.Give(w.HolderAt(ChestTemplate, A), 3, Sword));
        Uid(w.Give(w.HolderAt(ChestTemplate, B), 3, Sword));
        _h.Save(1);
        _h.Restart(1, FakeInstanceWorld.Load(w.SaveGame()), tick: false);
        foreach (var r in Store.Instances.Holders.SelectMany(h => h.Records))
            r.Values.ByMod[InstanceStore.UidOwner][InstanceStore.UidKeyName].Json = InstanceStore.UidJson(u1.Value);
        _h.Tick();
        w = _h.World;
        var carrier = Find(u1)!.Value;
        var carrierChest = w.HolderAt(ChestTemplate, w.At(w.HolderAt(ChestTemplate, A), 3) == carrier ? A : B);
        var otherChest = w.HolderAt(ChestTemplate, carrierChest == w.HolderAt(ChestTemplate, A) ? B : A);
        var aside = Store.Instances.Holders.SelectMany(h => h.Records.Select(r => (h, r))).Single(x => x.r.Aside);
        // the item that carries the id leaves the game with its chest: its record waits for it, the id with it
        var area = w.Unload(carrierChest);
        Assert.Null(Find(u1));
        var target = w.At(otherChest, 3);
        var refused = Store.Instances.ClaimRecord(aside.h, aside.r, null, target, null, "test");
        Assert.False(refused.Ok);
        Assert.Contains("waits for its own item", refused.Reason);
        Assert.Null(TryUid(target));
        // the chest comes back: the id is on its own item again, never on the claimed one
        var again = w.Reload(area);
        _h.Tick();
        Assert.Equal(w.At(again, 3), Find(u1));
        Assert.Equal(u1, TryUid(w.At(again, 3)));
    }

    [Fact]
    public void The_index_keeps_no_destroyed_item_and_none_of_its_values()
    {
        var w = _h.World;
        var chest = w.Chest(ChestTemplate, A);
        var (sword, value) = SwordWithIdAndKills(chest);
        w.Destroy(sword);
        Assert.Contains(Of<ItemUidLostEvent>(), e => e.Reason == InstanceLossReason.Destroyed);
        GC.Collect();
        GC.WaitForPendingFinalizers();
        GC.Collect();
        Assert.False(value.IsAlive, "a destroyed item's values (a mod's live objects) are still held by the id index");
    }

    [System.Runtime.CompilerServices.MethodImpl(System.Runtime.CompilerServices.MethodImplOptions.NoInlining)]
    private (ItemInstanceRef Sword, WeakReference Value) SwordWithIdAndKills(EntityId chest)
    {
        var sword = _h.World.Give(chest, 3, Sword);
        Uid(sword);
        var kills = _h.Get(sword);                      // the mod's live object, held by the item's values
        kills.Count = 7;
        return (sword, new WeakReference(kills));
    }

    [Fact]
    public void Asking_an_id_registers_the_admin_command_also_for_a_mod_that_declares_no_key()
    {
        _ = typeof(Commands).Assembly;                  // Kiln.Chat is loaded, as the first service tick does in a game
        Commands.Unregister(InstanceCommand.Name);
        InstanceCommand.ResetForTests();
        Assert.Null(Commands.Find("instances"));
        Uid(_h.World.Give(_h.World.Chest(ChestTemplate, A), 1, Sword));
        Assert.NotNull(Commands.Find("instances"));     // /instances lists, claims and discards the ids' records
    }

    [Fact]
    public void Kilns_owner_is_never_named_to_the_mods_handlers_or_in_their_lists()
    {
        var w = _h.World;
        var chest = w.Chest(ChestTemplate, A);
        var p = w.Join(Hero);
        _h.Tick();
        var tagged = w.Give(chest, 1, Sword);
        _h.Tag(tagged, 5);
        Uid(tagged);
        var plain = w.Give(chest, 2, Rec.Of(Rec.Ring));
        Uid(plain);
        var carried = w.Give(p, 10, Rec.Of(Rec.Bow));
        Uid(carried);
        _h.Save(1);
        Assert.DoesNotContain(InstanceStore.UidOwner, _h.Bundle(1, "instances/sword-mod")!.ToJsonString());
        w.Leave(p);                                     // parked with the character
        w.Destroy(plain);                               // lost
        _h.Tick();
        _h.Restart(1, FakeInstanceWorld.Load(w.SaveGame()));
        _h.World.Join(Hero);
        _h.Tick();
        Assert.NotEmpty(Of<ItemUidRestoredEvent>());
        Assert.NotEmpty(Of<ItemUidParkedEvent>());
        Assert.NotEmpty(Of<ItemUidLostEvent>());
        Assert.NotEmpty(_h.Events);                     // the mod's own data was told about
        Assert.DoesNotContain(_h.Events, e => e is InstanceDataRestoredEvent { Mod: InstanceStore.UidOwner } or
            InstanceDataParkedEvent { Mod: InstanceStore.UidOwner } or InstanceDataLostEvent { Mod: InstanceStore.UidOwner });
        Assert.True(Store.Instances.WaitingCount > 0);   // the ring's id waits for its item (not in the chest any more)
        Assert.Empty(_h.Parked());                        // and the mod's list of its own records does not show it
        Assert.Single(TestMods.As(_h.Mod, () => InstanceData.All(_h.Kills)));  // only the tagged sword: the ids are not its key
        Assert.False(Store.Instances.HasSyncedKeys);      // an id travels to no player's game
    }

    [Fact]
    public void An_id_waits_while_its_chests_area_is_unloaded_and_comes_back_with_it()
    {
        var w = _h.World;
        var chest = w.Chest(ChestTemplate, A);
        var sword = w.Give(chest, 3, Sword);
        var id = Uid(sword);
        _h.Save(1);
        var area = w.Unload(chest);
        var parked = Assert.Single(Of<ItemUidParkedEvent>());
        Assert.Equal((id, InstanceParkReason.HolderAway), (parked.Uid, parked.Reason));
        Assert.Null(Find(id));
        var again = w.Reload(area);
        _h.Tick();
        var back = w.At(again, 3);
        Assert.Equal(back, Find(id));
        Assert.Equal(id, TryUid(back));
    }

    [Fact]
    public void Builds_undo_carries_the_id_to_the_recreated_item_unless_another_item_has_it_now()
    {
        var w = _h.World;
        var chest = w.Chest(ChestTemplate, A);
        var sword = w.Give(chest, 1, Sword);
        var id = Uid(sword);
        var data = Store.Instances.CaptureJournal(sword)!;
        w.Unload(chest);                                // Build removes the chest with its items
        var rebuilt = w.Chest(ChestTemplate, A);
        var x = w.Give(rebuilt, 1, Sword);
        Assert.Null(Store.Instances.RestoreJournal(data, x));
        Assert.Equal(x, Find(id));
        Assert.Equal(id, TryUid(x));
        Assert.Contains(Of<ItemUidRestoredEvent>(), e => e.Uid == id && e.Match == InstanceMatch.Claimed);

        // the same again, but a claim put the waiting record's id on another item first: the restore is refused
        var data2 = Store.Instances.CaptureJournal(x)!;
        w.Unload(rebuilt);
        var other = w.Chest(ChestTemplate, B);
        var y = w.Give(other, 1, Sword);
        var (h, r) = Store.Instances.FindRecord(data2.RecordId)!.Value;
        Assert.True(Store.Instances.ClaimRecord(h, r, null, y, null, "test").Ok);
        Assert.Equal(y, Find(id));
        var third = w.Chest(ChestTemplate, A);
        var z = w.Give(third, 1, Sword);
        Assert.Contains("already on another item", Store.Instances.RestoreJournal(data2, z));
        Assert.Null(TryUid(z));
        Assert.Equal(y, Find(id));
    }

    [Fact]
    public void A_plain_stack_a_none_or_stampless_ref_refuses_and_a_stale_ref_has_none()
    {
        var w = _h.World;
        var chest = w.Chest(ChestTemplate, A);
        Assert.Throws<ArgumentException>(() => ItemInstanceRef.None.GetUid());
        Assert.Throws<ArgumentException>(() => new ItemInstanceRef(EntityRef.None, Rec.Can).GetUid());  // a plain stack's slot
        Assert.Throws<ArgumentException>(() => ItemInstanceRef.None.TryGetUid(out _));
        var sword = w.Give(chest, 1, Sword);
        Assert.Throws<ArgumentException>(() => new ItemInstanceRef(new EntityRef(sword.Entity.Id, 0), Rec.Sword).GetUid());
        Assert.Throws<ArgumentException>(() => InstanceData.FindUid(ItemUid.None));
        w.Destroy(sword, seen: false);
        Assert.Throws<ArgumentException>(() => sword.GetUid());
        Assert.False(sword.TryGetUid(out var none));
        Assert.True(none.IsNone);
    }

    [Fact]
    public void A_game_client_without_a_world_of_its_own_and_an_item_source_that_is_off_refuse()
    {
        var w = _h.World;
        var sword = w.Give(w.Chest(ChestTemplate, A), 1, Sword);
        var id = Uid(sword);
        InstanceData.JoinedClientOverride = () => true;
        foreach (var call in new Action[] { () => sword.GetUid(), () => sword.TryGetUid(out _), () => InstanceData.FindUid(id) })
        {
            var e = Assert.Throws<KilnUnavailableException>(call);
            Assert.Equal(InstanceStore.Capability, e.Capability);
            Assert.Contains("item ids are the server's", e.Message);
        }
        InstanceData.JoinedClientOverride = null;
        w.Off = true;
        Assert.Equal(InstanceStore.Capability, Assert.Throws<KilnUnavailableException>(() => sword.GetUid()).Capability);
        w.Off = false;
        Assert.Equal(sword, Find(id));
    }

    [Fact]
    public void An_id_reads_and_writes_as_its_text_also_as_a_dictionary_key()
    {
        var id = new ItemUid(Guid.Parse("0f8fad5b-d9cb-469f-a165-70867728950e"));
        Assert.Equal("0f8fad5b-d9cb-469f-a165-70867728950e", id.ToString());
        Assert.True(ItemUid.TryParse(id.ToString(), out var parsed));
        Assert.Equal(id, parsed);
        Assert.True(ItemUid.TryParse("0f8fad5bd9cb469fa16570867728950e", out parsed));
        Assert.Equal(id, parsed);
        Assert.Equal("none", ItemUid.None.ToString());
        Assert.True(ItemUid.TryParse("none", out parsed));
        Assert.True(parsed.IsNone);
        Assert.False(ItemUid.TryParse("sword", out _));
        Assert.False(ItemUid.TryParse(null, out _));

        var json = JsonSerializer.Serialize(new Dictionary<ItemUid, Note> { [id] = new() { Text = "three" } });
        Assert.Equal("""{"0f8fad5b-d9cb-469f-a165-70867728950e":{"Text":"three"}}""", json);
        Assert.Equal("three", JsonSerializer.Deserialize<Dictionary<ItemUid, Note>>(json)![id].Text);
        Assert.Equal("\"0f8fad5b-d9cb-469f-a165-70867728950e\"", JsonSerializer.Serialize(id));
        Assert.Equal(id, JsonSerializer.Deserialize<ItemUid>("\"0f8fad5b-d9cb-469f-a165-70867728950e\""));
        Assert.Throws<JsonException>(() => JsonSerializer.Deserialize<ItemUid>("\"sword\""));
    }
}
