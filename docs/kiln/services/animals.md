# Animals: tamed animals' needs, feeders, beds and homes (Kiln.Creatures, since 0.2.0-dev.32.37)

The game's tamed farm animals and pets (goats, yaks, hophares, cats, dogs...) for server mods: read each one's needs
(the hungry icon), the feeders it eats from, its bed and its home, and repair what the game left wrong: reset its
searches and links the way picking it up and putting it down does, give it a bed, take its bed, move its home. Asked
for in kiln#257 (Lumenlytics): pets and farm animals stay hungry beside a full feeder, and lose their beds after a
reload or a fast travel; the players' workaround is to pick the animal up and put it down.

Kiln owns the game side: a mod names an animal and a bed by their entities, never a game component, field or offset.
These are the game's own animals, not Kiln's pets ([pets.md](pets.md): Kiln.Pets' owned records and bodies) and not
the roster villagers ([survivors.md](survivors.md)).

| Layer | File |
|---|---|
| Managed | `managed/services/Kiln.Creatures/Animals.cs` (API, capability rows, the game side), `AnimalTypes.cs` (public types), `AnimalLayout.cs` (the layout from the game's reflection and the edits) |
| Native | `native/services/creatures/program.cpp`: kiln.creatures declares its tracked writes of `DynamicAnimal`, `NpcCommon`, `DynamicAnimalTarget` and `AnimalSaved` |
| Tests | `managed/tests/Kiln.Creatures.Tests/AnimalsTests.cs` (unit, a fake game); `mods/tests/animals-lab/` (lab) |
| Engine facts | [docs/re/creatures.md](../../re/creatures.md) "Tamed animals: needs, feeders, beds" |

## The API

```csharp
foreach (var a in Animals.List())                      // every tamed animal and pet in the world
{
    if (a.Hungry && a.FeederSearch == AnimalSearch.Running)
        await Animals.Reset(a.Entity);                 // the pick-up/put-down repair
    if (!a.HasBed && Animals.Targets().FirstOrDefault(t => t.IsBed && t.Occupant.IsNone && t.Fits(a)) is { } bed)
        await Animals.AssignBed(a.Entity, bed.Entity); // give a pillow back
}
```

All members are server-side (a dedicated server, or a hosted game's host) and run on the tick thread.

| Member | Capability | What it does |
|---|---|---|
| `Animals.List()`, `Find(animal)` | `animals.read` | Every tamed animal (or one) with its needs, feeders, bed and home: `AnimalInfo` |
| `Animals.Targets()`, `Target(entity)` | `animals.read` | Every bed and feeder for animals (or one): `AnimalTargetInfo` |
| `Animals.Reset(animal, keepBed = false)` | `animals.write` | What picking it up and putting it down does to its searches and links, keeping the animal |
| `Animals.AssignBed(animal, bed)`, `UnassignBed(animal)` | `animals.write` | Both ends of the bed link, the way the game makes it; a sleeper the bed had is displaced |
| `Animals.SetHome(animal, home)` | `animals.write` | Its home: where it roams and where its bed and feeder searches look |
| `Animals.CanRead`, `CanWrite` | | The capabilities, any thread |

Every write is answered by an `AnimalResult` (`Ok`, `Reason`, `Animal`, `Bed`, `Displaced`, and the game's answer to
each write in `Writes`) once the game took it, a step or two later. A call with something that is not a tamed animal
(or, for `AssignBed`, a bed that is not a bed for animals) throws `ArgumentException` at the call, before anything is
written. Entity ids change at every load, as every entity's do: look animals up again with `List()` after a load.

### What the game keeps, and what the reads say

**`AnimalInfo`**: `Entity`, `Template`, `TemplateName`, `DisplayName` (never empty), `Kind` (`AnimalKind`: Goat, Yak,
Cat, Dog...; `KindName` is the game's name, for a kind this Kiln has no name for), `IsPet`, `Baby`, `State`
(`AnimalState`: Idle, Roam, Sleep, Eating...), and:

- **`Needs`** (`AnimalNeeds` flags): the needs the game counts as unmet, the bits its icons show to every player.
  `Food`: a meal was due and none of its feeders gave it food (`Hungry`). `Sleep`: its bed search found none.
  `Shelter`: it has no bed or its bed does not count as sheltered (`Sheltered` is the opposite).
- **`Feeders`**: the feeders it eats from, up to 8: the ones its last search found with food, within reach. A meal is
  taken from the first that has food, and the animal need not walk there. `MealDue`: the next feeding check takes a
  meal.
- **`FeederSearch`** (`AnimalSearch`): the game searches for feeders about every 8 s, but only when no search or path
  check runs. `Running` for a long time means one never finished, and every later search waits behind it: that is the
  "hungry beside a full bowl" case. `Reset` ends it.
- **`Bed`**, `HasBed`: the animal's side of the bed link. The game does not save it: after every load the animal looks
  for a bed again. **`UnreachableBeds`**: beds its path check could not reach (the game skips each for 30 s).
- **`Target`**: what it walks to or uses now (a bed, a feeder, something of interest).
- **`Home`**, `BedRadius`, `SearchRadius`: its home is where it was placed (or tamed), saved with the world. Its bed
  search looks within `BedRadius` of the home, its feeder search within `SearchRadius`: a bed farther away is never
  found.

**`AnimalTargetInfo`**: `Entity`, `Template`, `TemplateName`, `DisplayName`, `IsBed`, `IsFood`, `Kinds` (empty: every
kind; `FarmAnimal` serves every farm animal, `Pet` every pet), `Available` (false while it stands in water), `Occupant`
(a bed's sleeper; a feeder's eater while it goes there), `Position`, `Sheltered` (the place's own shelter check, null
without one) and `Fits(animal)`: the kinds test the game's own searches make.

### Reset: what picking an animal up and putting it down does

Picking up an animal is the building tool's dismantle: the animal becomes its item again. Putting it down places a new
entity from its template, with fresh searches, no links, and the place as its home. `Reset` does the same to the
searches and links and keeps the animal itself (its entity, its home, its food and breeding times, any data a mod keeps
on it):

- its bed is let go on both ends (unless `keepBed`), and every bed and feeder linked to it is let go;
- what it walks to is let go when that is one of them;
- the beds it could not reach are forgotten, and it may look for a bed at once;
- its bed and target search starts afresh, as on a new entity: the search's query is asked anew (the game keeps
  asking a query that answered nothing, and never asks another) and the bed it found last is no longer skipped;
- a feeder search or path check that runs is ended the game's own way (the game cancels its query and searches again
  after it, within about 8 s); when none runs, a new search starts at the next step.

The game's own behaviour goes on from there: it finds a bed within a step or two when one is free within its bed radius,
and eats as soon as the new search finds a feeder with food. Putting it down also moves its home; do that part with
`SetHome(animal, World.Position(animal))` when it is wanted. Calling `Reset` on an animal that has nothing wrong costs a
new search and, without `keepBed`, a new bed search (it usually picks the same bed).

### Beds

`AssignBed` makes the link the game makes when its search finds a bed: the animal's bed, and the bed's sleeper. Its old
bed is let go. An animal the bed had is displaced (`AnimalResult.Displaced`): it loses the bed and looks for another.
Kiln asks neither the kind nor the distance (mechanism, not policy): a cat may have a farm pillow. The game's own rules
still run: a bed it cannot walk to is dropped after its path check (and remembered as unreachable for 30 s), and a bed
standing in water is let go. `UnassignBed` takes both ends; the game looks for a bed again on its own within seconds
when the animal is awake, and may give it the same one.

### Home

`SetHome` writes the animal's home (saved with the world): where it roams, and the centre of its bed and feeder
searches. Kiln checks that the place is in the world (10240 m east and south, 2560 m up, 512 m to spare) and is not
(0, 0, 0), the game's "no home"; not that the animal can stand there.

## Capabilities

| Row | On when |
|---|---|
| `animals.read` | kiln.types is running and the game's reflection has the tamed animals' layout (`DynamicAnimal`, `AnimalSaved`, `NpcCommon`, `DynamicAnimalTarget`, `AnimalTarget`) |
| `animals.write` | `animals.read`, `world.tracked_writes`, and kiln.creatures (0.2.0-dev.32.37 or later) declared its tracked writes of the animals' components at start |

The layout is read from the running build's own reflection, never a fixed offset, so a game update that keeps the
names keeps the API working. The writes are tracked writes under kiln.creatures' own declared name: the save and the
game's write tracking see them, and a mod lists nothing in its kiln.mod.json.

## Not covered (yet)

- Events when an animal turns hungry or loses its bed: poll `List()` (every few seconds is cheap: one pass over the
  world's animals).
- The base an animal belongs to (the game registers tamed animals with their base; `Survivors.BaseAt(position)` names
  the base a place is in).
- Why a search never finished (a lost query) is not visible beyond `FeederSearch`; the bed search's own query is not
  shown.
