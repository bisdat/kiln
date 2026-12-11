# The game's attributes: GameAttributes, Stat.Of, Player.Attribute and the Attributes screen

Every number the game keeps on a character is an attribute: health and its maximum, the six primaries, critical strike
chance, damage against the Hollow, sprint speed, the mana regeneration delay. The game has **307 of them in 59
groups**, and since 0.2.0-dev.32.37 Kiln names every one, lets a status, perk, talent or affix change any of them,
reads any of them on the server, and reads every row of the game's Attributes screen on any side.
Mods add attributes of their own too ([Mods' own attributes](#mods-own-attributes-since-020-dev3237), `Attributes.Define`):
the game's gear, buffs and skills grant them like the game's, and `AttributeId` names them.

| Layer | File |
|---|---|
| Catalog | `managed/Kiln.Api/GameAttributes.g.cs` (generated), `managed/Kiln.Api/AttributeId.cs` (`AttributeId`, `AttributeInfo`, `AttributeFormat`) |
| Changing | `managed/services/Kiln.Blocks/EffectParts.cs` (`Stat`, `Stat.Of`, `StatKind`) |
| Reading | `managed/services/Kiln.Players/PlayerAttributes.cs` (`Player.Attribute`, `AttributeValues`, `Player.Attributes`, `PlayerAttributeSheet`) |
| Native | service `kiln.attributes` in `kiln-combat.dll` (`native/core/abi/services/kiln_attributes.h`); `kiln.playerstate`'s `attributes_field` / `attributes_bytes` in `kiln-players.dll` |
| Generator | `tools/typegen/attributes.py`, its snapshot `tools/typegen/data/attributes.json` |
| Mods' own | `managed/services/Kiln.Combat/ModAttributes.cs` (`Attributes.Define`, `ModAttribute`), service `kiln.combat.modattr` (`native/core/abi/services/kiln_combat_modattr.h`, `native/services/combat/modattr_core.h`) |
| Evidence | `dev32/out/attr-research/` (catalog.md, magic-melee.md, ranged.md); `docs/re/combat.md` "Attributes" |

## What an attribute is

- **One registry.** `keen::AttributeContainerResource` holds every attribute: a u32 id, a debug name
  (`CritChance_Adder_Melee`), a value type (`sint32`, `uint32` or `float32`) and, for 66 of them, a formula. They
  come in groups; each group is one ECS component on the entity (`keen::ecs::CritChance` holds `CritChance`,
  `CritChance_Base`, `CritChance_Multiplier`, `CritChance_Adder`, `CritChance_Max` and the per-weapon adders).
- **The id is FNV-1a-32 of a GUID's 16 bytes**, as for items and buffs. Only 165 attributes have a GUID anywhere in
  the game's data. That is no limit: the game's six attribute natives (`applyAttributeValue`, its revert,
  `changeAttributeValue`, `setAttribute`, `fetchAttribute`, `fetchOptionalAttribute`) hash the 16 bytes they are given
  with a pure FNV-1a (server 27235125 `0x41550`, client 27234833 `0x2259f0`) and go on with the id alone. So any 16
  bytes with the right hash name the attribute, and Kiln ships a **stand-in GUID** for the other 142. Lab-checked on a
  27235125 server (`mods/tests/attributes-test`): a status naming `Movement_Walk` and `Movement_SwimRun` by stand-ins
  moves each by exactly its amount and takes it back when it ends, as one naming attributes by the game's own GUIDs does.
- **Stand-ins are stable and never a game GUID.** A stand-in is made from the id alone (twelve fixed bytes, then the four
  that give the hash; `AttributeInfo.GuidIsStandIn` says which), so every build and every machine makes the same one. Its
  version nibble is 0 and its variant bits are cleared, and every GUID in the game's data is a version-4 GUID, so a
  stand-in can never be one of the game's. When a later build's data names one of these attributes by a GUID of its own,
  `extract --scan-guids` takes the game's GUID into the catalog; the stand-in keeps working all the same (it hashes to
  the same id), so mods built against it and blocks that saved it need no change.
- **The effective value is a slot.** A modifier changes one slot (`_Base`, `_Adder`, `_Multiplier`), the game re-runs
  the group's formulas, and the slot a formula writes is the effective value:
  `CritChance = Clamp(CritChance_Base × CritChance_Multiplier + CritChance_Adder, 0, CritChance_Max)` (the player's
  `CritChance_Max` is 0.75). Gear, skills, buffs, food and the Flame level are all in it.
- **Four groups are not on players**: `ThreatBonus`, `Durability`, `Fuel` and **`ManaRechargeMod`**. A modifier of them
  does nothing on a player. In particular a "% mana regeneration" modifier (ManaRechargeMod) has **no effect on
  players**: the game's mana regeneration reads it as optional and finds none. Raise `Stat.ManaRegen`
  (`Mana_Recharge`, points) or shorten `Stat.ManaRegenDelay` instead. `AttributeInfo.OnPlayer` says which.

## The catalog: `GameAttributes` and `AttributeId`

```csharp
AttributeId crit = GameAttributes.CritChance_Adder_Melee;     // every attribute by its debug name
uint id = GameAttributes.Ids.CritChance_Adder_Melee;           // 0xaca624c1, a constant (switch cases)
string guid = GameAttributes.Guids.CritChance_Adder_Melee;     // its GUID (a stand-in for the 142 without one)
AttributeId cost = AttributeId.Parse("ManaCostMod");           // a debug name, "0x8d19048a" or a GUID
AttributeId heal = new Guid("a45270b3-b791-4dd7-906c-d75ca03f3689");  // hashed as the game hashes it

Log.Info($"{crit.DisplayName}: {crit.Info!.Format}, group {crit.Info.Group}");   // "Melee Critical Strike Chance: Percent, group CritChance"
foreach (var a in GameAttributes.All.Where(x => x.OnClient)) Log.Info(a.ToString());
```

- `AttributeId` converts from a `uint` and from a `Guid`, and to a `uint`, like `BuffId`. `default` is `None`.
- `DisplayName` is never null: the Attributes screen's label where the game has one (its own text in the game's
  language on a game client, English from the catalog otherwise), else a name Kiln gives it ("Maximum Stamina Bonus",
  "Strength (Flame Blessed)"), else one made from the debug name. An id the catalog does not know (a newer game build)
  is "Attribute 1a2b3c4d" and still works by id.
- `AttributeInfo` (`id.Info`, `GameAttributes.Find`, `GameAttributes.All`, `GameAttributes.InGroup("CritChance")`) has
  the group and slot, the value type, the format, the GUID and whether it is a stand-in, the default on a fresh player,
  the game's formula as text, and `ScreenField`: the `NetworkPlayerAttributes` field that shows it (`OnClient`).
- `AttributeFormat` says what the number means and how the screen shows it; `DisplayValue(x)` formats one:

| Format | Meaning | Example |
|---|---|---|
| `Points` | whole points | 120 → "120" |
| `Share` | added to a multiplier (an `_Adder`) | 0.1 → "+10%" |
| `Multiplier` | a factor around 1 | 1.25 → "+25%", 0.9 → "-10%" |
| `Percent` | a chance or share shown as a percentage | 0.05 → "5%" |
| `Susceptibility` | damage taken as a factor (the resistances) | 0.8 → "20%" |
| `Milliseconds` | the regeneration delays | 500 → "0.5 s" |
| `Seconds` | time in the Shroud, oxygen, revive, wet duration | 240 → "4:00 min" |
| `MetersPerSecond` | movement speeds | 8 → "8 m/s" |
| `Number` | anything else | 0.85 → "0.85" |

## Changing an attribute: `Stat.Of` and the premades

A status, perk, talent or affix changes stats through the game's own apply and revert, so the changes stack and undo
exactly like gear and buffs. Since 0.2.0-dev.32.37 every attribute can be one:

```csharp
var swift = Blocks.Define("swift", new StatusBlock
{
    Name = "Swift", Seconds = 30,
    Modifies =
    {
        [Stat.Of(GameAttributes.Movement_SwimRun)] = 1.0,      // +1 m/s swimming (no premade, no GUID in the game's data)
        [Stat.ManaCost] = -0.2,                                // spells 20% cheaper
        [Stat.DamageVsHollow] = 0.15,                          // 15% more damage against the Hollow
        [Stat.Of(GameAttributes.Stamina_RechargeTimeout)] = -200,  // stamina regenerates 0.2 s sooner (whole ms)
    },
});
```

- A stat's tooltip text follows its attribute: `stat.DisplayName` is the attribute's name for `Stat.Of` and the premades
  added in 0.2.0-dev.32.37 ("Melee Critical Strike Chance"; the older premades keep their key's words, "Move Speed"), and
  `stat.DisplayChange(value)` writes a change in the attribute's unit: "+5", "+10%", "+0.8 m/s", "-0.2 s", "+0.1". Perk
  and affix tooltips use both.
- `Stat.Of(id)` picks the kind from the attribute: `StatKind.Resist` for a DamageSusceptibility attribute (the game
  subtracts, so 0.25 is a quarter less damage), `StatKind.Points` for an integer one (whole numbers), else
  `StatKind.Share` (a number added: 0.1 is 10% for a multiplier, 0.1 m/s for a speed). `Stat.Of(id, kind)` picks
  another. Where a premade names the same attribute and kind, `Of` answers the premade.
- **JSON**: a premade's key (`"mana-cost"`), an attribute's debug name as `GameAttributes` spells it
  (`"Movement_SwimRun"`; `"Movement_SwimRun:points"` picks the kind; Kiln reads any case, `kiln lint` wants the
  catalog's spelling), its id (`"0xa4a22d69"`) or a GUID (a share, as before).
  `"modifies": { "Movement_SwimRun": 1.0, "damage-vs-hollow": 0.15 }`.
- Which slot to change: an `_Adder` or a root without a formula adds to what the game shows; a `_Base` changes the
  base the multiplier scales; a `_Multiplier` scales it. A slot with a formula (`AttributeInfo.Formula`: `Strength`,
  `CritChance`, `Health_Max`) is recomputed from its inputs after every change, so a modifier of it is lost: change an
  input. Slots a game program rewrites every step (`Health_Max_Base`, the `*_Flame_Base` primaries,
  `ArmorPoints_*_Base`) are overwritten too: change their `_Adder` instead. Kiln refuses neither (mechanism, not policy).

The premades added in 0.2.0-dev.32.37 (all `Share` unless marked):

| Premade (JSON key) | Attribute | Value |
|---|---|---|
| `ManaCost` (`mana-cost`) | ManaCostMod | -0.1 makes spells 10% cheaper (`int(cost × ManaCostMod)`) |
| `ManaRegenDelay`, `HealthRegenDelay`, `StaminaRegenDelay` (`*-regen-delay`) | `*_RechargeTimeout` | whole milliseconds (Points); the player's are 500 |
| `SpellChargeTime` (`spell-charge-time`) | RangedCombat_Spell_ChargeDurationMod | -0.2 charges 20% faster |
| `DrawTime` (`draw-time`) | RangedCombat_Arrow_ChargeDurationMod | -0.2 draws a bow 20% faster (no game source changes it) |
| `CritChanceMelee`, `CritChanceRanged`, `CritChanceMagic` | CritChance_Adder_Melee / _Ranged / _Magic | 0.05 is 5 points, added after the 75% cap for hits of that kind |
| `CritDamageBonus` (`crit-damage-bonus`) | CritDamageMod_Adder | 0.1 is 10 points on the base 150% (`CritDamage` is the base) |
| `Stagger`, `StaggerMelee`, `StaggerRanged`, `StaggerMagic` | StaminaDamageMod (+ `_Melee`, `_Range`, `_Magic`) | 0.1 is 10% more damage to the enemy's stamina (its poise) |
| `StaffDamage`, `WandDamage`, `BowDamage`, `DaggerDamage`, `OneHandedDamage`, `TwoHandedDamage`, `GreatswordDamage`, `UnarmedDamage`, `ThrowingDamage` | WeaponCategoryDamageMod_* | 0.1 is 10% more with that weapon class |
| `SkillshotDamage`, `BackstabDamage`, `SneakDamage`, `MercilessDamage` | DamageModSkillShot / Backstab / Sneak / Merciless `_Adder` | added to the game's base factor (sneak 1000%, merciless 600%) |
| `DamageVsMagical`, `DamageVsMelee`, `DamageVsRanged`, `DamageVsFlying`, `DamageVsHollow`, `DamageVsDrak`, `DamageVsFell`, `DamageVsVukah`, `DamageVsScavenger`, `DamageVsWildlife`, `DamageVsAncients` | DamageModAgainst_* | 0.1 is 10% more against that enemy family |
| `SprintSpeedMetersPerSecond` (`sprint-speed-mps`) | Movement_Sprint | metres per second: 0.8 is about 10% of the player's 8 m/s |
| `ParryPower` (`parry-power`) | ParryProficiency_Multiplier | 0.1 is 10% more parry power |
| `ParryBase` (`parry-base`) | ParryProficiency_Base | a flat amount on the weapon's own 0.7 to 1.2 |

### Two premades that said the wrong thing

- **`Stat.SprintSpeed` adds metres per second, not a share.** It names `Movement_Sprint`, whose player default is 8.0
  m/s, and Kiln adds the value: 0.1 is 0.1 m/s, about 1%. It keeps doing exactly that (mods rely on it), but it is now
  `[Obsolete]`: use `Stat.SprintSpeedMetersPerSecond` (the same effect, named for it), or `Stat.MoveSpeed` for a share
  of all movement. `"sprint-speed"` still reads in JSON.
- **`Stat.Parry` adds a flat amount to the parry base**, not a share: weapons and shields put 0.7 to 1.2 there. It keeps
  its behaviour and is `[Obsolete]`: use `Stat.ParryBase` for the same, or `Stat.ParryPower` (the Power Parry skill's
  multiplier) for "10% more parry". `"parry"` still reads in JSON.

## Reading an attribute: `Player.Attribute`

```csharp
// the server world's thread (a dedicated server or a host)
var crit = player.Attribute(GameAttributes.CritChance);          // AttributeValue?: the effective value, after formulas
Log.Info($"{crit}");                                              // "Critical Strike Chance: 12%"
var poise = AttributeValues.Read(creature, GameAttributes.Stamina)?.Value;   // creatures too
var many = AttributeValues.ReadMany(player.Entity, [GameAttributes.Strength, GameAttributes.Strength_Flame_Base]);
```

- `kiln.attributes` finds the id's group and slot in an index it builds once from the game's attribute resource and
  checks against the game's registry (its AttrFind; an id the index lacks asks AttrFind), then reads the slot of the
  entity's component. Every attribute works, on players and creatures alike. A read costs a binary search and one
  component lookup, with no allocation; `ReadMany` looks each group's component up once per call, and its
  `ReadMany(entity, ids, into)` form fills a span of yours without allocating.
- The entity is looked up at the call: a despawned entity reads null; an id the game has given to a new entity reads that
  one (as every entity-id read does), so keep a `Player`, not an id, across ticks.
- Null when the entity does not carry the attribute's group (a creature without mana; on players the four groups
  above), and **always null on a joined client**: the game keeps attribute components on the server and sends a client
  only the Attributes screen's copy. Read `player.Attributes()` there.
- The server world's thread: `Context.Tick` and the handlers it runs; elsewhere it throws. An id the game's registry does
  not know throws `ArgumentException`. `AttributeValues.Available` / `Status` say whether reads work here.

## Reading the Attributes screen: `Player.Attributes`

```csharp
var sheet = player.Attributes();                       // PlayerAttributeSheet?: every row, any side
Log.Info($"{sheet!.CritChanceMelee}");                 // "Melee Critical Strike Chance: 6%"
double armour = sheet.PhysicalArmor.Value;             // the number, in game units
foreach (var row in sheet.RowsOf(AttributeTab.Damage)) Log.Info($"{row.Label} {row.DisplayValue}");
var raw = sheet.Field("healthReg");                    // any field of the component, as the game stores it
```

The game's program `network_player_attributes` fills `keen::ecs::NetworkPlayerAttributes` (256 bytes, 118 fields)
from the player's attribute components once a step, and the game sends it to every client: **it is the Attributes
screen's data, the same on every side, and on a joined client it is all there is**. Kiln reads the field layout from
the running game's reflection (so a build that moves a field still decodes) and undoes the game's encodings:
percentages sent as hundredths (`u16 round(clamp(x, 0, 655) × 100)`), vitals and armour clamped to 0..65535, primaries
to a byte, regeneration as `X_Recharge × XRechargeMod`, armour as `round(points × Armor_<kind>_Mod)`.

Each row is an `AttributeRow`: `Key` (the property's name), `Label` (never null: the attribute's display name),
`Value` (game units), `DisplayValue` (as the screen shows it), `Format`, `Attribute`, `Field`, `Tab` and `IsKnown`.

| Tab | Rows |
|---|---|
| Overview (the left panel) | `Level`, `Experience`, `ExperienceRequired`, `Health`/`HealthMax`, `Mana`/`ManaMax`, `Stamina`/`StaminaMax`, `MeleeDamage`, `RangedDamage`, `MagicDamage`, `Oxygen`/`OxygenMax`/`OxygenMaxReduction`, `PassageLevel`, `ShroudTime`/`ShroudTimeMax`/`ShroudTimeReduction`, `BodyHeat`/`BodyHeatMax`, `SpecialAbility`/`SpecialAbilityMax` |
| Basics | `Constitution`, `Spirit`, `Endurance`, `Strength`, `Dexterity`, `Intelligence`, `HealthRegen`/`Delay`, `ManaRegen`/`Delay`, `StaminaRegen`/`Delay`, `BodyHeatRegen`/`Delay`, `Healing`, `ReviveDuration`, `ReviveHealing`, `FrostBuildUp`, `FrostResistance`, `FrostResistanceDuration`, `WetDurationReduction`, `NormalSpeed`, `SprintSpeed`, `SneakSpeed`, `SwimSpeed`, `Comfort`, `ManaCost` |
| Damage | `CritDamage`, `CritChance`, `CritChanceMelee`/`Magic`/`Ranged`, `SneakDamage`, `MercilessDamage`, `BackstabDamage`, `SkillshotDamage`, `Damage`, `DamageVsMagical`/`Melee`/`Ranged`/`Flying`/`Hollow`/`Drak`/`Fell`/`Scavenger`/`Vukah`/`Wildlife`/`Ancients`, `OneHandedDamage`, `TwoHandedDamage`, `GreatswordDamage`, `StaffDamage`, `WandDamage`, `BowDamage`, `DaggerDamage`, `ThrowingDamage`, `UnarmedDamage`, `BluntDamage`, `CuttingDamage`, `PiercingDamage`, `FireDamage`, `IceDamage`, `ShockDamage`, `ShroudDamage` |
| Protection | `Block`, `ParryPower`, `PhysicalArmor`, `PhysicalResistance`, `CuttingArmor`/`PiercingArmor`/`BluntArmor` and their `*Resistance`, `MagicalArmor`, `MagicalResistance`, `FireArmor`/`IceArmor`/`ShockArmor`/`ShroudArmor` and their `*Resistance`, `PoisonResistance`, `PhysicalBlowthrough`, `MagicalBlowthrough` |
| Other (no row on the screen) | `LifeLeech`, `ManaLeech`, `StaminaLeech` (the game never fills them: always 0), `ReviveState`, `ReviveTime`, `ReviveTimeLeft` |

Rows the screen computes itself, outside `NetworkPlayerAttributes`. Their formulas were read in the game client's code
(27234833; `dev32/out/attr-core/evidence/screen-rows-re.md` has the addresses), and Kiln computes them the same way:

| Row | The game's formula | Kiln |
|---|---|---|
| Frost Build-Up | `1 - bodyHeat / bodyHeatMax`; 1 (100%) when the maximum is 0 | every side |
| Frost Resistance Duration | `((freezingResistance + 1) × freezeDurationFactor - freezeDurationOffset) × playerBodyHeatFactor × bodyHeat / bodyHeatMax`, whole seconds (the balancing table's 95 and 75: resistance 0 lasts 20 s, 1 lasts 115 s, 2 lasts 210 s) | every side; `playerBodyHeatFactor` is the world's setting on the server and a host, 1 (the game's presets) on a joined client. Like the screen it scales by the share of body heat left, which is the real time to hypothermia only at the base maximum (10000) |
| Passage Level (the Shroud level you can enter) | the world's Flame level (`NetworkServerProgress.level`) | the server and a host; **unknown on a joined client** (Kiln has no lookup of the client's copy yet: `WorldProgress` is server-side too) |
| Block | the equipped shield's item level and block quality through the balancing table | Kiln reads the `Block` attribute (what gear and perks add) on the server and a host, so the number can differ from the screen's; **unknown on a joined client** |
| The per-source breakdown (Intrinsic, Equipment, Food, Flame, ...) | rebuilt by the client from items, buffs and skills | **not provided**; on the server the primaries' Flame part is `GameAttributes.Strength_Flame_Base` etc. through `Player.Attribute` |

`player.Attributes()` runs on the world's thread (the tick thread on a server or host, the main thread on a joined
client) and returns an immutable sheet that any thread can read. It allocates one small sheet per call; Kiln reads
nothing per tick for it.

## Sides and threads

| What | Server and host | Joined client | Thread |
|---|---|---|---|
| `GameAttributes`, `AttributeId`, `AttributeInfo` | yes | yes | any |
| `Stat.Of` in blocks | the effect runs on the server | Kiln clients get the blocks | build time |
| `Player.Attribute`, `AttributeValues.Read` | every attribute of every entity | null | server world's thread |
| `Player.Attributes` | the server's own component | the copy the server sent (one step behind) | the world's thread |

## For native code

`kiln.attributes` v1 (`kiln_attributes.h`, in `kiln-combat.dll`): `status`, `read(entity, id, KilnAttributeRead*)` and
`read_many`. A read gives the group root, slot, value type, the raw four bytes and the value as a double. The server
world's thread; `KILN_ERR_UNAVAILABLE` on a joined client and until the first server world has read the groups.

`kiln.playerstate` (since 0.2.0-dev.32.37, check `header.size`): `attributes_field(index, KilnPlayerAttributeField*)`
lists the component's leaf fields from the game's reflection (dotted names, offset, width, reflected kind), and
`attributes_bytes(entity, out, capacity, &bytes, &world)` copies the component (threads as `scan`).

## The lab

`mods/tests/attributes-test/run.sh <lab> <out>` (from the worktree root, `KILN_OUT` holding a build with the mods
`labbot-test` and `attributes-test`) starts a lab server with one bot player and checks, on the real game: kiln.attributes
reads all 307 attributes (one by one and in one `ReadMany` call, which agree), `Player.Attribute` and `Player.Attributes`
agree row by row, the four groups players lack read null, Passage Level is the world's Flame level, Frost Build-Up and
Frost Resistance Duration follow the game's formulas, and a status's `Modifies` by stand-in and by game GUIDs apply and
revert exactly, with the screen's copy following.

## A new game build

```
python3 tools/typegen/attributes.py check --game <client install>       # exit 1: the catalog needs a new extract
python3 tools/typegen/attributes.py extract --game <client install>     # [--scan-guids] for GUIDs of new attributes
python3 tools/typegen/attributes.py emit                                # writes managed/Kiln.Api/GameAttributes.g.cs
python3 -m unittest discover -s tools/typegen/tests -p 'test_attributes.py'
```

`check` compares the game's registry with the snapshot (new, gone, moved or retyped attributes) and that every
`NetworkPlayerAttributes` field Kiln decodes still exists. `extract` reads the install read-only; GUIDs already known
carry over, `--scan-guids` scans the resource stream for new ones (minutes), and the rest get stand-ins. The curated
part (screen fields, Kiln's names, the format rules) is in `attributes.py`. At run time nothing depends on the snapshot
being current: reads go through the running game's registry and reflection, and an unknown id still works by number.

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
if (Capabilities.Is("combat.damage_calc"))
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
- The key is `<your mod's id>:<name>` (`"mymod:spell-echo"`; Kiln's own: `"kiln:..."`, such as `"kiln:healing-received"`,
  `Attributes.HealingReceived`, which Kiln applies to heals: [combat.md](combat.md#healing-received-since-020-dev3237)), so two mods never clash. A name is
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
    if (e.Attribute != haste || !e.Entity.IsPlayer) return;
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
