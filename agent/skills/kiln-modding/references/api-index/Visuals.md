# Visuals (Kiln.Visuals)

## VisualOverride `upcoming` — A single visual override entry for one `VisualSlot` on an entity: show another item's look, hide the slot's visual, or clear the calling mod's override.
- `VisualOverride()`
- `VisualOverride(VisualSlot Slot, ItemId? Item = null, bool Hidden = false, ItemId? Dye = null, VisualOverrideFlags Flags = VisualOverrideFlags.None, int Priority = 0)`
- `static Clear(VisualSlot slot) -> VisualOverride` — Creates a clear entry that removes the calling mod's override on `slot`.
- `Deconstruct(out VisualSlot Slot, out ItemId? Item, out bool Hidden, out ItemId? Dye, out VisualOverrideFlags Flags, out int Priority) -> void`
- `Dye { get; init; } -> ItemId?` — Optional dye palette item to apply instead of the worn item's dye (ignored when `VisualOverrideFlags.ClearDye` is...
- `Equals(VisualOverride other) -> bool`
- `Flags { get; init; } -> VisualOverrideFlags` — Optional override behaviour flags.
- `Hidden { get; init; } -> bool` — True to hide the slot's visual without removing the real equipped item or changing its stats.
- `static Hide(VisualSlot slot, int priority = 0) -> VisualOverride` — Creates a visual override that hides `slot` without altering the equipped item or its stats.
- `Item { get; init; } -> ItemId?` — Item whose visual model, entity, or glider template to display, or null when hiding or clearing.
- `static operator !=(VisualOverride left, VisualOverride right) -> bool`
- `static operator ==(VisualOverride left, VisualOverride right) -> bool`
- `Priority { get; init; } -> int` — Layer priority across mods; higher priority wins (default 0).
- `static Show(VisualSlot slot, ItemId item, ItemId? dye = null, VisualOverrideFlags flags = VisualOverrideFlags.None, int priority = 0) -> VisualOverride` — Creates a visual override that displays `item`'s appearance in `slot`.
- `Slot { get; init; } -> VisualSlot` — The visual slot to override or clear.

## VisualOverrideFlags `upcoming` — Behaviour modifiers for a `VisualOverride`.
enum: None, ApplyWhenEmpty, ClearDye, PreserveAnimationSets

## Visuals `upcoming` — Entity equipment and glider visual overrides (armour, shields, main-hand weapons, and gliders) with priority layering across mods, client-only local try-on preview...
- `static Available { get; } -> bool` — True when equipment visual overrides (`Visuals.EquipmentCapability`) are active in this process.
- `static Clear(EntityId entity, VisualSlot slot) -> void` — Clears the calling mod's server-authoritative visual override for `slot` on `entity`, falling back to any...
- `static ClearAll(EntityId entity) -> void` — Clears all of the calling mod's server-authoritative visual overrides on `entity`, leaving other mods' overrides...
- `static ClearAllLocalPreview() -> void` — Clears all of the calling mod's client-only local preview overrides on the local player.
- `static ClearLocalPreview(VisualSlot slot) -> void` — Clears the calling mod's client-only local preview override for `slot` on the local player, revealing any underlying...
- `static Effective(EntityId entity, VisualSlot slot) -> VisualOverride?` — Returns the current effective winning visual override for `slot` on `entity` across all active layers (including...
- `static EffectiveChanged -> Action<EntityId, VisualSlot>?` — Raised on the server tick thread when the winning server-authoritative visual override for an `(entity, slot)` pair...
- `const EquipmentCapability = "visuals.equipment" -> string` — Capability row for equipment visual overrides (`VisualSlot.Head` through `VisualSlot.MainHand`).
- `static GliderAvailable { get; } -> bool` — True when glider visual overrides (`Visuals.GliderCapability`) are active in this process.
- `const GliderCapability = "visuals.glider" -> string` — Capability row for glider visual overrides (`VisualSlot.Glider`).
- `static Set(EntityId entity, VisualOverride entry) -> void` — Sets or clears the calling mod's server-authoritative visual override for one slot on `entity` and syncs any change...
- `static Set(EntityId entity, ReadOnlySpan<VisualOverride> entries) -> void` — Atomically sets or clears a batch of the calling mod's server-authoritative visual overrides on `entity` and syncs...
- `static SetLocalPreview(VisualOverride entry) -> void` — Sets or clears a client-only local preview override for one slot on the local player.
- `static SetLocalPreview(ReadOnlySpan<VisualOverride> entries) -> void` — Atomically sets or clears a batch of client-only local preview overrides on the local player.
- `const SyncCapability = "visuals.sync" -> string` — Capability row for server-to-client visual synchronization (`kiln:visuals` v1).

## VisualSlot `upcoming` — Equipment or glider slot targeted by a visual override (`Visuals`).
enum: Head, UpperBody, Arms, LowerBody, Feet, Shield, MainHand, Glider
