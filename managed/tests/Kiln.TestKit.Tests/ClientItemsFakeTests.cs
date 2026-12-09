// SPDX-License-Identifier: MIT
using Xunit;

namespace Kiln.TestKit.Tests;

[Collection("ClientItemsFake")]
public sealed class ClientItemsFakeTests
{
    private sealed class ProbeMod : Mod
    {
        public override void OnLoad() { }
    }

    private static readonly EntityId Bag = new(100);
    private static readonly EntityId Chest = new(200);

    [Fact]
    public void Fake_reads_equips_steps_cancels_and_respects_capabilities()
    {
        using var kiln = new KilnHarness();
        var mod = kiln.Load<ProbeMod>(new ModManifest("client-items-probe"));
        kiln.Step();
        Assert.True(mod.IsLoaded, mod.Error);
        Assert.True(ClientItems.ReadsAvailable);
        Assert.True(ClientItems.MovesAvailable);
        Assert.True(ClientItems.EquipAvailable);

        var spell = new ItemId(42);
        kiln.ClientItems.SetInventory(Bag, InventoryKinds.Players, (0, spell, 1));
        kiln.ClientItems.SetInventory(Chest, InventoryKinds.Containers, (1, new ItemId(99), 5));
        kiln.ClientItems.SetName(Chest, "Spells");
        kiln.ClientItems.SetPosition(Chest, new WorldPosition(1, 2, 3));

        var bags = kiln.Run(() => ClientItems.FindInventories(InventoryKinds.Containers));
        Assert.Equal([Chest], bags);
        Assert.Equal("Spells", kiln.Run(() => ClientItems.ContainerName(Chest)));
        Assert.Equal(new WorldPosition(1, 2, 3), kiln.Run(() => ClientItems.Position(Chest)));
        Assert.Equal(spell, kiln.Run(() => ClientItems.Read(Bag))!.Slots[0].Item);

        var slot = SlotId.Of(Bag, 0);
        var equipResult = kiln.As(mod, () => ClientItems.Equip(slot, EquipmentSlot.Spell));
        Assert.True(equipResult.Ok);
        var eq = equipResult.Equip!;
        Assert.Equal(ClientMoveState.Queued, eq.State);
        Assert.False(eq.IsFinal);
        Assert.Single(kiln.ClientItems.RecordedEquips);
        Assert.Equal(new RecordedClientEquip(slot, EquipmentSlot.Spell, ClientMoveState.Queued), kiln.ClientItems.RecordedEquips[0]);

        kiln.Step();
        Assert.Equal(ClientMoveState.Sent, eq.State);
        Assert.True(eq.IsFinal);
        Assert.Equal(2ul, eq.Step);
        Assert.False(eq.Cancel());

        var eq2 = kiln.As(mod, () => ClientItems.Equip(slot, EquipmentSlot.Arrow)).Equip!;
        Assert.True(eq2.Cancel());
        Assert.Equal(ClientMoveState.Cancelled, eq2.State);

        var eq3 = kiln.As(mod, () => ClientItems.Equip(slot, EquipmentSlot.Backpack)).Equip!;
        Assert.Equal(1, kiln.ClientItems.FinishQueued(ClientMoveState.TimedOut));
        Assert.Equal(ClientMoveState.TimedOut, eq3.State);

        // Stale when LocalPlayer is None
        kiln.ClientItems.LocalPlayer = EntityId.None;
        Assert.Equal(ClientMoveRefusal.Stale, kiln.As(mod, () => ClientItems.Equip(slot, EquipmentSlot.Spell)).Refusal);
        kiln.ClientItems.LocalPlayer = new EntityId(1);

        // Independent degradation: disabling moves keeps equip working
        kiln.Capabilities.Override(ClientItems.MoveCapability, false);
        Assert.False(ClientItems.MovesAvailable);
        Assert.True(ClientItems.EquipAvailable);
        Assert.True(kiln.As(mod, () => ClientItems.Equip(slot, EquipmentSlot.Spell)).Ok);
        kiln.Capabilities.ClearOverride(ClientItems.MoveCapability);

        var row = Assert.Single(Coverage.All, r => r.Capabilities.Contains(ClientItems.EquipCapability));
        Assert.Equal(CoverageKind.RecordingFake, row.Kind);
        Assert.Contains(ClientItems.ReadCapability, row.Capabilities);
        Assert.Contains(ClientItems.MoveCapability, row.Capabilities);
    }
}
