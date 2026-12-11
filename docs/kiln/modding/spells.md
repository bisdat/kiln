# Spells

A spell in Enshrouded is an item: the staff's ammunition. The spell item names the cast the staff plays, the projectile it
launches, its mana cost, charge time, damage, perks, rarity and level. Kiln makes spells the same way, as data the game
already knows how to use, so tooltips, perks, rarity upgrades, eternal spells, attributes and vanilla clients' views of the
item work as they do for the game's own spells.

This page covers:
- [what a spell is made of](#what-a-spell-is-made-of) and the registry links between the parts;
- [the spell builder](#the-spell-builder): `Spells.Define` in C# and the `spells` section of `blocks/*.json`, one definition that
  makes all the parts;
- [spells like a game spell](#a-spell-like-a-game-spell);
- [eternal spells](#eternal-spells);
- [cooldowns](#cooldowns), [VFX and tint](#vfx-and-tint), [events](#events), [multiplayer](#in-multiplayer) and
  [known limits](#known-limits).

Since 0.2.0-dev.32.37. The blocks themselves (effects, statuses, deliveries) are in [blocks.md](blocks.md).

## What a spell is made of

| Part | Registry | Read |
|---|---|---|
| the spell item: name, level, rarity, perks, mana cost, charge time, damage kinds, stack of charges | [items](registries/items.md) | at each cast |
| its cast: the timed sequence the staff plays (charge, release, cost, sounds) | [abilities](registries/abilities.md), linked by `items.ability` | at each cast |
| what it launches: a projectile or an area template | [impacts](registries/impacts.md), linked by `items.placedTemplate` | at each release |
| what the hit applies: the explosion's damage and status | the template's program; `items.debuff` / `items.debuffDuration` for the game's programs | at each hit |

A cast starts on both sides: the server runs the staff's state machine for every player, and the casting player's own game runs
the same machine on its own copy of the data to predict the cast (charge time, cast, cost). What each side reads at the start is
in [docs/re/abilities.md](../../re/abilities.md) and the lane notes.

The links are registry fields, so a data pack can build a spell from parts without code:

```jsonc
// add
{ "registry": "impacts", "entry": "add", "id": "my-mod:lance-bolt", "like": "game:projectile_player_staff_icebolt_1", "fields": { "lifetime": 2 } },
{ "registry": "abilities", "entry": "add", "id": "my-mod:lance-cast", "like": "game:attack_player_staff_fixedanim_icebolt_fast", "fields": { "timing.release": 0.3 } },
{ "registry": "items", "entry": "add", "id": "my-mod:lance", "like": "game:ammo_t1_spell_ice_bolt_lvl5", "fields": { "manaCost": 12 } }
// alter
{ "registry": "items", "select": "my-mod:lance", "field": "placedTemplate", "op": "my-mod:lance-bolt" },
{ "registry": "items", "select": "my-mod:lance", "field": "ability", "op": "my-mod:lance-cast" }
```

A reference to an entry that does not exist, or that another edit refused, refuses the edit with the cause. Reverting puts the
game's references back. Field details: [items registry](registries/items.md).

## The spell builder

One definition makes the spell item, its cast, the projectile it launches and the program of what it does, and optionally its
eternal twin. In C#:

```csharp
var ember = Spells.Define("ember", new SpellBlock
{
    Name = "Ember", Level = 10,
    Cast = new CastBlock { ManaCost = 12, Animation = CastAnimation.Lob, ChargeSeconds = 1.5 },
    Delivery = new ProjectileBlock
    {
        Look = ProjectileLook.Fireball, Gravity = 0.5f,
        OnImpact = [new EffectBlock { Area = new AreaBlock { Radius = 3, Effects = [new EffectBlock { Damage = Damage.Fire(30) }] } }],
    },
    Perks = ["Perk_Mana_Cost_Mod_5"],
    Bonus = new Dictionary<EquipBonus, double> { [EquipBonus.MagicDamage] = 0.05 },
    Recipe = new RecipeBlock { Makes = 20, Needs = { ["Material_T1_Twigs"] = 2 } },
    Eternal = new EternalSpell { Level = 45, ManaCost = 20 },  // the starter eternal's five perks, legendary
});
// ember.Id: the spell's item id; ember.Eternal.Id: its twin's (ember.Eternal.RegistryId is "<mod>:ember-eternal")
```

The same in `blocks/*.json`:

```json
{
  "format": 1,
  "spells": {
    "ember": {
      "name": "Ember", "level": 10,
      "cast": { "manaCost": 12, "animation": "lob", "chargeSeconds": 1.5 },
      "delivery": { "type": "projectile", "look": "fireball", "gravity": 0.5,
                    "onImpact": [ { "area": { "radius": 3, "effects": [ { "damage": { "fire": 30 } } ] } } ] },
      "perks": [ "Perk_Mana_Cost_Mod_5" ],
      "bonus": { "magic-damage": 0.05 },
      "recipe": { "makes": 20, "needs": { "Material_T1_Twigs": 2 } },
      "eternal": { "level": 45, "manaCost": 20 }
    }
  }
}
```

`Spells.Define` is `Blocks.Define` with a `SpellBlock`; both return a `SpellHandle` (its `Eternal` names the twin's item).

| Field | What it does |
|---|---|
| `Name`, `Description` | what players read on the item |
| `Cast` | `ManaCost`, `StaminaCost`, `Charges` (0: never used up), `Animation` (the cast: `fast-bolt`, `lob`, or a moved one), `ReleaseAt`, `ChargeSeconds` (the Charge Time), `Vfx` on the hand |
| `Delivery` | how it gets there and what it does: a projectile, a zone, a beam, a summon... ([blocks.md](blocks.md)); `game` keeps a game spell's own (below) |
| `OnCast` | effects on the caster as it leaves the staff |
| `Level`, `MaxCharges`, `Recipe` | its item level (its power follows from the main damage), its stack, how it is crafted |
| `Like` | the game spell it starts from ([below](#a-spell-like-a-game-spell)) |
| `Damage` | the damage kinds of a `Like` spell that keeps its game delivery |
| `Rarity`, `Perks` | its rarity and enhancement slots, as a weapon's: game perks by name or GUID, a `PerkBlock` of the mod, `none` |
| `Bonus` | what having it equipped adds (`EquipBonus`), with the game's tooltip row |
| `Eternal` | its eternal twin ([below](#eternal-spells)) |
| `Tweak` | game fields the block does not cover, on the item |

## A spell like a game spell

`Like` starts from one of the game's spell items: its cast, what it launches, its look in the hand and its tooltip rows come
with it. What the block says replaces those parts.

- `"delivery": { "type": "game" }` (C# `GameDelivery.Keep`) keeps the game spell's own projectile, beam or meteor with its own hit;
  `Damage` gives its damage kinds (the power follows from `Level`). This is how a Shroud Beam or a Meteor of the mod's own is made
  today, with the game's channel and meteor behaviour.
- A delivery of Kiln's launches Kiln's projectile from the game spell's cast.
- Without `Cast.Animation` the game spell's cast plays, and without `Cast.ChargeSeconds` its charge time stays. `ReleaseAt`, a cast
  VFX, `Charges = 0` and moves need an animation Kiln knows (`fast-bolt`, `lob`): a game spell's own cast is not retimed.
- Its tooltip rows stay, each following its config (the mana cost row follows `ManaCost`); a bonus adds its row.
- The Shroud Beam and Shroud Meteor cost Time in the Shroud (-240 s, the item's `bonus.shroudTime`). A fire or ice copy keeps
  that cost unless it says otherwise: `"bonus": { "shroud-time": 0 }` (C# `[EquipBonus.ShroudTime] = 0`), or the registry field
  `items.bonus.shroudTime` set to 0.

```json
"shroud-lance": {
  "name": "Shroud Lance", "like": "Ammo_T5_Spell_Fog_Beam_Channel_lvl30", "level": 30,
  "cast": { "manaCost": 8 }, "delivery": { "type": "game" }, "damage": { "shroud": 40 },
  "eternal": { "like": "Ammo_T7_Spell_Fog_Beam_Channel_lvl45_Eternal", "manaCost": 12 }
}
```

## Eternal spells

The game ships every spell twice: the ammunition spell, where a cast uses a charge, and the eternal spell, which is never used
up, has an item of its own (so rolled attributes, rarity upgrades and unlocked perks stay with it), one level and stronger
numbers. `Eternal` makes the twin `<name>-eternal` from one definition:

- It starts from a game eternal (`Eternal.Like`, default `Ammo_T7_Spell_Fire_Ball_lvl45_Eternal`): that item brings the item of
  its own and the flags of an eternal. A twin of a spell that keeps a game spell's cast or delivery must name the game's eternal
  of that kind (`Ammo_T7_Spell_Fog_Beam_Channel_lvl45_Eternal` for a beam), whose cast and delivery it keeps.
- It casts what the spell casts: the spell's cast and what it launches, with the twin's `ManaCost`, `Damage` (at its own level),
  `Bonus`, `Perks`, `Rarity` (default legendary) and `Level` (default the spell's). Its stack is one.
- `Perks`: the game unlocks them with upgrades, as on its own eternals; null keeps the starter's five. A rarity below legendary
  leaves rarity steps for players (an anvil, a [`RarityUpgradeBlock`](item-blocks.md)): give that many perk slots.
- `Recipe`: default the game's rule for its eternals, 20 of the spell at the spell's recipe's station (none without one).

## Cooldowns

The game has no cooldown of its own for a player's spell: its "cooldowns" are a cast's timing and costs. Kiln can refuse a cast
on the server: today with `PlayerActionEvent.Cancel()` before the cast's cost event ([events.md](../events.md),
[player-state.md](../services/player-state.md)), and with the cancellable cast events below once they land. The casting player's game has
already predicted the cast's start, so it shows that start and then the server's stop. `SpellBlock` has no cooldown field yet:
it comes with the cast events.

## VFX and tint

A spell item carries no VFX of its own: the projectile's VFX is its template's, the cast's are its sequence's notifier events,
and the hit's are its explosion's. `ProjectileBlock.Vfx`, `CastBlock.Vfx` and an effect's `Vfx` set them ([vfx.md](vfx.md));
tint for projectile VFX and game VFX is the VFX API's (not yet).

## Events

Placeholder for the cast events (SpellCastStart, SpellCastReady, SpellCast, SpellImpact). Where a cast starts (the server and the
casting player's prediction both run the staff's state machine) is written up in [docs/re/abilities.md](../../re/abilities.md) and
the lane notes.

## In multiplayer

The spell, its cast and its projectile are new game data: a joined Kiln client gets them from the server and draws, predicts and
shows them as the server has them (`clients` at least `kiln`). A vanilla client cannot draw a new item or template. A spell's
registry links (`placedTemplate`, `ability`) reach Kiln clients through the content sync; the casting player's game predicts the
cast from its own copy, so a vanilla client of a server that edits a game spell's cast or charge time predicts the game's.

## Known limits

- Not yet seen in a real game: an eternal twin's affix roll and rarity upgrade, and a `Bonus` on a spell (it runs the game's
  equipment program, which a spell item does not run of its own: the stat may not reach the player).
- `items.debuff` matters only for programs that read it from the item (the game's explosions); a Kiln block's program applies the
  statuses its effects name.
- A game spell's own cast is not retimed (`ReleaseAt` needs a Kiln cast animation).
- Cooldowns: see above.
