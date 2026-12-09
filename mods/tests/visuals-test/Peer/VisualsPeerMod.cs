// SPDX-License-Identifier: MIT
// Companion peer mod for visuals-test: applies or clears Kiln.Visuals overrides under a second mod owner.
using Kiln;

namespace VisualsPeer;

public sealed class VisualsPeerMod : Mod
{
    public override void OnLoad()
    {
        Context.Messages.On("set", msg =>
        {
            var payload = msg.Payload;
            if (payload is null) return;
            var t = payload.GetType();
            var entityId = (uint)(t.GetProperty("EntityId")?.GetValue(payload) ?? 0u);
            var slot = (VisualSlot)(int)(t.GetProperty("Slot")?.GetValue(payload) ?? 0);
            var itemId = (uint)(t.GetProperty("ItemId")?.GetValue(payload) ?? 0u);
            var priority = (int)(t.GetProperty("Priority")?.GetValue(payload) ?? 0);
            if (entityId == 0 || itemId == 0 || !Visuals.Available) return;
            Visuals.Set(new EntityId(entityId),
                VisualOverride.Show(slot, new ItemId(itemId), flags: VisualOverrideFlags.ApplyWhenEmpty, priority: priority));
        });

        Context.Messages.On("clear", msg =>
        {
            var payload = msg.Payload;
            if (payload is null) return;
            var t = payload.GetType();
            var entityId = (uint)(t.GetProperty("EntityId")?.GetValue(payload) ?? 0u);
            var slot = (VisualSlot)(int)(t.GetProperty("Slot")?.GetValue(payload) ?? 0);
            if (entityId == 0) return;
            Visuals.Clear(new EntityId(entityId), slot);
        });
    }
}
