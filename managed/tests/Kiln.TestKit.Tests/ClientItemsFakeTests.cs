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

    [Fact]
    public void Fake_handles_moves_invalid_slots_dropped_commands_and_combined_inventory_kinds()
    {
        using var kiln = new KilnHarness();
        var mod = kiln.Load<ProbeMod>(new ModManifest("client-items-fake-edge"));
        kiln.Step();
        Assert.True(mod.IsLoaded, mod.Error);

        kiln.ClientItems.SetInventory(Bag, InventoryKinds.Players | InventoryKinds.NonEmpty, (0, new ItemId(42), 1));
        var inv = kiln.Run(() => ClientItems.Read(Bag));
        Assert.NotNull(inv);
        Assert.True(inv!.IsPlayer);

        var badSlot = new SlotId(Bag.Value | (8ul << 32));  // page slot index must be 0..7
        var rejected = kiln.As(mod, () => ClientItems.Equip(badSlot, EquipmentSlot.Spell));
        Assert.Equal(ClientMoveRefusal.Rejected, rejected.Refusal);
        Assert.Empty(kiln.ClientItems.RecordedEquips);

        var goodSlot = SlotId.Of(Bag, 0);
        var moveRes = kiln.As(mod, () => ClientItems.Move(goodSlot, SlotId.Of(Chest, 1)));
        Assert.True(moveRes.Ok);
        Assert.Single(kiln.ClientItems.RecordedMoves);
        Assert.Equal(1, kiln.ClientItems.FlushSent(step: 7));
        Assert.Equal((ClientMoveState.Sent, 7ul), (moveRes.Move!.State, moveRes.Move.Step));

        // Queued equip drops on Step when LocalPlayer becomes None
        var stBefore = ClientItems.Status!.Value;
        Assert.Equal((1ul, 0ul), (stBefore.Sent, stBefore.EquipsSent));
        var dropPlayer = kiln.As(mod, () => ClientItems.Equip(goodSlot, EquipmentSlot.Spell)).Equip!;
        Assert.Equal(1, ClientItems.Status!.Value.EquipQueued);
        Assert.True(ClientItems.Status!.Value.Hooked);
        kiln.ClientItems.LocalPlayer = EntityId.None;
        kiln.Step();
        Assert.Equal(ClientMoveState.Dropped, dropPlayer.State);
        Assert.Equal(0ul, ClientItems.Status!.Value.EquipsSent);

        // Queued equip drops on Step when EquipCapability turns off while moves remain available
        kiln.ClientItems.LocalPlayer = new EntityId(1);
        var dropCap = kiln.As(mod, () => ClientItems.Equip(goodSlot, EquipmentSlot.Arrow)).Equip!;
        kiln.Capabilities.Override(ClientItems.EquipCapability, false);
        Assert.True(ClientItems.MovesAvailable);
        Assert.False(ClientItems.EquipAvailable);
        kiln.Step();
        Assert.Equal(ClientMoveState.Dropped, dropCap.State);
        Assert.Equal(0ul, ClientItems.Status!.Value.EquipsSent);
        kiln.Capabilities.ClearOverride(ClientItems.EquipCapability);

        kiln.ClientItems.Clear();
        Assert.Empty(kiln.ClientItems.RecordedMoves);
        Assert.Empty(kiln.ClientItems.RecordedEquips);
        Assert.Equal((0, 0ul, 0ul), (ClientItems.Status!.Value.Queued, ClientItems.Status!.Value.Sent, ClientItems.Status!.Value.EquipsSent));
    }
}
