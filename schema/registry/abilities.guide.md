## Edit it from a data pack

`abilities` is [kiln.gamedata](../../services/gamedata.md)'s sequence data under Kiln names: every action the game plays as a
timed sequence. An id is the name of the ability's first part in lower case (`game:attack_player_staff_fixedanim_fireball_fast`
is Fireball I's quick cast). Times are seconds from the ability's start. The existing fields name the first moments of each kind:

| Field | The moment |
|---|---|
| `timing.release` | the ability releases what it spawns (a projectile, a thrown item, a summon) |
| `timing.hit` | its first hit or area effect starts |
| `timing.cost` | it pays its cost (mana, stamina, a charge) |
| `timing.buff` | it applies its first buff |
| `timing.sound` | its first sound plays (a cast's whoosh, a swing's sound; abilities 0.1.1) |
| `timing.effect` | its first visual effect plays (a cast's flash at the hand; only clients show it; abilities 0.1.1) |
| `timing.shake` | it first shakes the camera (abilities 0.1.1) |
| `timing.noise` | it first makes a noise creatures can hear, which draws enemies (abilities 0.1.1) |

`length` (abilities 0.1.1) is how long the ability plays, in seconds: the next playback takes a change (one already playing keeps
its end), and a moment after the new end never comes. Since abilities 0.1.3 (0.2.0-dev.32.2) `timing.*` and `length` take any
duration the game's time type holds, 0 to 9223372036 seconds, as the event lists' times do (they were 0..600 seconds); a negative
time is refused.

- `"field": "timing.release", "op": 0.45`, or `{"mul": 0.8}`. Each field is the **first** such moment: every event of the same kind
  at that moment moves with it, except events with their own list time edit (below). Every other event stays: later moments of
  that kind, other kinds and animation events.
- An ability that has no such moment refuses the edit; a time after the ability ends never comes.
- Costs normally come from the item (`items.manaCost`, `items.staminaCost`); an event's own cost replaces that item's cost for
  that kind, and an ignore flag skips it altogether. The game has no cooldown for players beyond this timing.
- No raw paths and no entry remove. **Entry add** (0.2.0-dev.32, GameStart only): `{"registry": "abilities", "entry": "add", "id":
  "<mod>:<name>", "like": "game:<ability>"}` (C# `Abilities.AddLike`) is a kiln.gamedata sequence clone of the like ability; the
  fields given are its own. A sequence clone a mod makes through kiln.gamedata or an ability block is an entry of its mod too
  (`<mod>:<its name without "<mod>.">`), listed in registry.json's `added`, and other mods' edits reach it. The old `sequences`
  data-pack section (the game's own paths) keeps working; a registry edit is the later layer and wins (reported).

### Later events and what each does

Since 0.2.0-dev.32.2 (abilities 0.1.2), events of each kind are a list: `releases`, `hits`, `costs`, `buffs`, `sounds`, `effects`,
`shakes`, `noises`, `impulses`. Index 0 is the first event **of that kind** in the game's original order, not the first event of
any kind and not its position after a time edit. `hits[2].time` is the third hit, even after another hit moves. `hits[*].duration`
edits every existing hit's duration. Events have no registry ids of their own.

| List | Fields of each event |
|---|---|
| `releases` | `time`: when it spawns its projectile, thrown item or summon; `chance`, `count.min`, `count.max`, `consume`, `skill`, `forbiddenSkill` (abilities 0.1.4, below) |
| `hits` | `time`; `duration`: the spawned hit or area's lifetime (0 uses the impact's own `impacts.lifetime`) |
| `costs` | `time`; `ignore`: a set of cost kinds to skip; `stamina`, `mana`, `fuel`, `fuelCharges`, `specialAbility`: its own costs |
| `buffs` | `time`; `duration`: this application's own buff duration (0 uses the buff's or item's duration) |
| `sounds`, `effects`, `shakes`, `noises` | `time`: when that event happens |
| `impulses` | `time`; `duration`; `upright.x`, `.y`, `.z`; `oriented.x`, `.y`, `.z` |

These lists keep the ability's existing events: adding, removing or changing membership is refused, including `Clear` and
`AppendNew` through the generic C# list API. Use an indexed leaf or wildcard leaf edit, not a whole-list replacement that also
touches optional values you did not mean to change. A whole element or list may leave out (or null) a cost or buff duration an
event does not carry; giving one a value is refused.

An impulse moves the character itself (a lunge, a leap, the glider's updraft). Its vectors are approximately the push distance in
metres: `upright` follows the character's facing with y always up; `oriented` follows its whole orientation or the ability's aim.
The game spreads the push over `duration`, using at least 0.01 seconds whatever is set.

`costs[i].ignore` takes any of `"stamina"`, `"mana"`, `"fuel"`, `"fuelCharges"`, `"specialAbility"`, for example `"op": ["mana"]`.
An event's own cost is **instead of**, not added to, the item's cost of that kind; a negative cost gives it back. Only an event
already carrying an own cost or buff duration has that value: another reads null in the registry's generic view and refuses a
write to it. A write cannot create a missing config. For example, the glider's updraft skill carries its own mana cost of 100;
most cost events carry none and use the item instead.

### A release's chance, count, ammunition and skills

Since abilities 0.1.4 each release also has what decides whether and how much it spawns, read by the game at each release:

| Field | What it does |
|---|---|
| `chance` | 0 to 1: the chance it spawns at all, rolled once each time (`0.2`: one time in five; `1` always) |
| `count.min`, `count.max` | whole numbers, 0 to 255: how many it spawns when it spawns, picked anew each time from min to max; a max at or below min always gives min, `0` none |
| `consume` | `true`: each thing spawned uses up one of the item the ability spends (the arrow a bow shot fires, the item thrown); `false`: free |
| `skill` | a skills registry id: the character must have that node unlocked, or the release spawns nothing; `null`: no such condition. A character without a skill tree (a creature) never passes one |
| `forbiddenSkill` | a skills registry id: a character with that node unlocked never gets the release; `null`: none |

The skill conditions are checked first, then the chance, then the count. A skill id the world's skill tree does not have is refused
for that ability, and `null` clears a condition (`"op": {"set": null}`). A whole element of the list names only the members it holds: an older
`{"time": 0.8}` element keeps the release's chance, count, `consume` and skills.

**The bow's Multi Shot** is no attribute of the bow: it is releases of the arrow's shot, `game:attack_player_ranged_bow_shoot` (every
arrow's shot, so an edit reaches every bow and every player). At each moment the shot has one release per arrow kind, and the arrow
in use picks its own: regular arrows `releases[0]` (the shot itself), `[3]` and `[6]` (the two extra arrows, 0.2 each, needing Multi
Shot), `[9]` (0.25, needing Multi Shot Spread, free); special arrows `[1]`, `[4]`, `[7]`, `[10]` (the extra ones need Multi Shot
Trigger); eternal arrows `[2]`, `[5]`, `[8]`, `[11]` (none of them uses an arrow up). The first extra regular arrow on every shot,
for every player, without the skill and without using an arrow:

```json
{
  "format": 1,
  "registry": {
    "alter": [
      { "registry": "abilities", "select": { "id": "game:attack_player_ranged_bow_shoot" }, "field": "releases[3].chance", "op": 1 },
      { "registry": "abilities", "select": { "id": "game:attack_player_ranged_bow_shoot" }, "field": "releases[3].skill", "op": { "set": null } },
      { "registry": "abilities", "select": { "id": "game:attack_player_ranged_bow_shoot" }, "field": "releases[3].consume", "op": false }
    ]
  }
}
```

Raising `releases[0].count.max` instead makes the shot itself fire more arrows at once, each using an arrow up while `consume` is on.

### Mixing an event time with a first moment

A list time edit takes that event **out of** the matching `timing.*` moment, including when another mod made the list edit.
`releases[0].time` claims only that release; `releases[*].time` claims every release. A whole-element edit claims that element's
time, and a whole-list edit claims all its times. Editing only `costs[0].ignore`, a duration or an impulse vector does not claim
the event's time. A list edit Kiln refuses (one that adds or removes events, or gives an event a cost or buff duration it does
not carry) claims nothing.

`timing.release` then moves only the unclaimed releases at the **original first release moment**; it never jumps to a later
moment. Its read and relative operations use the first remaining event's time below the registry layer. If list edits claim
every event of the moment, the timing edit **waits**: it is not refused and stays applied, but writes nothing, reads null, and
registry.json says why (`every event of this moment is set by a list edit (<mod>)`). As soon as a claim ends (the list edit
is reverted or removed, or its mod unloads), the timing edit applies again in the same world, with no restart. The same rule
applies to hit, cost, buff, sound, effect, shake and noise moments. For example, with two releases originally at 0.65 s, setting
`releases[0].time` to 0.5 s and `timing.release` to 0.45 s leaves the first at 0.5 s and moves the second to 0.45 s, whichever
mod is applied first. That example crosses their order; see the multiplayer limitation below.

## Edit it from C#

```csharp
Kiln.Registry.Registries.For(context).Alter(stage =>
{
    var cast = stage.Abilities["game:attack_player_staff_fixedanim_fireball_fast"];
    cast.Timing.Release = TimeSpan.FromSeconds(0.45);      // the projectile leaves earlier...
    cast.Timing.Cost = TimeSpan.FromSeconds(0.45);         // ...and the mana is paid at the same moment
    if (cast.Releases.Count > 1)                         // an ability with a second release
        cast.Releases[1].Time = TimeSpan.FromSeconds(0.8);

    var updraft = stage.Abilities["game:movement_tool_hangglider_updraft_skill"];
    if (updraft.Impulses.Count > 0)
    {
        updraft.Impulses[0].Upright.Y = 30.0;             // a stronger upward push, in metres
        updraft.Impulses[0].Duration = TimeSpan.FromSeconds(2.25);
    }
    if (updraft.Costs.Count > 0)
        updraft.Costs[0].Ignore = Kiln.Registry.RegistryAbilityCostKinds.Mana;

    var shot = stage.Abilities["game:attack_player_ranged_bow_shoot"];  // the arrow's shot: every bow, every player
    if (shot.Releases.Count > 3)
    {
        shot.Releases[3].Chance = 1.0;     // the first extra regular arrow always flies...
        shot.Releases[3].Skill = null;     // ...with or without Multi Shot...
        shot.Releases[3].Consume = false;  // ...and uses no arrow up
    }
});
```

`stage.Abilities` is a `RegistryEntries<AbilityEntry>`. `Timing` has `Release`, `Hit`, `Cost`, `Buff`, `Sound`, `Effect`, `Shake`,
`Noise`; `Length` and all event times and durations are `TimeSpan`s. The event lists are typed `RegistryEntryList<T>`s:
`Impulses[i].Upright.Y` is a `double`, `Costs[i].Ignore` is `RegistryAbilityCostKinds`, and the own cost amounts are `int`s.
A release's `Chance` is a `double`, `Count.Min` and `Count.Max` are `int`s, `Consume` a `bool`, and `Skill` and `ForbiddenSkill`
are `RegistryId?` (skills registry ids; `null` is none).
The existing [SpellRegistry sample](../../../../mods/samples/SpellRegistry/SpellRegistryMod.cs) shows the first-moment API.

## Views

`RegistryViews.Find("abilities")` is the stable view; the buff an ability applies is the [buffs](buffs.md) registry's
([views.md](views.md)), and the node a release needs or is stopped by is the [skills](skills.md) registry's. `AbilityEntry` already has `DisplayName` and `DisplayNameSource`; the event and vector wrappers are
indexed values, not new game things with names.

## Worked example

Fireball I releases its projectile at 0.45 s instead of 0.65 s and pays its mana at the same moment:

```json
{
  "format": 1,
  "registry": {
    "alter": [
      { "registry": "abilities", "select": { "id": "game:attack_player_staff_fixedanim_fireball_fast" }, "field": "timing.release", "op": 0.45 },
      { "registry": "abilities", "select": { "id": "game:attack_player_staff_fixedanim_fireball_fast" }, "field": "timing.cost", "op": 0.45 }
    ]
  }
}
```

This is [`mods/samples/SpellRegistry`](../../../../mods/samples/SpellRegistry/content/spell-registry.json)'s pack
([SpellTweaks](../../../../mods/samples/SpellTweaks) moves each event by its kiln.gamedata path instead).

An indexed edit changes the glider updraft's first upward impulse, and lowers the mana cost the event already carries (unlike
`ignore` in the C# example, this still pays mana):

```json
{
  "format": 1,
  "registry": {
    "alter": [
      { "registry": "abilities", "select": { "id": "game:movement_tool_hangglider_updraft_skill" }, "field": "impulses[0].upright.y", "op": 30.0 },
      { "registry": "abilities", "select": { "id": "game:movement_tool_hangglider_updraft_skill" }, "field": "costs[0].mana", "op": 50 }
    ]
  }
}
```

## In multiplayer

The server uses its edited ability values when it spawns, hits, pays, applies buffs and makes noise (its sound and camera shake
moments it takes at the new time too; what a dedicated server does with them is not traced). A Kiln client gets the new values
through the content sync and uses them on its next playback. A vanilla client keeps its own values for its animation, effects,
local movement and cost prediction. Visual effects are clients' alone: a dedicated server never reads them, so only Kiln clients
show an edited `effects[i].time` or `timing.effect` on one.

**P65, order crossing:** a time moved past **another event of the same kind** in that ability is not sent. This includes an
indexed event moving earlier past its predecessor, or later past its successor, as well as a `timing.*` edit. The server still
acts at the new time, but Kiln clients keep the old time for that slot: sending it by its now-different index could change the
wrong event. Moves that keep the same-kind order are sent. The registry's indices remain the original ones on the server;
that stable addressing does not remove this sync limitation.

A release's `chance`, `count`, `consume` and skill conditions are rolled and checked by the game that runs the world (a dedicated
server, or the host's game) at each release, so what spawns there follows them. A Kiln client gets them through the content sync
(a skill condition as the 16 bytes Kiln wrote for its node, which the client checks against its own skill tree); a vanilla client
keeps its own. What a joined vanilla client shows of a spawn its own values would not have made is not traced.

`length` acts on the server the same way (the server ends the ability; a vanilla client plays its own length, a Kiln client gets
the new one). A pack of these ability edits is `clients: kiln` for matching values and prediction
([choosing clients](README.md#registry-only-packs-choosing-clients)); vanilla clients do not receive the content layer.

## Known limits

- Only the sequence's first part is exposed, as before. Animation event kinds are not fields of this registry.
- Lists cannot create or remove events, and absent own costs or buff durations cannot be created by a write.
- Hit-event config maps are not mapped here: raw maps inside list elements are not supported yet. `hits[i].duration` is the
  hit's lifetime, not access to its damage configs.
- The character holds at most four impulses **at once**. A fifth started while all four run is dropped by the game; this is not
  a four-event limit on the ability's list.
- Moving a time across another event of its kind does not sync that time (P65 above); vanilla clients keep their own values.
- A skill condition names a node by its id: the game's skill tree keeps no GUID for its nodes and the game hashes the
  reference's 16 bytes into the id, so for a game node Kiln writes 16 bytes of its own with that hash (the game's own bytes stay
  where the release already names the node). Which arrow kind or character a release is for is not a field (it is chosen by the
  game's tags), so the bow shot's edits reach every bow and every player.
- Not yet verified in a real game: a release's chance, counts, `consume` and skill conditions (abilities 0.1.4), on the server or
  a joined client.
- Not yet verified in a real game client: later-event edits, the timing/list overlap, impulse pushes and durations, event costs
  and buff duration overrides, and their behaviour on a joined client and against the animation.
