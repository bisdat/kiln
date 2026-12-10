# kiln.visuals / Kiln.Visuals: equipment and glider visual overrides

Since 0.2.0-dev.32.30. `Kiln.Visuals` (`<KilnServices>Visuals</KilnServices>`) lets server and client mods override the visual appearance of an entity's five armour slots (`Head`, `UpperBody`, `Arms`, `LowerBody`, `Feet`), `Shield`, `MainHand`, and `Glider` without altering real equipped items, armour ratings, perks, gems, damage, hitboxes, durability, or glider flight physics.

| Part | Where | What |
|---|---|---|
| `kiln.visuals` v1 | `native/core/abi/services/kiln_visuals.h`, `native/services/visuals/` (`kiln-visuals.dll`) | Lock-free RCU snapshot store, `ResolveEquipmentVisuals` detour (armour/shield/main-hand substitution, dye control, mask recomputation, shield/main-hand hide via `hideMask` bits), `kiln_visuals_entities` server ECS program (replicated held weapon/shield visual entities for villagers and NPCs without `Equipment` + `PlayerState`), `ResolveSpawnEntityRequest` mid-hook (glider `placedEntity` substitution), owner-revocation cleanup |
| `Kiln.Visuals` | `managed/services/Kiln.Visuals/` | `VisualSlot`, `VisualOverrideFlags`, `VisualOverride`, `Visuals` static API, server priority resolution, `EffectiveChanged`, client local preview tracking, and internal `kiln:visuals` v1 replication |
| `Kiln.TestKit` | `managed/Kiln.TestKit/Fakes/Visuals/` | Recording fake of `kiln.visuals` v1 (`KilnHarness.Visuals`) for offline `dotnet test` mod suites |
| Lab test mod | `mods/tests/visuals-test/` (with companion `Peer/`) | Dedicated/hosted lab verification for weapons, shields, shield hide stance preservation, gliders, two-mod priority, and cleanup |

## Server-authoritative overrides

Server-side calls run on the server tick thread (`[ServerOnly, TickThreadOnly]`), update the native `kiln.visuals` table immediately, and automatically replicate winning overrides to all ready Kiln clients over the internal `kiln:visuals` v1 channel (`required: false`).

```csharp
if (Visuals.Available)
{
    Visuals.Set(player, [
        VisualOverride.Show(VisualSlot.Head, helmItem, dye: dyeItem),
        VisualOverride.Hide(VisualSlot.Shield),
        VisualOverride.Show(VisualSlot.MainHand, swordItem, priority: 10),
    ]);

    if (Visuals.GliderAvailable)
        Visuals.Set(player, VisualOverride.Show(VisualSlot.Glider, gliderItem));

    var headLook = Visuals.Effective(player, VisualSlot.Head);
    Visuals.Clear(player, VisualSlot.MainHand);
    Visuals.ClearAll(player);
}
```

- **Priority layering**: Multiple mods may override the same `(entity, slot)`. Higher `VisualOverride.Priority` wins; equal priorities break deterministically by native owner id. Calling `Visuals.Clear(entity, slot)` or `Visuals.ClearAll(entity)` clears only the calling mod's entries and falls back to the next highest-priority mod.
- **Change notifications**: `Visuals.EffectiveChanged` fires on the server tick thread only when the winning server-authoritative override for `(entity, slot)` actually changes (including on `Set`, `Clear`, `ClearAll`, player departure, entity despawn, and mod unload). Lower-priority edits hidden behind a higher-priority winner fire no event and send no network delta.
- **Vanilla client compatibility**: `MainHand`, `Shield`, and `Glider` spawn server-replicated entities, so both vanilla and Kiln clients see swapped weapons, swapped or hidden shields, and swapped gliders. Armour overrides render on Kiln clients via `kiln:visuals` v1 while vanilla clients continue to see the real equipped or native vanity armour cleanly.
- **Shield hide and animation stance**: Hiding `VisualSlot.Shield` sets the shield hide bit in `VisualEquipmentMask` without clearing `resolved[Shield].itemInfo`, preserving `SingleAndShield` idle and block stances.

## Villagers and NPCs

Villagers and other NPCs do not carry the player-only `Equipment` + `PlayerState` components that the game's `equipment_visuals` system queries, so `kiln.visuals` registers a server-only ECS program (`kiln_visuals_entities`) to manage their held `visualEntity` attachments directly:

```csharp
if (Visuals.Available)
{
    Visuals.Set(villager.Entity, [
        VisualOverride.Show(VisualSlot.MainHand, dragonSword, flags: VisualOverrideFlags.ApplyWhenEmpty),
        VisualOverride.Show(VisualSlot.Shield, buckler, flags: VisualOverrideFlags.ApplyWhenEmpty),
    ]);
}
```

- **Pass `ApplyWhenEmpty`**: Villagers normally have empty weapon and shield slots (crafters lack `SlotSelection` altogether). Without `VisualOverrideFlags.ApplyWhenEmpty`, an override on an empty slot is ignored just as it is on players.
- **What renders**: Any equipment item with a non-zero `visualEntity` template (`MainHand` weapons including dual daggers, `Shield` items, and rigid headgear attachments) spawns as a server-replicated child entity attached with `DespawnLink` and `PlayerInRange` to the NPC's `AnimationGraphSlotComponent` bones (`HandR`, `HandL`, `ArmL`, `Head`). Skinned armour slots (`Head`..`Feet` `visualModel`) continue to render via `ResolveEquipmentVisuals` on Kiln clients for townsfolk/assistants that carry `RenderEquipment`.
- **Vanilla client and savegame safety**: Spawned held visual entities replicate through the game's standard `CreateEntity` / `SlotAttachment` pipeline, so vanilla and Kiln clients both see them without template edits. Items with `EquipmentSlotType::Invalid` (non-equipment world props) are rejected, and all valid equipment `visualEntity` templates carry `DoNotSave`, leaving saves and villager AI untouched.
- **Automatic cleanup**: Calling `Visuals.Clear` / `Visuals.ClearAll`, setting `VisualOverride.Hide`, hiding the holder (`Hide.isHidden`), unloading the mod, or despawning the villager destroys the spawned visual entity cleanly.

## Client local try-on preview

Client mods (such as wardrobe or barber UIs) can preview looks locally on the local player before committing changes to the server:

```csharp
if (Visuals.Available)
{
    Visuals.SetLocalPreview(VisualOverride.Show(VisualSlot.UpperBody, chestItem, flags: VisualOverrideFlags.ApplyWhenEmpty));
    Visuals.ClearLocalPreview(VisualSlot.UpperBody);
    Visuals.ClearAllLocalPreview();
}
```

- Local preview overrides carry `KILN_VISUAL_FLAG_LOCAL_PREVIEW` and always win locally over synced server overrides on this client, regardless of priority.
- Local preview entries are never sent to the server and never visible to remote players.
- Local preview entries are cleared automatically when the mod unloads, when disconnecting from the server, or when changing client worlds.
- Because `local_player_ui_render_setup` calls `ResolveEquipmentVisuals`, `UiCharacterPreview` automatically reflects both synced armour overrides and local try-on previews.

## Replication (`kiln:visuals` v1)

- Opened automatically at startup by `VisualsStartup` as `Network.Channel("kiln:visuals", "1", required: false)`.
- When a Kiln client becomes ready, the server pushes a compact binary full snapshot (chunked when large; a static 4-byte reset frame when empty).
- Subsequent winning changes broadcast compact binary deltas (or `ClearEntity` when an entity has no active overrides left).
- In hosted single-player or co-op games (`Client.IsHosting`), the host client shares the same native `kiln.visuals` table as the server and is skipped during broadcasts so sync entries are never duplicated.
- On `PlayerLeftEvent` or entity despawn, stale entries are purged automatically and `ClearEntity` is broadcast.
- All incoming `kiln:visuals` frames are strictly validated (direction, version, bounds, slots, modes, flags, zero-id checks, and 4-byte transport padding) before any native write; malformed frames are rejected with zero side effects.

## Capabilities

| Row | Constant | Scope | Meaning |
|---|---|---|---|
| `kiln.visuals` | (service table) | Client and server | `kiln-visuals.dll` v1 table is loaded |
| `visuals.equipment` | `Visuals.EquipmentCapability` | Client and server | `ResolveEquipmentVisuals` hook active (`Visuals.Available`) |
| `visuals.glider` | `Visuals.GliderCapability` | Client and server | `ResolveSpawnEntityRequest` glider mid-hook active (`Visuals.GliderAvailable`) |
| `visuals.sync` | `Visuals.SyncCapability` | Client and server | `kiln:visuals` v1 synchronization available (`kiln.visuals` and `kiln.net`) |
