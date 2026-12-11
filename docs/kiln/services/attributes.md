# The game's attributes: GameAttributes, Stat.Of, Player.Attribute and the Attributes screen

Every number the game keeps on a character is an attribute: health and its maximum, the six primaries, critical strike
chance, damage against the Hollow, sprint speed, the mana regeneration delay. The game has **307 of them in 59
groups**, and since 0.2.0-dev.32.37 Kiln names every one, lets a status, perk, talent or affix change any of them,
reads any of them on the server, and reads every row of the game's Attributes screen on any side.

| Layer | File |
|---|---|
| Catalog | `managed/Kiln.Api/GameAttributes.g.cs` (generated), `managed/Kiln.Api/AttributeId.cs` (`AttributeId`, `AttributeInfo`, `AttributeFormat`) |
| Changing | `managed/services/Kiln.Blocks/EffectParts.cs` (`Stat`, `Stat.Of`, `StatKind`) |
| Reading | `managed/services/Kiln.Players/PlayerAttributes.cs` (`Player.Attribute`, `AttributeValues`, `Player.Attributes`, `PlayerAttributeSheet`) |
| Native | service `kiln.attributes` in `kiln-combat.dll` (`native/core/abi/services/kiln_attributes.h`); `kiln.playerstate`'s `attributes_field` / `attributes_bytes` in `kiln-players.dll` |
| Generator | `tools/typegen/attributes.py`, its snapshot `tools/typegen/data/attributes.json` |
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
