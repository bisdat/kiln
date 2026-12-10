// SPDX-License-Identifier: MIT
// kiln#253: CombatPreview.PreviewSpell looks for the caster's owned copies of the spell (kiln#209) in the spell slot, the
// caster's own inventories and every row of Items.PlayerStorages.Of. A permanent PARKED row (a key no mod has registered
// now) has no holder: it is skipped. A holder whose read fails does not count. Neither makes the preview throw: at worst
// the spell's perks are a gap that names why. On the test kit's kiln.items and kiln.items.storage (a read of entity 0 is
// InvalidArgument there, as in the native read); the test kit models no item instances, so the tests pass the spell's
// level and unlocked perks themselves.
using Kiln;
using Kiln.TestKit;
using Xunit;

namespace Kiln.AbilitiesTests;

public sealed class OwnedSpellReadTests
{
    private const ulong AdaSteam = 76561198000000253;

    private static readonly PlayerStorageStatus Ready = new(PlayerStorageState.Ready, false, PlayerStorageSource.Server, 0, 0, 0, 0);

    private sealed class Run : IDisposable
    {
        public readonly KilnHarness Kiln = new();
        public readonly FakePlayer Ada;
        public readonly ItemId Spell, Logs;

        public Run()
        {
            Spell = Kiln.Items.AddItem("Spell_T1_Test_Bolt", 1, ItemCategory.Weapons, gear: true, levelMin: 5, levelMax: 5);
            Kiln.Items.SetEquipmentSlotType(Spell, EquipmentSlot.Spell);
            Logs = Kiln.Items.AddItem("Material_T1_Wood_Logs", 50, ItemCategory.Materials);
            Ada = Kiln.Players.Join("Ada", AdaSteam, position: new WorldPosition(0, 0, 0));
            Kiln.Step(2);
        }

        // the spell in Ada's backpack
        public void GiveSpell()
        {
            var give = Kiln.Run(() => Items.Give(Ada.Entity, Spell, 1, new Gear(5, ItemRarity.Rare)));
            Kiln.Step();
            Assert.True(give.Result.Succeeded, give.Result.ToString());
            Assert.False(Assert.Single(give.Result.Changes).Ref.IsNone);
        }

        // a storage saved under a key no mod registers now: a permanent PARKED row with no holder
        public void ParkABag()
        {
            Kiln.PlayerStorage.JoinAndRestore(Ada, new HarnessStorageCopy("gone:bag", 8, [new(0, Logs, 20)], Parked: true));
            Kiln.Step();
            var bag = Assert.Single(Kiln.Run(() => Items.PlayerStorages.Of(Ada.Entity)), s => s.FullKey == "gone:bag");
            Assert.Equal(PlayerStorageState.Parked, bag.Status.State);
            Assert.True(bag.Holder.IsNone);
        }

        // every instance of the spell: level 5, `unlocked` perks unlocked
        public (int? Unlocked, string? Why) Owned(int unlocked, Func<EntityId, InventoryContents?>? read = null,
            Func<EntityId, IReadOnlyList<PlayerStorageInfo>>? storages = null) =>
            Kiln.Run(() => PreviewCasterReader.ReadOwnedSpellUnlocked(Ada.Entity, Spell, 0, read ?? Items.Read, storages ?? Items.PlayerStorages.Of,
                r => r.Item == Spell ? (5, unlocked) : null));

        public void Dispose() => Kiln.Dispose();
    }

    [Fact]
    public void TheKitsReadOfNoEntityFailsAsTheNativeOneDoes()
    {
        using var r = new Run();
        var e = Assert.Throws<InvalidOperationException>(() => r.Kiln.Run(() => Items.Read(EntityId.None)));
        Assert.Contains("Items.Read failed", e.Message);
    }

    [Fact]
    public void AParkedRowWithNoHolderIsSkipped()
    {
        using var r = new Run();
        r.GiveSpell();
        r.ParkABag();
        Assert.Equal((2, (string?)null), r.Owned(2));  // was InvalidOperationException "Items.Read failed (1)" (kiln#253)
        // the live entry point too: the kit has no item instances, so nothing is found, and nothing throws
        Assert.Equal(((int?)null, (string?)null), r.Kiln.Run(() => PreviewCasterReader.ReadOwnedSpellUnlocked(r.Ada.Entity, r.Spell, 0)));
    }

    [Fact]
    public void AParkedRowAloneLeavesTheDefaultGap()
    {
        using var r = new Run();
        r.ParkABag();
        Assert.Equal(((int?)null, (string?)null), r.Owned(2));  // nothing owned, nothing failed: the default reason
    }

    [Fact]
    public void AHolderWhoseReadFailsDoesNotCount()
    {
        using var r = new Run();
        r.GiveSpell();
        r.ParkABag();
        var broken = new EntityId(0x7001);
        // a mod's ready storage whose holder the game will not read (rc 7), next to the parked row: the backpack still counts
        IReadOnlyList<PlayerStorageInfo> rows(EntityId p) => [.. Items.PlayerStorages.Of(p), new PlayerStorageInfo("mod:bag", true, 8, broken, Ready)];
        Assert.Equal((3, (string?)null), r.Owned(3, h => h == broken ? throw new InvalidOperationException("Items.Read failed (7)") : Items.Read(h), rows));
        // the only place holding the spell fails (the game said no; kiln.items cannot read the world yet): a gap naming it
        Assert.Equal(((int?)null, PreviewCasterReader.OwnedSpellUnreadable), r.Owned(3, _ => throw new InvalidOperationException("Items.Read failed (7)")));
        Assert.Equal(((int?)null, PreviewCasterReader.OwnedSpellUnreadable),
            r.Owned(3, _ => throw new NotSupportedException("Items.Read: kiln.items cannot read the world (yet)")));
        // the storages cannot be listed: the backpack still counts
        Assert.Equal((3, (string?)null), r.Owned(3, storages: _ => throw new InvalidOperationException("Items.PlayerStorages.Of failed (7)")));
        // a capability that is off is no failure: nothing there, the default reason
        Assert.Equal(((int?)null, (string?)null), r.Owned(3, _ => throw new KilnUnavailableException("kiln.items", "test")));
    }

    [Fact]
    public void OwnershipSkipsParkedRowsAndRefusesWhenTheStoragesCannotBeListed()
    {
        var actor = new EntityId(2005);
        var holder = new EntityId(0x7001);
        var parked = new PlayerStorageInfo("gone:bag", false, 0, EntityId.None, Ready with { State = PlayerStorageState.Parked });
        Assert.True(CombatPreview.Owned(actor, actor, _ => throw new InvalidOperationException("never asked")));
        Assert.True(CombatPreview.Owned(actor, holder, _ => [parked, new PlayerStorageInfo("mod:bag", true, 8, holder, Ready)]));
        Assert.False(CombatPreview.Owned(actor, holder, _ => [parked]));
        Assert.False(CombatPreview.Owned(actor, EntityId.None, _ => [parked]));  // a parked row's none holder is nobody's
        // PreviewCore refuses NotOwned on false: a failed listing is a refusal, not an exception
        Assert.False(CombatPreview.Owned(actor, holder, _ => throw new InvalidOperationException("Items.PlayerStorages.Of failed (7)")));
        Assert.False(CombatPreview.Owned(actor, holder, _ => throw new KilnUnavailableException("items.storage", "test")));
    }
}
