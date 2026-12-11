# Blocks (Kiln.Blocks): items, part 1 of 2

## AmmoBlock — What an arrow adds to the bow that shoots it.
- `Damage { get; init; } -> DamageBlock?` — The kinds it deals: the shares count, as for a weapon.
- `Delivery { get; init; } -> IDeliveryBlock?` — A flight of its own.
- `Power { get; init; } -> int?` — The power it adds to the bow's.

## AnimatedModel — A held model that moves: the skinned model and the graph, each a GUID or the name of the `model` or `graph` step of `assets/cook.json` that makes it (the cook derives...
- `Graph { get; init; } -> string?` — The graph that plays its clip: a GUID, or the name of its `graph` step.
- `LeftGraph { get; init; } -> string?` — Daggers only: the left hand's graph.
- `LeftModel { get; init; } -> string?` — Daggers only: the left hand's model.
- `Model { get; init; } -> string?` — The skinned model: a GUID, or the name of its `model` step.

## ArmorBlock — Something worn: its slot, its stats and its look.
- `Description { get; init; } -> string?` — The piece's description in its tooltip.
- `Look { get; init; } -> PartRef<WornLook>?` — What it looks like on the body: a model of the mod's own, skinned or on one joint, for both bodies...
- `Loot { get; init; } -> LootBlock?` — Where else it can be found.
- `Name { get; init; } -> string` — The piece's name, as players read it in its tooltip.
- `OnHitTaken { get; init; } -> HitsRef?` — What every hit the wearer takes does to whoever dealt it, while it is worn, with no unlock.
- `Perks { get; init; } -> IReadOnlyList<PerkRef>?` — Enhancement slots, from the first.
- `Recipe { get; init; } -> RecipeBlock?` — How it is crafted.
- `Set { get; init; } -> PartRef<ArmorSet>?` — A family of looks: this piece takes the look the set has for its slot.
- `Slot { get; init; } -> PartRef<ArmorSlot>` — Where it is worn: `ArmorSlot.Chest`, or your own slot.
- `Source { get; init; } -> string?` — Where to get it, in the tooltip.
- `Stats { get; init; } -> PartRef<ArmorStats>?` — Its level, rarity, armour and bonuses.
- `Tweak { get; init; } -> FieldValues` — Game fields this block does not cover, set on the item it makes: `Tweak = { { GameFields.Items.MaxStackSize, 5 } }`.
- `Visual { get; init; } -> PartRef<VisualBlock>?` — What it looks like as an item.
- `Was { get; init; } -> string?` — The name this block had before a rename.

## ArmorLook — An armor set's look for a slot: a `VisualBlock` (a game item's look) or a `WornLook`, inline, from `Blocks.Define`, or by name.
- `static implicit operator ArmorLook(BlockHandle<VisualBlock> handle) -> ArmorLook` — The visual block that `Blocks.Define` returned.
- `static implicit operator ArmorLook(BlockHandle<WornLook> handle) -> ArmorLook` — The worn look that `Blocks.Define` returned.
- `static implicit operator ArmorLook(VisualBlock block) -> ArmorLook` — A visual block written in place.
- `static implicit operator ArmorLook(WornLook block) -> ArmorLook` — A worn look written in place.
- `static implicit operator ArmorLook(string name) -> ArmorLook` — A look by block name, of either kind.
- `Name { get; } -> string?` — A block's name, of either kind: which one is found when the set is used.
- `Visual { get; } -> PartRef<VisualBlock>?` — The visual block (a game item's look), when the look was made from one.
- `Worn { get; } -> PartRef<WornLook>?` — The worn look, when the look was made from one.

## ArmorResist — Armour against one kind.
- `Blunt { get; init; } -> int` — Armour against blunt damage.
- `Cut { get; init; } -> int` — Armour against cutting damage.
- `Fire { get; init; } -> int` — Armour against fire damage.
- `Ice { get; init; } -> int` — Armour against ice damage.
- `Lightning { get; init; } -> int` — Armour against lightning damage.
- `Pierce { get; init; } -> int` — Armour against piercing damage.
- `Shroud { get; init; } -> int` — Armour against shroud damage.

## ArmorSet — A family of looks, one per slot.
- `Arms { get; init; } -> ArmorLook?` — The look for the arms slot: a `VisualBlock` or a `WornLook`.
- `Chest { get; init; } -> ArmorLook?` — The look for the chest slot: a `VisualBlock` or a `WornLook`.
- `Feet { get; init; } -> ArmorLook?` — The look for the feet slot: a `VisualBlock` or a `WornLook`.
- `Head { get; init; } -> ArmorLook?` — The look for the head slot: a `VisualBlock` or a `WornLook`.
- `Key { get; init; } -> string` — How JSON names a premade.
- `Legs { get; init; } -> ArmorLook?` — The look for the legs slot: a `VisualBlock` or a `WornLook`.
- `static readonly Mage -> ArmorSet` — The game's mage armour looks, one per slot.
- `static readonly Ranger -> ArmorSet` — The game's ranger armour looks, one per slot.
- `static readonly Warrior -> ArmorSet` — The game's warrior armour looks, one per slot.

## ArmorSlot — Where a piece is worn.
- `static readonly Arms -> ArmorSlot` — The arms slot.
- `static readonly Chest -> ArmorSlot` — The chest slot.
- `static readonly Feet -> ArmorSlot` — The feet slot.
- `static readonly Head -> ArmorSlot` — The head slot.
- `Key { get; init; } -> string` — How JSON names a premade.
- `static readonly Legs -> ArmorSlot` — The legs slot.
- `Like { get; init; } -> string?` — In JSON, the premade this one starts from.
- `static readonly Ring -> ArmorSlot` — The ring slot.
- `Stats { get; init; } -> PartRef<ArmorStats>?` — The stats pieces of this slot have unless they say otherwise.
- `Visual { get; init; } -> PartRef<VisualBlock>?` — The look pieces of this slot have unless they say otherwise.

## ArmorStats — What a piece of armor gives.
- `Bonus { get; init; } -> IDictionary<EquipBonus, double>?` — What wearing it adds: `{ [EquipBonus.Health] = 60 }`.
- `Level { get; init; } -> int` — The tooltip's level; a made piece has exactly this.
- `Magical { get; init; } -> int?` — The tooltip's magical armour.
- `Physical { get; init; } -> int?` — The tooltip's physical armour.
- `Rarity { get; init; } -> Rarity` — The rarity: its colour, and how many enhancements it can have (see `ArmorStats.Rarity`).
- `Resist { get; init; } -> ArmorResist?` — Armour against one kind, on top of the two above.

## Barber — Hair and beards on characters, on the server world.
- `static Of(EntityId character) -> (uint Hair, uint Beard)?` — The item ids a character wears as hair and beard.
- `static Wear(EntityId character, BlockHandle look) -> bool` — Puts a hair or beard block on a character: a player, or a villager.
- `static Wear(EntityId character, uint item, bool beard) -> bool` — The same with an item id: a game hair or beard (`VC_Hair_*`, `VC_Beard_*`), or 0 for none.

## BeardBlock — A beard: a `WornLook` on the jaw.
- `Description { get; init; } -> string?` — What the item says about the beard, as players read it.
- `Look { get; init; } -> PartRef<WornLook>` — The look worn on the jaw: a `WornLook` written in place, by handle or by block name.
- `Name { get; init; } -> string` — The beard's name, as players read it on its item.
- `Tweak { get; init; } -> FieldValues` — Game fields this block does not cover, set on the item it makes.
- `Was { get; init; } -> string?` — The name this block had before a rename.

## BlockIdentity `0.2.14` — A fixed identity for an item or recipe block, in place of the one Kiln derives from the mod and the block's name: `Identity = BlockIdentity.Legacy(new Guid("..."))`.
- `Guid { get; } -> Guid` — The GUID the block is defined under.
- `Id { get; } -> uint` — The game's id of it: FNV-1a over the GUID's 16 bytes, as for every item and recipe.
- `static Legacy(Guid guid) -> BlockIdentity` — The GUID another loader gave the item or recipe.
- `static Legacy(uint id) -> BlockIdentity` — Only the game id another loader gave it, when its GUID is not known: the block gets a GUID whose FNV-1a is `id` (the...

## BodyPart — A body part or a worn piece a look hides while it is worn.
enum: Head, Hair, EyeBrow, Beard, Neck, Collar, Chest, Waist, Crotch, UpperArms, LowerArms, Hands, UpperLegs, LowerLegs, Feet, ArmorHead, ArmorUpperBody, ArmorArms, ArmorLowerBody, ArmorFeet, RingLeft, RingRight, Shield, MainHand

## CosmeticBlock — A piece for a vanity slot: it shows over what the player wears there, with no stats of its own and none taken away.
- `Description { get; init; } -> string?` — The piece's description in its tooltip.
- `Dyes { get; init; } -> bool` — Takes the game's dyes.
- `Look { get; init; } -> PartRef<WornLook>` — What it looks like on the body.
- `Loot { get; init; } -> LootBlock?` — Where else it can be found.
- `Name { get; init; } -> string` — The piece's name, as players read it in its tooltip.
- `Recipe { get; init; } -> RecipeBlock?` — How it is crafted.
- `Slot { get; init; } -> CosmeticSlot` — The vanity slot it goes in.
- `Tweak { get; init; } -> FieldValues` — Game fields this block does not cover, set on the item it makes: `Tweak = { { GameFields.Items.MaxStackSize, 5 } }`.
- `Was { get; init; } -> string?` — The name this block had before a rename.

## CosmeticSlot — Which vanity slot it goes in.
enum: Head, UpperBody, Arms, LowerBody, Feet

## DropPlace — A place in the game's drop tables: where an item goes into a table the game already has.
- `Chance { get; init; } -> double` — 0..1.
- `CountMax { get; init; } -> int` — The most it drops at a time.
- `CountMin { get; init; } -> int` — The fewest it drops at a time.
- `DropsLike { get; init; } -> ItemRef?` — Every table that drops this item, next to it.
- `Table { get; init; } -> string?` — A table's GUID or a glob over GUIDs.
- `Weight { get; init; } -> double` — Weight where the table picks one of several.

## EquipBonus — A stat a piece of gear adds while it is worn or held: one of the item configs the game's equipment program turns into the wearer's attributes (all 117 of them...
- `EquipBonus(string Key, string Config, uint Row, string Format, bool Whole)`
- `static readonly ArrowFireTime -> EquipBonus` `upcoming` — Bow shot time after the draw (negative: faster), a share: 0.05 is 5%.
- `Attribute { get; init; } -> Guid` `upcoming` — The mod attribute this bonus grants (`EquipBonus.Of`); `Guid.Empty` for a bonus of the game's equipment program...
- `Attributes { get; init; } -> IReadOnlyList<AttributeId>` `upcoming` — The game's attributes the value goes to (`GameAttributes`: `GameAttributes.CritChance_Adder_Melee`); three for the...
- `static readonly BackstabDamage -> EquipBonus` `upcoming` — Backstab damage, a share: 0.05 is 5%.
- `static readonly Block -> EquipBonus` `upcoming` — Block, points.
- `static readonly BluntDamage -> EquipBonus` `upcoming` — Blunt damage, in melee, ranged and magic alike, a share: 0.05 is 5%.
- `static readonly BowDamage -> EquipBonus` `upcoming` — Bow damage, a share: 0.05 is 5%.
- `Config { get; init; } -> string` — The id of the item config the value goes into, as `0x` and eight hex digits.
- `ConfigId { get; } -> uint` `upcoming` — The config's id as a number; 0 for a bonus that is no item config.
- `static readonly Constitution -> EquipBonus` `upcoming` — Constitution, points.
- `static readonly CritChance -> EquipBonus` — Critical hit chance, a share: 0.05 is 5%.
- `static readonly CritChanceMagic -> EquipBonus` `upcoming` — Magical critical hit chance, a share: 0.05 is 5%.
- `static readonly CritChanceMelee -> EquipBonus` `upcoming` — Melee critical hit chance, a share: 0.05 is 5%.
- `static readonly CritChanceRanged -> EquipBonus` `upcoming` — Ranged critical hit chance, a share: 0.05 is 5%.
- `static readonly CritChanceVsSoaked -> EquipBonus` `upcoming` — Critical hit chance against soaked enemies, a share: 0.05 is 5%.
- `static readonly CritDamage -> EquipBonus` — Critical hit damage, a share: 0.05 is 5%.
- `static readonly CritDamageVsSoaked -> EquipBonus` `upcoming` — Critical hit damage against soaked enemies, a share: 0.05 is 5%.
- `static readonly CutDamage -> EquipBonus` `upcoming` — Cutting damage, in melee, ranged and magic alike, a share: 0.05 is 5%.
- `static readonly DaggerDamage -> EquipBonus` `upcoming` — Dagger damage, a share: 0.05 is 5%.
- `static readonly DamageVsAncients -> EquipBonus` `upcoming` — Damage against the Ancients, a share: 0.05 is 5%.
- `static readonly DamageVsDrak -> EquipBonus` `upcoming` — Damage against Drak, a share: 0.05 is 5%.
- `static readonly DamageVsFell -> EquipBonus` `upcoming` — Damage against the Fell, a share: 0.05 is 5%.
- `static readonly DamageVsFlying -> EquipBonus` `upcoming` — Damage against flying enemies, a share: 0.05 is 5%.
- `static readonly DamageVsMagical -> EquipBonus` `upcoming` — Damage against magical enemies, a share: 0.05 is 5%.
- `static readonly DamageVsMelee -> EquipBonus` `upcoming` — Damage against melee enemies, a share: 0.05 is 5%.
- `static readonly DamageVsRanged -> EquipBonus` `upcoming` — Damage against ranged enemies, a share: 0.05 is 5%.
- `static readonly DamageVsScavenger -> EquipBonus` `upcoming` — Damage against Scavengers, a share: 0.05 is 5%.
- `static readonly DamageVsVukah -> EquipBonus` `upcoming` — Damage against Vukah, a share: 0.05 is 5%.
- `static readonly DamageVsWildlife -> EquipBonus` `upcoming` — Damage against wildlife and wild beasts, a share: 0.05 is 5%.
- `static readonly Dexterity -> EquipBonus` `upcoming` — Dexterity, points.
- `DisplayName { get; init; } -> string` `upcoming` — What players call it: the label of its tooltip row where the game has one, else a plain description.
- `static readonly DrawTime -> EquipBonus` `upcoming` — Bow draw time (negative: faster), a share: 0.05 is 5%.
- `static readonly Endurance -> EquipBonus` `upcoming` — Endurance, points.
- `static Find(string key) -> EquipBonus?` `upcoming` — The bonus JSON names `key` (`"crit-chance-melee"`), or null.
- `static readonly FireDamage -> EquipBonus` `upcoming` — Fire damage, in melee, ranged and magic alike, a share: 0.05 is 5%.
- `Format { get; init; } -> string` — How the tooltip row shows it: `"Normal"` (a number), `"Percentage"` (a share times 100), `"Duration"` (seconds) or...
- `static readonly FrostResist -> EquipBonus` — Frost resistance, points.
- `static readonly GreatswordDamage -> EquipBonus` `upcoming` — Greatsword damage, a share: 0.05 is 5%.
- `static readonly Healing -> EquipBonus` `upcoming` — Healing done, a share: 0.05 is 5%.
- `static readonly Health -> EquipBonus` — Health, points.
- `static readonly HealthRegen -> EquipBonus` — Health regeneration, points.
- `static readonly HealthRegenDelay -> EquipBonus` `upcoming` — Health regeneration delay (negative: sooner), milliseconds.
- `static readonly IceDamage -> EquipBonus` `upcoming` — Ice damage, in melee, ranged and magic alike, a share: 0.05 is 5%.
- `static readonly Intelligence -> EquipBonus` `upcoming` — Intelligence, points.
- `Key { get; init; } -> string` — The name JSON gives this bonus (`"health"`, `"melee-damage"`).
- `static readonly LightningDamage -> EquipBonus` `upcoming` — Lightning (shock) damage, in melee, ranged and magic alike, a share: 0.05 is 5%.
- `static readonly MagicalArmor -> EquipBonus` `upcoming` — Magical armour points, points.
- `static readonly MagicalArmorMod -> EquipBonus` `upcoming` — Magical armour, as a share of the armour the wearer has, a share: 0.05 is 5%.
- `static readonly MagicalBlowthrough -> EquipBonus` `upcoming` — The share of a magical hit that goes through armour, a share: 0.05 is 5%.
- `static readonly MagicBluntDamage -> EquipBonus` `upcoming` — Blunt damage dealt with magic, a share: 0.05 is 5%.
- `static readonly MagicCutDamage -> EquipBonus` `upcoming` — Cutting damage dealt with magic, a share: 0.05 is 5%.
- `static readonly MagicDamage -> EquipBonus` — Magic damage, a share: 0.05 is 5%.
- `static readonly MagicFireDamage -> EquipBonus` `upcoming` — Fire damage dealt with magic, a share: 0.05 is 5%.
- `static readonly MagicIceDamage -> EquipBonus` `upcoming` — Ice damage dealt with magic, a share: 0.05 is 5%.
- `static readonly MagicLightningDamage -> EquipBonus` `upcoming` — Lightning (shock) damage dealt with magic, a share: 0.05 is 5%.
- `static readonly MagicPierceDamage -> EquipBonus` `upcoming` — Piercing damage dealt with magic, a share: 0.05 is 5%.
- `static readonly MagicShroudDamage -> EquipBonus` `upcoming` — Shroud damage dealt with magic, a share: 0.05 is 5%.
- `static readonly Mana -> EquipBonus` — Mana, points.
- `static readonly ManaRegen -> EquipBonus` — Mana regeneration, points.
- `static readonly ManaRegenDelay -> EquipBonus` `upcoming` — Mana regeneration delay (negative: sooner), milliseconds.
- `static readonly MaxOxygen -> EquipBonus` `upcoming` — Maximum oxygen, seconds.
- `static readonly MeleeBluntDamage -> EquipBonus` `upcoming` — Blunt damage dealt in melee, a share: 0.05 is 5%.
- `static readonly MeleeCutDamage -> EquipBonus` `upcoming` — Cutting damage dealt in melee, a share: 0.05 is 5%.
- `static readonly MeleeDamage -> EquipBonus` — Melee damage, a share: 0.05 is 5%.
- `static readonly MeleeFireDamage -> EquipBonus` `upcoming` — Fire damage dealt in melee, a share: 0.05 is 5%.
- `static readonly MeleeIceDamage -> EquipBonus` `upcoming` — Ice damage dealt in melee, a share: 0.05 is 5%.
- `static readonly MeleeLightningDamage -> EquipBonus` `upcoming` — Lightning (shock) damage dealt in melee, a share: 0.05 is 5%.
- `static readonly MeleePierceDamage -> EquipBonus` `upcoming` — Piercing damage dealt in melee, a share: 0.05 is 5%.
- `static readonly MeleeShroudDamage -> EquipBonus` `upcoming` — Shroud damage dealt in melee, a share: 0.05 is 5%.
- `static readonly MercilessDamage -> EquipBonus` `upcoming` — Merciless attack damage, a share: 0.05 is 5%.
- `static readonly MetalMining -> EquipBonus` `upcoming` — Metal mining strength, a share: 0.05 is 5%.
- `static Of(ModAttribute attribute, ModAttributeSlot slot = ModAttributeSlot.Value) -> EquipBonus` `upcoming` — A mod's own attribute as a gear bonus (`Attributes.Define`): `Bonus = { [EquipBonus.Of(echo)] = 0.15 }` on armour...
- `static readonly OneHandedDamage -> EquipBonus` `upcoming` — One-handed melee damage, a share: 0.05 is 5%.
- `static readonly ParryBase -> EquipBonus` `upcoming` — Parry power, the base the parry multiplier scales, a number (the game's weapons: 0.12 to 1.2).
- `static readonly PhysicalArmor -> EquipBonus` `upcoming` — Physical armour points, points.
- `static readonly PhysicalArmorMod -> EquipBonus` `upcoming` — Physical armour, as a share of the armour the wearer has, a share: 0.05 is 5%.
- `static readonly PhysicalBlowthrough -> EquipBonus` `upcoming` — The share of a physical hit that goes through armour, a share: 0.05 is 5%.
- `static readonly PierceDamage -> EquipBonus` `upcoming` — Piercing damage, in melee, ranged and magic alike, a share: 0.05 is 5%.
- `static readonly RangedBluntDamage -> EquipBonus` `upcoming` — Blunt damage dealt at range, a share: 0.05 is 5%.
- `static readonly RangedCutDamage -> EquipBonus` `upcoming` — Cutting damage dealt at range, a share: 0.05 is 5%.
- `static readonly RangedDamage -> EquipBonus` — Ranged damage, a share: 0.05 is 5%.
- `static readonly RangedFireDamage -> EquipBonus` `upcoming` — Fire damage dealt at range, a share: 0.05 is 5%.
- `static readonly RangedIceDamage -> EquipBonus` `upcoming` — Ice damage dealt at range, a share: 0.05 is 5%.
- `static readonly RangedLightningDamage -> EquipBonus` `upcoming` — Lightning (shock) damage dealt at range, a share: 0.05 is 5%.
- `static readonly RangedPierceDamage -> EquipBonus` `upcoming` — Piercing damage dealt at range, a share: 0.05 is 5%.
- `static readonly RangedShroudDamage -> EquipBonus` `upcoming` — Shroud damage dealt at range, a share: 0.05 is 5%.
- `static readonly ResistBlunt -> EquipBonus` `upcoming` — Blunt resistance, a share: 0.05 is 5% (a resistance: the game subtracts it from the damage taken).
- `static readonly ResistCut -> EquipBonus` `upcoming` — Cutting resistance, a share: 0.05 is 5% (a resistance: the game subtracts it from the damage taken).
- `static readonly ResistFire -> EquipBonus` `upcoming` — Fire resistance, a share: 0.05 is 5% (a resistance: the game subtracts it from the damage taken).
- `static readonly ResistIce -> EquipBonus` `upcoming` — Ice resistance, a share: 0.05 is 5% (a resistance: the game subtracts it from the damage taken).
- `static readonly ResistLightning -> EquipBonus` `upcoming` — Lightning (shock) resistance, a share: 0.05 is 5% (a resistance: the game subtracts it from the damage taken).
- `static readonly ResistMagical -> EquipBonus` `upcoming` — Resistance to all magical damage, a share: 0.05 is 5% (a resistance: the game subtracts it from the damage taken).
- `static readonly ResistPhysical -> EquipBonus` `upcoming` — Resistance to all physical damage, a share: 0.05 is 5% (a resistance: the game subtracts it from the damage taken).
- `static readonly ResistPierce -> EquipBonus` `upcoming` — Piercing resistance, a share: 0.05 is 5% (a resistance: the game subtracts it from the damage taken).
- `static readonly ResistPoison -> EquipBonus` `upcoming` — Poison resistance, a share: 0.05 is 5% (a resistance: the game subtracts it from the damage taken).
- `static readonly ResistShroud -> EquipBonus` `upcoming` — Shroud resistance, a share: 0.05 is 5% (a resistance: the game subtracts it from the damage taken).
- `static readonly RestedMinDuration -> EquipBonus` `upcoming` — The shortest Rested time, seconds.
- `static readonly ReviveHealing -> EquipBonus` `upcoming` — Health a revived player gets back, a share: 0.05 is 5%.
- `static readonly ReviveTime -> EquipBonus` `upcoming` — Time to revive another player (negative: faster), seconds.
- `Row { get; init; } -> uint` — The id of the tooltip row that shows the bonus; 0: the game has no row for it, and the tooltip shows nothing.
- `Scale { get; init; } -> double` `upcoming` — The item holds the value times this: 1 for all but `EquipBonus.SprintSpeed`, whose config holds metres per second...
- `static readonly ShroudDamage -> EquipBonus` `upcoming` — Shroud damage, in melee, ranged and magic alike, a share: 0.05 is 5%.
- `static readonly ShroudTime -> EquipBonus` `upcoming` — Time in the Shroud, seconds.
- `Signed { get; init; } -> bool` `upcoming` — The tooltip row shows a sign (`+5%`), as the game's gear shows it.
- `static readonly SkillshotDamage -> EquipBonus` `upcoming` — Skillshot (weak spot) damage, a share: 0.05 is 5%.
- `static readonly SneakDamage -> EquipBonus` `upcoming` — Sneak attack damage, a share: 0.05 is 5%.
- `static readonly SneakSpeed -> EquipBonus` `upcoming` — Sneaking speed, a share: 0.05 is 5%.
- `static readonly Spirit -> EquipBonus` `upcoming` — Spirit, points.
- `static readonly SprintSpeed -> EquipBonus` — Sprint speed, a share of the player's base of 8 metres per second: 0.05 is 5% (the item holds metres per second, so...
- `static readonly StaffDamage -> EquipBonus` `upcoming` — Staff damage, a share: 0.05 is 5%.
- `static readonly StaggerMagic -> EquipBonus` `upcoming` — Stamina (stun) damage of magic hits, a share: 0.05 is 5%.
- `static readonly StaggerMelee -> EquipBonus` `upcoming` — Stamina (stun) damage of melee hits, a share: 0.05 is 5%.
- `static readonly StaggerRanged -> EquipBonus` `upcoming` — Stamina (stun) damage of ranged hits, a share: 0.05 is 5%.
- `static readonly Stamina -> EquipBonus` — Stamina, points.
- `static readonly StaminaRegen -> EquipBonus` — Stamina regeneration, points.
- `static readonly StaminaRegenDelay -> EquipBonus` `upcoming` — Stamina regeneration delay (negative: sooner), milliseconds.
- `static readonly StaminaUseClimb -> EquipBonus` `upcoming` — Stamina use while climbing (negative: less), a share: 0.05 is 5%.
- `static readonly StaminaUseGlide -> EquipBonus` `upcoming` — Stamina use while gliding (negative: less), a share: 0.05 is 5%.
- `static readonly StaminaUseSprint -> EquipBonus` `upcoming` — Stamina use while sprinting (negative: less), a share: 0.05 is 5%.
- `static readonly StaminaUseSwimSprint -> EquipBonus` `upcoming` — Stamina use while sprint-swimming (negative: less), a share: 0.05 is 5%.
- `static readonly StoneMining -> EquipBonus` `upcoming` — Stone mining strength, a share: 0.05 is 5%.
- `static readonly Strength -> EquipBonus` `upcoming` — Strength, points.
- `static readonly SwimSprintSpeed -> EquipBonus` `upcoming` — Swimming and diving sprint speed, a share: 0.05 is 5%.
- `static readonly ThrowingDamage -> EquipBonus` `upcoming` — Throwing damage, a share: 0.05 is 5%.
- `static readonly TwoHandedDamage -> EquipBonus` `upcoming` — Two-handed melee damage, a share: 0.05 is 5%.
- `static readonly UnarmedDamage -> EquipBonus` `upcoming` — Unarmed melee damage, a share: 0.05 is 5%.
- `static Values { get; } -> IReadOnlyList<EquipBonus>` `upcoming` — Every bonus the game's equipment program reads: what a picker offers, in the table's order.
- `static readonly WandDamage -> EquipBonus` `upcoming` — Wand damage, a share: 0.05 is 5%.
- `static readonly WetTimeReduction -> EquipBonus` `upcoming` — How much sooner the wearer dries, seconds.
- `Whole { get; init; } -> bool` — True: whole points (or seconds, milliseconds), so the value must be a whole number.
- `static readonly WoodChopping -> EquipBonus` `upcoming` — Wood chopping strength, a share: 0.05 is 5%.

## FishingBlock — How a fishing rod fights a fish.
- `Endurance { get; init; } -> double?` — How long it holds out: the tooltip's Endurance (30 and 45).
- `Strength { get; init; } -> double?` — How hard it pulls: the tooltip's Strength (the game's simple rod: 1, the improved one: 2).

## Fit — A fit: the flags the game raises for what a character wears and is.
enum: None, Female, Hat, Hood, Jaw01, Jaw02, Jaw03, Jaw04, Jaw05, Jaw06, Jaw07, Jaw08, Jaw09, Jaw10, Jaw11, Jaw12, Jaw13, Jaw14, Jaw15, Jaw16, NoArmor, Shield, Tight, ArmsTight01, LegsBeltTight, LegsFeetTight, LegsFeetTight01

## HairBlock — A hair style: a `WornLook` on the head.
- `Description { get; init; } -> string?` — What the item says about the style, as players read it.
- `Look { get; init; } -> PartRef<WornLook>` — The look worn on the head: a `WornLook` written in place, by handle or by block name.
- `Name { get; init; } -> string` — The hair style's name, as players read it on its item.
- `Tweak { get; init; } -> FieldValues` — Game fields this block does not cover, set on the item it makes.
- `Was { get; init; } -> string?` — The name this block had before a rename.

## Harvest — Shorthands for `ToolBlock.Harvests`.
- `static readonly Ground -> ToolClass` — A rake: it flattens the ground.
- `static readonly Stone -> ToolClass` — A pickaxe: stone, metal, and digging.
- `static readonly Wood -> ToolClass` — An axe.

## HitsRef — Effects on a hit: `[burst]`, an `OnHitBlock` inline or from `Blocks.Define`, or a block's name.
- `HitsRef()` — An empty list.
- `Add(EffectRef effect) -> void` — The list form: `OnHit = [burst, other]`.
- `Count { get; } -> int` — The number of effects in the list form.
- `GetEnumerator() -> IEnumerator<EffectRef>` — The effects of the list form, in order.
- `static implicit operator HitsRef(BlockHandle<OnHitBlock> handle) -> HitsRef` — The on-hit block that `Blocks.Define` returned.
- `static implicit operator HitsRef(OnHitBlock block) -> HitsRef` — An on-hit block written in place.
- `static implicit operator HitsRef(string name) -> HitsRef` — An on-hit block by name.
- `Part { get; } -> PartRef<OnHitBlock>?` — The on-hit block this names, when it is not a plain list.

## ItemBlock — Anything else that goes in a bag: a material, a potion, food, an arrow, a tool.
- `Ammo { get; init; } -> AmmoBlock?` — What an arrow adds to the bow.
- `CanEat { get; init; } -> EatRule?` — When it can be used.
- `Comfort { get; init; } -> int?` — The comfort a placed one gives.
- `Description { get; init; } -> string?` — The item's description in its tooltip.
- `Feeds { get; init; } -> StatusRef?` — The status eating it gives, in the game's food slots.
- `Flow { get; init; } -> double?` — How fast a water container fills and pours, as a multiple of the game's own: at a lake, at a well or a barrel, and...
- `Fuel { get; init; } -> double?` — Seconds it burns in a fire.
- `Heals { get; init; } -> int?` — Health using it gives at once; the tooltip's number.
- `Holds { get; init; } -> int?` — A `ItemKind.WateringCan`'s or `ItemKind.WaterPouch`'s capacity, in charges as the game counts them: the game's...
- `Identity { get; init; } -> BlockIdentity?` `0.2.14` — A fixed GUID (and so game id) in place of the one Kiln derives from the mod and the name...
- `Kind { get; init; } -> ItemKind?` — Null: a `ItemBlock.Tool` makes a tool, `ItemBlock.Ammo` an arrow, `ItemBlock.Feeds` food, `ItemBlock.Heals` or...
- `LargeHolds { get; init; } -> bool` `0.2.17` — Lets `ItemBlock.Holds` go past 1,023, up to 65,535 charges.
- `Level { get; init; } -> int?` — The tooltip's level, for what has one.
- `Loot { get; init; } -> LootBlock?` — Where else it can be found.
- `Name { get; init; } -> string` — The item's name, as players read it in its tooltip.
- `OnEat { get; init; } -> IReadOnlyList<EffectRef>?` — What happens to whoever used it, once the item has really gone.
- `OnUse { get; init; } -> IReadOnlyList<EffectRef>?` — What using it does, to whoever uses it.
- `Rarity { get; init; } -> Rarity?` — Its rarity.
- `Recipe { get; init; } -> RecipeBlock?` — How it is crafted.
- `Source { get; init; } -> string?` — Where to get it, in the tooltip.
- `Stack { get; init; } -> int?` — How many fit in a stack.
- `Texts { get; init; } -> IReadOnlyDictionary<string, ItemTexts>?` — Texts per language: `["de"] = new ItemTexts { Name = "..." }`.
- `Tool { get; init; } -> ToolBlock?` — What a tool does.
- `Tweak { get; init; } -> FieldValues` — Game fields this block does not cover, set on the item it makes: `Tweak = { { GameFields.Items.MaxStackSize, 5 } }`.
- `VanillaLook { get; init; } -> string?` `0.2.17` — The game item players without this mod see in its place (a vanilla client, a Kiln client without this mod's...
- `Visual { get; init; } -> PartRef<VisualBlock>?` — What it looks like.
- `Was { get; init; } -> string?` — The name this block had before a rename.

## ItemKind — What sort of item it is: one of these, each checked for the fields it uses.
- `static readonly Ammo -> ItemKind` — An arrow, which adds to the bow that shoots it.
- `static readonly Consumable -> ItemKind` — A potion or other consumable, used by whoever holds it.
- `static readonly Food -> ItemKind` — Food: eating it gives a status (`ItemBlock.Feeds`).
- `Key { get; } -> string` — How JSON names it.
- `static readonly Material -> ItemKind` — Something to craft with or keep: the default when nothing else fits.
- `Starter { get; } -> string` — The game item it starts from.
- `static readonly Tool -> ItemKind` — A tool: what it harvests says what it does.
- `static readonly WateringCan -> ItemKind` — The game's watering can: filled at a lake or a well, poured on crops and soil.
- `static readonly WaterPouch -> ItemKind` — The game's water pouch: filled at a lake or a well, a sip at a time to drink.

## ItemSource `0.2.12` — Which creations of an item a `RarityRollBlock` rolls.
enum: None, Craft, Loot, Give

## LootBlock — Where it can be found, besides being made.
- `Like { get; init; } -> ItemRef?` — It is rolled in chests and world pickups where this item is, with its chances.
- `Rolled { get; init; } -> bool` — Gear only: a roll gives it a level and rarity of its own, rather than the one fixed level and rarity.
- `StackMax { get; init; } -> int?` — The most in the stack a roll gives.
- `StackMin { get; init; } -> int?` — The fewest in the stack a roll gives.
- `Tables { get; init; } -> IReadOnlyList<DropPlace>?` — The game's own drop tables it goes into: what enemies and fixed chests hold.

## LootEntry — One stack a `LootTableBlock` can give.
- `Chance { get; init; } -> double` — 0..1: how often this entry gives anything when it comes up.
- `CountMax { get; init; } -> int?` — How many, at most.
- `CountMin { get; init; } -> int` — How many, at least.
- `Item { get; init; } -> ItemRef` — A `GameItems` constant, or an item of this mod by its block name (or `"other-mod:name"`).
- `Weight { get; init; } -> double` — With `LootPick.One`: how likely this entry is to be the one picked, among the table's.

## LootPick — What one roll of a `LootTableBlock` does.
enum: Each, One

## LootStack — What a roll gave: an item, by the name the game and `Items.Give` know it by, and how many.
- `LootStack()`
- `LootStack(string Item, int Count)`
- `Count { get; init; } -> int` — How many, 1..65535.
- `Item { get; init; } -> string` — The item's name in the game.

## LootTableBlock — A table of what drops.
- `DropsLike { get; init; } -> ItemRef?` — Not a field of a loot table: see `DropPlace.DropsLike`.
- `Entries { get; init; } -> IReadOnlyList<LootEntry>` — What can come up.
- `Pick { get; init; } -> LootPick` — What one roll does: every entry tries its own chance, or one entry is picked by weight.
- `Rolls { get; init; } -> int` — How many times the table rolls, 1..64.
- `Table { get; init; } -> string?` — Not a field of a loot table: see `DropPlace.Table`.
