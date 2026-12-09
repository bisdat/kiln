// SPDX-License-Identifier: MIT
// The harness entry point for ClientItems (KilnHarness.ClientItems): client inventory setup and recorded moves/equips.
namespace Kiln.TestKit;

public partial class KilnHarness
{
    private HarnessClientItems? _clientItems;

    /// <summary>The joined-client inventory and equip/move fake (<c>kiln.items.client</c>): set client inventories, toggle
    /// local player presence, and inspect or advance queued requests <see cref="ClientItems"/> submits. Since
    /// 0.2.0-dev.32.33.</summary>
    public HarnessClientItems ClientItems => _clientItems ??= new HarnessClientItems(this);
}

/// <summary>One move recorded by <see cref="HarnessClientItems"/>. Since 0.2.0-dev.32.33.</summary>
/// <param name="Transfer">The transfer fields queued.</param>
/// <param name="State">Where the request is now.</param>
public readonly record struct RecordedClientMove(ClientTransfer Transfer, ClientMoveState State);

/// <summary>One equip recorded by <see cref="HarnessClientItems"/>. Since 0.2.0-dev.32.33.</summary>
/// <param name="From">The source slot asked to equip.</param>
/// <param name="Slot">The target equipment slot asked for.</param>
/// <param name="State">Where the request is now.</param>
public readonly record struct RecordedClientEquip(SlotId From, EquipmentSlot Slot, ClientMoveState State);

/// <summary>Controls and recorded output for <see cref="Kiln.ClientItems"/> in a <see cref="KilnHarness"/>. Any thread.
/// Since 0.2.0-dev.32.33.</summary>
public sealed class HarnessClientItems
{
    private readonly KilnHarness _harness;

    internal HarnessClientItems(KilnHarness harness) => _harness = harness;

    private ClientItemsFakeState State => KitFakes.State<ClientItemsFakeState>(_harness);

    /// <summary>The local player in the fake client world (defaults to entity 1; set to <see cref="EntityId.None"/> to
    /// simulate no world / loading screen, causing <see cref="ClientMoveRefusal.Stale"/>). Since 0.2.0-dev.32.33.</summary>
    public EntityId LocalPlayer
    {
        get { lock (State.Gate) return State.LocalPlayer; }
        set { lock (State.Gate) State.LocalPlayer = value; }
    }

    /// <summary>Adds or replaces one 8-slot client inventory entry for <paramref name="entity"/>. Since
    /// 0.2.0-dev.32.33.</summary>
    /// <param name="entity">The inventory owner entity.</param>
    /// <param name="kinds">Inventory kinds matched by <see cref="Kiln.ClientItems.FindInventories"/>.</param>
    /// <param name="slots">Populated slots (index 0..7, item id, stack count).</param>
    public void SetInventory(EntityId entity, InventoryKinds kinds = InventoryKinds.Containers,
        params (int SlotIndex, ItemId Item, int Count)[] slots)
    {
        if (entity.IsNone) throw new ArgumentException("entity cannot be None", nameof(entity));
        lock (State.Gate)
        {
            if (!State.Inventories.TryGetValue(entity.Value, out var inv))
                inv = State.Inventories[entity.Value] = new ClientItemsFakeState.InventoryEntry();
            inv.Kinds = kinds;
            inv.Slots.Clear();
            inv.Slots.AddRange(slots);
        }
    }

    /// <summary>Sets the renamed container name returned by <see cref="Kiln.ClientItems.ContainerName"/>. Since
    /// 0.2.0-dev.32.33.</summary>
    /// <param name="entity">The inventory owner entity.</param>
    /// <param name="name">The custom name, or null to clear.</param>
    public void SetName(EntityId entity, string? name)
    {
        if (entity.IsNone) throw new ArgumentException("entity cannot be None", nameof(entity));
        lock (State.Gate)
        {
            if (!State.Inventories.TryGetValue(entity.Value, out var inv))
                inv = State.Inventories[entity.Value] = new ClientItemsFakeState.InventoryEntry { Kinds = InventoryKinds.Containers };
            inv.Name = name;
        }
    }

    /// <summary>Sets the world position returned by <see cref="Kiln.ClientItems.Position"/>. Since
    /// 0.2.0-dev.32.33.</summary>
    /// <param name="entity">The inventory owner entity.</param>
    /// <param name="position">The world position, or null to clear.</param>
    public void SetPosition(EntityId entity, WorldPosition? position)
    {
        if (entity.IsNone) throw new ArgumentException("entity cannot be None", nameof(entity));
        lock (State.Gate)
        {
            if (!State.Inventories.TryGetValue(entity.Value, out var inv))
                inv = State.Inventories[entity.Value] = new ClientItemsFakeState.InventoryEntry { Kinds = InventoryKinds.Containers };
            inv.Position = position;
        }
    }

    /// <summary>Moves queued so far (including final states). Since 0.2.0-dev.32.33.</summary>
    public IReadOnlyList<RecordedClientMove> RecordedMoves
    {
        get
        {
            lock (State.Gate)
            {
                return State.Requests.Where(r => !r.IsEquip).Select(r => new RecordedClientMove(new ClientTransfer
                {
                    Source = new EntityId(r.Move.Source),
                    Target = new EntityId(r.Move.Target),
                    SourceSlot = new SlotId(r.Move.SourceSlot),
                    TargetSlot = new SlotId(r.Move.TargetSlot),
                    Amount = (ClientTransferAmount)r.Move.Amount,
                    CustomAmount = (int)r.Move.Count,
                    RefillStacks = r.Move.Flag == 1,
                    MoveAllStacks = r.Move.Flag == 2,
                    Gifting = r.Move.Flag == 5,
                }, r.State)).ToList();
            }
        }
    }

    /// <summary>Equips queued so far (including final states). Since 0.2.0-dev.32.33.</summary>
    public IReadOnlyList<RecordedClientEquip> RecordedEquips
    {
        get
        {
            lock (State.Gate)
            {
                return State.Requests.Where(r => r.IsEquip)
                    .Select(r => new RecordedClientEquip(new SlotId(r.Equip.From), (EquipmentSlot)r.Equip.Slot, r.State))
                    .ToList();
            }
        }
    }

    /// <summary>Marks every currently queued move and equip as <see cref="ClientMoveState.Sent"/> at
    /// <paramref name="step"/>. Since 0.2.0-dev.32.33.</summary>
    /// <param name="step">The client world step to record.</param>
    /// <returns>Number of queued commands marked sent.</returns>
    public int FlushSent(ulong step = 1)
    {
        var count = 0;
        lock (State.Gate)
        {
            foreach (var r in State.Requests)
            {
                if (r.State != ClientMoveState.Queued) continue;
                r.State = ClientMoveState.Sent;
                r.Step = step;
                if (r.IsEquip) State.EquipsSent++;
                else State.MovesSent++;
                count++;
            }
        }
        return count;
    }

    /// <summary>Marks every currently queued move and equip with <paramref name="state"/> (for testing
    /// <see cref="ClientMoveState.Dropped"/> or <see cref="ClientMoveState.TimedOut"/>). Since 0.2.0-dev.32.33.</summary>
    /// <param name="state">The final state to assign (defaults to <see cref="ClientMoveState.Dropped"/>).</param>
    /// <returns>Number of queued commands transitioned.</returns>
    public int FinishQueued(ClientMoveState state = ClientMoveState.Dropped)
    {
        var count = 0;
        lock (State.Gate)
        {
            foreach (var r in State.Requests)
            {
                if (r.State != ClientMoveState.Queued) continue;
                r.State = state;
                count++;
            }
        }
        return count;
    }

    /// <summary>Clears recorded moves, equips, counters and inventories. Since 0.2.0-dev.32.33.</summary>
    public void Clear()
    {
        lock (State.Gate)
        {
            State.Inventories.Clear();
            State.Requests.Clear();
            State.MovesSent = 0;
            State.EquipsSent = 0;
        }
    }
}
