# Spell events: start, ready, release, impact

Four cancellable events follow a staff spell from the button press to every hit it makes. Since 0.2.0-dev.32.37
(`SpellEvents`, Kiln.Abilities). Building spells: [spells.md](spells.md); blocks: [blocks.md](blocks.md).

| Event | When | Cancel does |
|---|---|---|
| `SpellEvents.OnCastStart` / `SpellCastStartEvent` | the staff begins to charge: nothing spent, the spell's sequence not started | the staff stays as it was (aiming), as when the game refuses a cast it cannot pay for; no sequence, no mana. Asked again next step while the button is held |
| `SpellEvents.OnCastReady` / `SpellCastReadyEvent` | the charge time has passed and the staff goes to fire | `Cancel()`: stays charged this step (asked again next step); `Abort()`: back to aiming, the sequence ends at its next gate, nothing released or spent |
| `SpellEvents.OnCast` / `SpellCastEvent` | each release of the spell's sequence, before anything spawns: a bolt is one, a meteor ten, a channel one per tick | nothing is launched by this release; costs paid at or before it stay paid |
| `SpellEvents.OnImpact` / `SpellImpactEvent` | each hit, heal, buff or world touch of what the spell delivered, inside its program, before the game applies it | that one impact is ignored: no damage, healing, buff or follow-up debuff; a world touch is passed through for the step |

```csharp
// A 3 s cooldown per player, refused before anything is spent; fireballs charge twice as fast in rain; no friendly fire.
var ready = new Dictionary<EntityId, long>();
SpellEvents.OnCastStart((ref SpellCastStartEvent e) =>
{
    lock (ready)
        if (ready.TryGetValue(e.Caster, out var at) && Environment.TickCount64 < at) { e.Cancel(); return; }
    if (e.Spell == fireball) e.ChargeTime /= 2;
});
SpellEvents.OnCast((ref SpellCastEvent e) =>
{
    lock (ready) ready[e.Caster] = Environment.TickCount64 + 3000;
});
SpellEvents.OnImpact((ref SpellImpactEvent e) =>
{
    if (e.Kind == SpellImpactKind.Hit && e.Target.IsPlayer && !e.IsNpc) e.Cancel();
});
```

Each `On*` returns an `IDisposable` (disposing it, or the mod unloading, removes the handler); handlers run by `priority`,
highest first, each seeing what the ones before decided. A handler that throws is skipped for that event and what it wrote
is undone. Register on the tick thread.

## The events

**`SpellCastStartEvent`**: `Caster`, `Staff`, `Spell` (the spell item), `SpellName` and `StaffName` (never null),
`IsChanneling`, `IsRepeat` (the button is still held after a cast: the staff charges for the next one), `ChargeTime` and
`FireTime` (settable: this cast's charge and fire durations, after the player's skills, perks and `ActionSpeed`), `Aim`,
`Cancel()`, `IsCanceled`.

**`SpellCastReadyEvent`**: `Caster`, `Staff`, `Spell`, names, `IsChanneling`, `ChargeTime` (what the charge ran with),
`Charged` (how long it has charged: longer while handlers hold it), `Aim`, `Cancel()`, `Abort()`, `IsCanceled`, `IsAborted`.
Holding is how "charge longer for more" or "wait until the target is in sight" is made: cancel until the condition holds.

**`SpellCastEvent`**: `Caster`, `IsNpc`, `Staff`, `Spell`, `SpellName`, `Kind` (`Projectile`: the spell's own projectile;
`Entity`: a fixed entity the sequence names, such as a beam, a zone or totem at the cursor, an explosion or a summon;
`Impact`: a short impact at the aim, such as a channel tick or a chain spell), `SequenceId`, `EventIndex` (the registry's
`SpawnEntityEvent#k` / `SpawnImpact#k`), `Program` and `SpawnMode` (impacts: the program and where it appears, by the game's
name: `Crosshair`, `Cursor`, `Spawner`, `RangedCrosshairOrTowardsCombatTarget`, ...), `GameCount`, `Count` and `Spread`
(settable), `Aim`, `Cancel()`, `IsCanceled`.
- Projectiles and entities are [`Combat.OnRelease`](../services/combat.md#releases-projectile-count-and-spread)'s releases: the
  spell handlers run after every `Combat.OnRelease` handler, so `Count` shows what they made of it (a multishot) and a spell's
  cancel has the last word. Extra projectiles fan out by `Spread`.
- Direction, speed, gravity, lifetime and a beam's length are the spell's data, not a per-cast value: change them in the
  registries (`items.launch.*`, `impacts.gravity`, `impacts.lifetime`, the cast's `abilities` entry) or build the spell with
  [spells.md](spells.md). The release's direction and speed are not writable here in 0.2.0-dev.32.37.

**`SpellImpactEvent`**: `Kind` (`Hit`, `Heal`, `Buff`, `Landed`), `Caster`, `IsNpc`, `Spell`, `Staff`, `SpellName`,
`Delivery` (the entity whose program makes the impact: the bolt, the explosion, the beam, the zone), `ProgramId`, `Target`
(none for `Landed`), `Position`, `Normal`, `Damage` (the hit's per-type factors), `AttackCategoryMask`, `Buff`, `Cancel()`,
`IsCanceled`, `Apply()`.
- `Apply()` runs the game's effect now and returns `SpellImpactOutcome(Ran, Landed, Blocked)`; later handlers see it done.
- The damage the target takes and a kill are decided later in the same step: `EntityDamagedEvent` and `EntityDiedEvent`
  carry them, and `Abilities.CauseOf(e).Item` is the spell.
- One cast makes many impacts: an explosion hits every creature inside it, a beam hits every 0.25 s while held, a blizzard
  re-hits for 12 s, a channel spawns a new impact every tick.
- `Landed` is a world touch of a player's spell (terrain, water, a wall, a prop that is no combat target: a collision with no
  other entity, or one the game marks as no combat target): where a bolt lands, where a beam ends. Cancelling it makes the
  delivery pass through for that step (a bolt flies on and may touch again). A program that reads neither is not reported.

## What counts as a spell

- **Staff spells:** the staff's ammunition is a spell item (the game's Spell equipment slot). A staff without a spell (its
  out-of-ammunition attack) raises nothing. `SpellEvents.IsSpell(item)` asks the same question.
- **Not wands:** a wand's bolt is the wand's own attack, with no spell item: no spell event fires for it. Use
  [`Combat.OnRelease`](../services/combat.md#releases-projectile-count-and-spread) and `Abilities.OnDamage` for wands.
- **Creatures:** a creature raises `OnCast` when it releases with a spell item, and `OnImpact` for its spell items' hits and
  for every hit it makes with the game's Magic attack category (`IsNpc`; `Spell` is none when it has no spell item, and
  `SpellName` is "Magic"). Creatures have no charge, so they never raise start or ready. Arrows, thrown rocks and melee are not
  Magic.

## Where it runs

| Phase | Server world (dedicated server, host) | The caster's own game | Other players |
|---|---|---|---|
| start, ready | decided here (the staff's state machine) | predicts the same with its own numbers and follows the server's state when they differ: a refused start shows the charge begin and stop | follow the server |
| release | decided here; what it spawns is an entity every client sees | | |
| impact | decided here (impacts only run on the server) | | |

Handlers run on the game's job thread inside the step: read and decide, do not block and do not call tick-thread APIs; post
other work with `Context.Scheduler.Post`. On a joined client the handlers are kept and never called. A changed charge time is
the server's: a vanilla client's charge look uses its own number, the cast follows the server's.

## Cost

Nothing is hooked until the first handler of a kind. Start and ready run once per change of the staff's state (and every
step while a handler refuses or holds); releases once per release; impacts once per hit of any program while an `OnImpact`
handler listens (a component read to tell spells from the rest). With no handler left, each link returns after one load.
`SpellEvents.Status` says what is on here (`CastPhases`, `ProjectileReleases`, `ImpactReleases`, `Impacts`) and why not.

## How spells work in the game

The evidence (every spell family, how each one aims, flies and hits, and the addresses) is in
[docs/re/abilities.md](../../re/abilities.md) section 16. In short:
- **One state machine** per player decides start, charge and release: Holster, Aim, AimAndCharge, Fire, FireEaseOut. Kiln's
  start and ready are its changes into AimAndCharge and from AimAndCharge to Fire (`kiln.combat.cast`).
- **The release** is a timed event in the spell's sequence (about 0.65 s after Fire for a bolt), paid by the sequence's cost
  events in the same step.
- **Deliveries:** bolts are physics projectiles (speed from the spell item, light gravity, a swept sphere); beams are an entity
  moved along the camera ray each step and cut at the first wall (up to 20 m); channel spells spawn a short impact every tick at
  the locked target or the crosshair; ground spells appear at the cursor; self spells at the caster. No spell raycasts for its
  damage: hits come from collisions, a faction query or the lock-on target.

## Native

`kiln.combat.cast` v1 (`native/core/abi/services/kiln_combat_cast.h`, kiln-combat.dll): `set_phase_dispatcher(fn, user,
weapon_mask)` (start and ready of the weapon types in the mask: bit `1 << WeaponType`), `set_release_dispatcher(fn, user)`
(SpawnImpact releases), `status`. Capabilities `combat.cast` and `combat.cast_release`. Details in
[combat.md](../services/combat.md#spell-cast-phases-kilncombatcast).
