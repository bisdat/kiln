# Attributes

<!-- attr-core owns this page's other sections (the game's attributes: GameAttributes, AttributeId, reading a player's
     Attributes screen). The section below is lane attr-custom's. -->

## Mods' own attributes (since 0.2.0-dev.32.37)

A mod adds its own attribute to the registry with `Attributes.Define`. The game's own gear, buffs, food, perks, talents,
affixes and skill nodes grant it exactly as they grant the game's attributes, mod code reads it per player, and Kiln's
combat hooks turn it into effects. Kiln clients see it beside the character screen; vanilla clients see nothing, and every
effect still runs on the server.

```csharp
// Kiln.Combat (namespace Kiln), when your mod loads
var echo = Attributes.Define("spell-echo", new()
{
    DisplayName = "Spell Echo",
    Description = "Chance for a spell's hit to land twice.",
    Format = AttributeFormat.Percent,       // 0.15 shows "15%"
    Max = 1,
});

// grant it: a perk, a status, a talent, an affix... (Kiln.Blocks)
var ring = Blocks.Define("echo-ring", new ArmorBlock
{
    Name = "Echo Ring", Slot = ArmorSlot.Ring,
    Stats = new ArmorStats { Bonus = new Dictionary<EquipBonus, double> { [EquipBonus.Of(echo)] = 0.15 } },
});
var focus = Blocks.Define("echo-focus", new StatusBlock { Name = "Focus", Seconds = 20, Modifies = { [Stat.Of(echo)] = 0.1 } });

// make it do something (server, on the game's job thread: cheap, no allocation)
Combat.OnDamageCalculated((ref DamageCalculation h) =>
{
    if (Random.Shared.NextDouble() < echo.Get(h.Attacker)) h.Amount *= 2;
});
```

| Type | What |
|---|---|
| `Attributes.Define(name, options)` | defines (or defines again, same ids) a mod attribute; returns its `ModAttribute` |
| `Attributes.Mods`, `Attributes.FindMod(key)`, `Attributes.FindMod(AttributeId)` | every mod attribute; one by key (`"mymod:spell-echo"`) or by any of its ids |
| `Attributes.ModValue(entity, id)` | the value of any mod attribute id (a slot's id: that slot), null for one of the game's ids: the mod half of a unified read |
| `ModAttribute` | `Key`, `Mod`, `Name`, never-null `DisplayName`, `Description`, `Format`, `Whole`, `Default`, `Min`, `Max`, `HasFormula`, `Replicated`, `Shown`; `Id`/`Guid` (the value), `IdOf(slot)`/`GuidOf(slot)`; `Get(entity)`, `Get(entity, slot)`, `GetValues(entity)`; `Add`, `Set`; `DisplayValue(value)`; converts to `AttributeId` |
| `ModAttributeOptions` | `DisplayName`, `Description`, `Format` (`AttributeFormat`, default `Number`; `Points` makes it whole), `Default` (0), `Min`/`Max` (no limit), `Formula`, `Replicated` (true), `Shown` (true) |
| `ModAttributeSlot` | `Value`, `Base`, `Multiplier`, `Adder` |
| `ModAttributeValues` | one entity's `Base`, `Multiplier`, `Adder`, `Slots`, `Value`, `Own` |
| `AttributeFormula`, `AttributeFormulaInput` | a formula over other attributes (below) |
| `ModAttributeChangedEvent` | `Entity`, `Attribute`, `Value`: an effective value changed |
| `Stat.Of(attr, slot)`, `EquipBonus.Of(attr, slot)` (Kiln.Blocks) | the attribute in a block's `Modifies` and in armour's `Bonus` |

### Names and ids
- The key is `<your mod's id>:<name>` (`"mymod:spell-echo"`; Kiln's own: `"kiln:..."`), so two mods never clash. A name is
  lower-case letters, digits, `-`, `_` and `.`, starting with a letter, at most 64 characters.
- Each mod attribute has four attribute ids, like the game's: FNV-1a-32 of a GUID made from the key and the slot (RFC 4122
  version 5 in Kiln's namespace), the same on every machine and every start. A definition that would reuse another mod
  attribute's id (a 1 in 2^32 chance) is refused: pick another name.
- `AttributeId.DisplayName` of a mod attribute's id is its `DisplayName` ("Spell Echo (Base)" for a slot), so a `Stat`, a
  tooltip line or a log line names it.
- At most 256 mod attributes (every mod together), and at most 4096 entities holding values of their own at once (players,
  and creatures a mod attribute buff landed on): past that a grant answers as the game does for an attribute it cannot
  hold (nothing applied), `Add`/`Set` throw, and `Status.refused` counts it.

### The value: Base, Multiplier, Adder
The game's own "mod" shape (`CritChance = Base x Multiplier + Adder`, clamped):

```
Value = clamp(Base x Multiplier + Adder, Min, Max)      Base starts at Default, Multiplier at 1, Adder at 0
```

- A modifier of the attribute itself (`Stat.Of(attr)`, `EquipBonus.Of(attr)`, the game's generic attribute perk with its GUID)
  adds to the **Adder**: `+0.15` is `+0.15` on the value.
- `Stat.Of(attr, ModAttributeSlot.Base)` adds points to the Base; `ModAttributeSlot.Multiplier` adds to the multiplier
  (`0.1` makes the Base count 10% more).
- The game's operations all work (Add, Sub, Mul, Div), with its own bookkeeping: each grant remembers the change it made
  and takes exactly that back when it ends, whatever else changed meanwhile. Kiln keeps the slots in fixed point (steps of
  2^-28, about 3.7e-9), so taking a grant back is exact: equip, unequip, equip... never drifts (with plain floats a value
  moved by up to 3e-5 of itself over 1000 cycles). A slot holds about +-8.6e9 and saturates there (what a slot can
  represent, not a rule). A whole-number grant (a `sint32` program) moves the value by the whole delta it can keep.
- A grant ending for an entity whose values were cleared meanwhile (a player who left, a closed world) takes nothing
  back, so a late unequip never leaves a negative value behind, also not for the next player under that entity.

A data file (`blocks/*.json`) is read before mod code runs, so it may name an attribute its mod's code defines later:
the ids come from the key alone. A key that no loaded mod has defined about 20 s after the first step is logged once
("blocks: a data file names the mod attribute ..., which no loaded mod defines"): it grants nothing. Until the code
defines it, such a key counts as a fractional attribute (a `Points` one takes whole numbers from code only).

### Granting it
Everything that grants the game's attributes grants a mod attribute, through the game's own `applyAttributeValue` /
`revertApplyAttributeValue` pair:

| Source | How |
|---|---|
| A perk (gear enhancement), a status (buff, debuff, food), a talent, an affix | `Modifies = { [Stat.Of(attr)] = 0.1 }`; JSON `"modifies": { "mymod:spell-echo": 0.1 }` (`"mymod:spell-echo:base"` for a slot) |
| Kiln armour | `Bonus = { [EquipBonus.Of(attr)] = 0.15 }`; JSON `"bonus": { "mymod:spell-echo": 0.15 }`. The game's equipment program has no slot for a mod attribute, so Kiln runs a small program for the wearer while the piece is worn (the one that runs a weapon's `OnHit`): it applies the bonus when the piece is put on and takes it back when it is taken off (checked every 6 steps, about 0.25 s). The piece's rarity and enhancement slots do not change |
| The game's own items, skill nodes, buffs | game data that names the attribute by its GUID: the game's generic attribute perk (`937e39f4`, AttributeReference config `0x36f0ee47` = `attr.Guid`, value `0x0a0c87e7`) on an item's perk slot, a skill node's configs, a buff's impact values |
| Code | `attr.Add(player, 5)` (Adder), `attr.Set(player, 10)` (Base), on the server's tick thread: lasts while the entity is in the world |

Nothing is saved, as for the game's own attributes: when a world loads, the gear, perks, buffs and skills that grant a mod
attribute grant it again (a grant whose program still holds a delta from before is not taken from the new values). A value set from code is gone when the player leaves: keep an accumulating value in your mod's data
(`CharacterData`, `PlayerData`) and `Set` it again when the player joins.

### Defining again, hot reload, unload
- `Define` with the same name again (a hot reload, or new options) keeps the ids and every value; a new `Default`, `Min`,
  `Max` or formula applies to every entity's value at once (and is reported as a change). Defining it again unchanged
  costs nothing.
- When the defining mod unloads, its attributes leave `Attributes.Mods` and the panel, and lose their formula (the
  slots' value counts from then on); `FindMod` and the ids' names still know them. The values stay with the entities:
  the gear and buffs that granted them take them back as they end. A hot reload's `Define` takes them over again.

### Reading it
- `attr.Get(entity)` is the effective value (the default for an entity with none of its own). Any thread, never waits:
  also inside a combat hook on the game's job thread. `GetValues(entity)` adds the slots.
- **Server and host**: the live value.
- **Joined client**: the last value the server sent, for players (`Replicated`, the default): Kiln's channel
  `kiln:attributes` (not required: it never blocks a join) sends every player's changed values at most every 3rd step and every
  player's values to a client once it is in game. A client without the defining mod still gets the values, by id.
  Slots are not sent (`GetValues` on a joined client has the default slots and the server's value).
  The game's own programs on a joined client (its prediction) are not answered by Kiln: kiln.abilities attaches to the
  server world's natives, so there a mod attribute reads as the game reads an unknown one (0). Mod code on the client
  reads the server's value with `Get`.
  - Size: 12 bytes a value plus 3 a message; a batch over the channel's message limit (kiln.net `maxMessageBytes`, 256 KB
    by default, 1 KB at the least) goes as several messages. Only changed values are sent; the join snapshot has only
    values that differ from the default.
  - Security: only the server sends values (the message type is server-to-client: kiln.net drops it from a client, and
    a server ignores it), and `Add`/`Set` throw on a joined client, so no client can change a value. A client keeps
    players' values only (entities 1..1023), at most 65536, and forgets them when it leaves the server.
- `ModAttributeChangedEvent` (tick thread, the step after the change, once per entity, attribute and step; built only while
  someone subscribes): on the server every entity, on a joined client the players' values the server sent.

### Formulas
A formula makes the effective value from other attributes, a mod's or the game's:

```csharp
var ward = Attributes.Define("ward", new()
{
    Format = AttributeFormat.Points, Min = 0,
    Formula = (in AttributeFormulaInput i) => i.Value + 2 * i.Get(GameAttributes.Constitution),
});
```

- `i.Value` is the attribute's own slots (what gear, buffs and skills gave it); `i.Get(id)` another attribute of the same
  entity (a mod attribute's value, or the game's current value). The result is clamped to `Min`/`Max`.
- It runs on the server's tick thread, about five times a second (every 5th step), for every player and every entity holding
  values of the attribute, as the mod that defined it. Keep it short and allocation-free. A formula that throws is logged (5
  times) and the slots' value is used.

### What it does: effects
An attribute is a number; mods give it meaning in Kiln's hooks, each a few lines (server, on the game's thread):

| Effect | Hook |
|---|---|
| Damage: crits, bonus damage, "vs X", procs, by the weapon used | `Combat.OnDamageCalculated` (`DamageCalculation.Weapon`, `Ammunition`, `Source`) |
| More projectiles, spread (a mod's "multishot") | `Combat.OnRelease` |
| Mana and stamina cost | `Combat.OnCost` |
| Regeneration of health, stamina, mana | `Combat.OnRegen` |
| Cast speed of staffs and wands, draw speed of bows | `ActionSpeed.Set(player, ActionKind.Staff, 1 + haste)` (and `ActionKind.Wand`, `ActionKind.Bow`) from a `ModAttributeChangedEvent` handler: replicated to Kiln clients for their prediction |

See [combat.md](combat.md) for each hook. A haste attribute, end to end:

```csharp
var haste = Attributes.Define("haste", new() { Format = AttributeFormat.Share, Min = -0.5, Max = 2 });
Events.On<ModAttributeChangedEvent>(e =>
{
    if (e.Attribute != haste || !Players.IsPlayer(e.Entity)) return;
    ActionSpeed.Set(e.Entity, ActionKind.Staff, 1 + e.Value);
    ActionSpeed.Set(e.Entity, ActionKind.Wand, 1 + e.Value);
});
```

### Display
- **The Kiln Attributes panel** (Kiln clients): the game's Attributes screen draws a fixed set of rows from a fixed struct, so
  Kiln shows the local player's mod attributes in a panel in the game's look, docked beside the backpack and character slots
  (`Ui.Inventory.AddPanel`): each shown attribute's name, its value in its format, its description and mod on hover. Only
  while at least one shown mod attribute is defined. `Shown = false` leaves one out.
- **Item tooltips**: armour with `EquipBonus.Of` shows a line per bonus after its stats ("+15% Spell Echo"), on a Kiln
  client that has the mod (`Ui.Tooltip.AddLines`).
- **Perk tooltips**: a perk that modifies one attribute shows its value in front of its name; one that modifies several says
  them in its description, by the attribute's display name.

### How it works
The game cannot gain attributes from data: its registry is built once from one resource, and a hard-coded switch maps each
group to a component (the decision and its evidence: lane attr-custom's `SPIKE.md`). But every way the game grants or reads
an attribute from data goes through six impact natives (`applyAttributeValue`, `revertApplyAttributeValue`,
`changeAttributeValue`, `setAttribute`, `fetchAttribute`, `fetchOptionalAttribute`), and they hash the attribute's GUID when
they run (server `0x41550`, run under Wine with the game's own code). While at least one mod attribute is defined,
kiln.combat attaches a Before handler to each (kiln.abilities' `native_attach`, no code patched): a game attribute goes on to
the game's native untouched; a mod attribute is answered from Kiln's store with the game's semantics.

- Cost: no mod attribute defined, nothing (no attachment). Otherwise each of those natives' calls hashes 16 bytes and looks
  the id up once (lock-free); gear and buff changes are rare, and reads are one atomic load.
- A game without Kiln (a vanilla client's prediction, a server without the mod) answers a mod attribute "Ok, nothing applied":
  a perk or buff that names one never errors.
- Not reached (the game reads these without its natives): a `Scaled*ImpactConfig` whose source is a mod attribute, and
  `applyDamage`'s `damageScaleAttribute`.

### Native: kiln.combat.modattr v1
`native/core/abi/services/kiln_combat_modattr.h`, published by kiln-combat.dll: `define`, `get`, `slots`, `change`,
`set_effective`, `changes`, `entities`, `clear`, `status` (threads in the header). The rules and the store are
`native/services/combat/modattr_core.h` (host-tested), the glue `modattr.cpp`. It reads `keen::ImpactVariable` as kiln.types
reflects it and stays detached without it. Capability row `combat.mod_attributes`: available when the game's grant paths
reach mod attributes; code reads and writes work either way.

### Tests
- `native/services/combat/tests/modattr_test.sh`: the six natives' answers with the game's semantics, game ids passed on,
  the store, changes, clear and sweep, formulas, capacity (ASan+UBSan), and the handler on 8 threads with lock-free readers
  (TSan).
- `managed/tests/Kiln.Contract.Tests/ModAttributeTests.cs`, `managed/tests/Kiln.Blocks.Tests/ModAttributeBlockTests.cs`,
  `managed/tests/Kiln.Ui.Tests/ModAttributePanelTests.cs`.
- Not yet seen in a running game: a gear perk and a status granting a mod attribute on a dedicated server (the lab check:
  define one, equip, read `Get`, unequip, read again), the panel and the tooltip line on a client.
