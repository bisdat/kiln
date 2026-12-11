# Abilities (Kiln.Abilities): part 2 of 2

## GemSocketChange `0.2.5` — What happened to a socket (`GemSocketChangedEvent`).
enum: Socketed, Unsocketed, LevelChanged, Removed

## GemSocketChangedEvent `0.2.5` — A gem socket of one of a player's items changed: socketed, unsocketed, upgraded or removed, however it happened (the Gem Forge, a mod, a command).
- `After { get; } -> SocketedGem?` — The socket's gem now (null: empty, or the carrier is gone).
- `Before { get; } -> SocketedGem?` — The socket's gem before (null: empty).
- `Carrier { get; } -> ItemInstanceRef` — The item with the socket.
- `Change { get; } -> GemSocketChange` — What happened.
- `Involves(EntityId entity) -> bool` — Whether the event is about `entity` (the owner or the carrier's item entity).
- `Owner { get; } -> EntityId` — The player whose item it is.
- `Step { get; } -> ulong` — The step Kiln saw it in.

## GemSocketKinds `0.2.5` — Kinds of gear, besides weapons, that may hold a gem (`Gems.AllowSockets`).
enum: None, Rings, Armour, Shields, OtherGear, All

## GemSocketResult `0.2.5` — The outcome of `Gems.AddSocket`.
- `GemSocketResult(GemSocketStatus Status, ItemInstanceRef Before, ItemInstanceRef After, string Reason)`
- `After { get; init; } -> ItemInstanceRef` — With `GemSocketStatus.Done` or `GemSocketStatus.Incomplete`: the new item (a new item entity in the same slot; the...
- `Before { get; init; } -> ItemInstanceRef` — The item asked for.
- `Missing { get; init; } -> IReadOnlyList<string>` — With `GemSocketStatus.Incomplete`: what the new item lacks, one entry each (`"a socket"`, `"level 34 (it has 30)"`...
- `Reason { get; init; } -> string` — Why, in words, for anything but Done; "" for Done.
- `Status { get; init; } -> GemSocketStatus` — What happened.
- `Succeeded { get; } -> bool` — True when the new item has its socket and everything a re-creation keeps (read back).

## GemSocketsSetup `0.2.5` — What `Gems.AllowSockets` set up on this side.
- `GemSocketsSetup(GemSocketKinds Kinds, bool Server, string? ServerReason, bool ForgeLists, string? ForgeReason)`
- `ForgeLists { get; init; } -> bool` — The client part works here: the Gem Forge lists show gear of these kinds that has a socket.
- `ForgeReason { get; init; } -> string?` — Why not, when `ForgeLists` is false (a dedicated server has no forge screen).
- `Kinds { get; init; } -> GemSocketKinds` — The kinds this mod allows now (the union over mods is `Gems.SocketKinds`).
- `Server { get; init; } -> bool` — The server part works here: `Gear.GemSlot`, `Gems.AddSocket`, the rolls and data packs' `gemSlotOverride` on these...
- `ServerReason { get; init; } -> string?` — Why not, when `Server` is false (a game client without a server world, an older Kiln, an unknown game build).

## GemSocketStatus `0.2.5` — The outcome of `Gems.AddSocket`.
enum: Done, AlreadyHasSocket, KindNotAllowed, Equipped, NotFound, NotGear, Refused, Unavailable, Incomplete

## GemSourceOffer `0.2.7` — What `Gems.OfferChestGems` did.
- `GemSourceOffer(EntityId Player, EntityId Holder, IReadOnlyList<OfferedGem> Gems, string? Refusal)`
- `Gems { get; init; } -> IReadOnlyList<OfferedGem>` — The gems offered (loose gems of the container, at most 256 per player).
- `Holder { get; init; } -> EntityId` — The container.
- `Ok { get; } -> bool` — True when the offer was taken (possibly of no gems).
- `Player { get; init; } -> EntityId` — The player.
- `Refusal { get; init; } -> string?` — Why nothing was offered; null when it worked (an empty list is fine: no gems there).

## GemSourceOptions `0.2.7` — Options of `Gems.OfferChestGems`.
- `Lifetime { get; init; } -> TimeSpan` — How long the offer is good for, real time (default 30 s; 1 ms to 120 s).
- `PayFrom { get; init; } -> GemPayer` — Who pays when the player inserts or upgrades an offered gem (default: the player).
- `ReturnTo { get; init; } -> EntityId` — Where Recycle's essence goes when the player recycles an offered gem: none (the default) for the player, else a...

## GemTrigger `0.2.5` — When a gem's C# handler runs: `GemTrigger.OnHit`, `GemTrigger.OnKill`, `GemTrigger.OnBackstab`, `GemTrigger.OnHitTaken`, `GemTrigger.Passive`.
- `EnemiesOnly { get; } -> bool` — Only when the other side of the hit is an enemy faction (the game's own gems' "all enemies" mask: creatures, not...
- `Interval { get; } -> TimeSpan` — `GemTriggerKind.Passive`: how often the handler runs while the gem is worn.
- `Kind { get; } -> GemTriggerKind` — The trigger program this gem runs.
- `static OnBackstab(bool enemiesOnly = true) -> GemTrigger` — Each backstab the wearer lands.
- `static OnHit(bool crit = false, bool enemiesOnly = true) -> GemTrigger` — Each hit the wearer lands; with `crit` only critical hits.
- `static OnHitTaken(bool enemiesOnly = true) -> GemTrigger` — Each hit the wearer takes; `enemiesOnly`: only from an enemy faction.
- `static OnKill(bool enemiesOnly = true) -> GemTrigger` — Each killing blow the wearer lands.
- `static Passive(TimeSpan interval) -> GemTrigger` — Every `interval` while the gem is worn (at least `GemTrigger.PassiveStep`, at most one hour; it runs on the...
- `static readonly PassiveStep -> TimeSpan` — The shortest `GemTrigger.Passive` interval: the passive program's own step (250 ms).

## GemTriggerContext `0.2.5` — One trigger of a registered gem: who wore it, the hit, the gem and where it is socketed.
- `Backstab { get; } -> bool` — A backstab.
- `Blocked { get; } -> bool` — The hit was blocked.
- `Carrier { get; } -> ItemInstanceRef` — The item the gem is socketed in.
- `Crit { get; } -> bool` — A critical hit.
- `Damage { get; } -> int` — The health the hit took from its target (0: none, or it healed).
- `Definition { get; } -> GemDefinition` — The gem's definition.
- `Gem { get; } -> ItemId` — The gem item.
- `HealthChange { get; } -> int` — The target's health change of the hit as the game recorded it (negative: damage).
- `Impact { get; } -> EntityId` — The gem's impact entity (the running trigger program).
- `KillingBlow { get; } -> bool` — The hit killed its target.
- `Level { get; } -> int` — The gem's level (1..105): scale effects with it.
- `OtherIsEnemy { get; } -> bool` — The other side is of an enemy faction.
- `Player { get; } -> EntityId` — The wearer (a player).
- `Position { get; } -> WorldPosition` — Where the hit landed (the wearer's position is not sent for `GemTriggerKind.Passive`: 0).
- `Slot { get; } -> GemImpactSlot` — The equipment slot whose item carries the gem.
- `Source { get; } -> EntityId` — The hit's direct source (a projectile, an explosion, the attacker).
- `Step { get; } -> ulong` — The game's step of the signal.
- `Target { get; } -> EntityId` — The other side: the one hit (the target's root entity), for `GemTriggerKind.HitTaken` the attacker's root; none for...
- `TargetPart { get; } -> EntityId` — The entity the hit struck (a part of `GemTriggerContext.Target`, or the target itself); for...
- `Trigger { get; } -> GemTriggerKind` — What happened.
- `Weapon { get; } -> EntityId` — The weapon entity of the hit (none for some hits).

## GemTriggeredEvent `0.2.5` — A socketed gem did something: its impact program ran applyDamage, applyBuff or spawnEntity (or a native passed to `Natives.Observe`).
- `Gem { get; } -> EquippedGem` — The gem: its impact slot, carrier, gem item and level, and the gem impact's entity.
- `Info { get; } -> GemInfo?` — The gem's definition (`Gems.Get`; null when the catalog does not know it).
- `Involves(EntityId entity) -> bool` — Whether the event is about `entity` (the player or the target).
- `Native { get; } -> ImpactNativeEvent` — What the gem did: an `ImpactDamageEvent`, `ImpactBuffEvent`, `ImpactSpawnEvent` or another observed native.
- `Player { get; } -> EntityId` — The player whose gem it is.
- `Step { get; } -> ulong` — The step the native ran in.
- `Target { get; } -> EntityId` — Whom it did it to: the damage's or buff's target, the spawned entity; none for another native.

## GemTriggerKind `0.2.5` — What sets off a gem's C# handler (`GemDefinition.OnTrigger`).
enum: Hit, Crit, Kill, Backstab, HitTaken, Passive

## GrantOptions `0.2.36` — How `Abilities.GrantBuffWith` grants a buff: `Abilities.GrantBuff`'s source, and options of its own.
- `EndAtRejoin { get; init; } -> bool` — The buff also goes at the player's next join (Living Legends, PR #47 review).
- `Source { get; init; } -> EntityId` — The impact's root (credit, faction checks), as GrantBuff's `source`; none: the target.

## Harvesting `0.2.45` — One harvesting hit on one plant, bush, tree, rock or ore vein, credited to a player, so the game makes its own drops: the node's yield, the player's skill bonuses...
- `const Capability = "abilities.harvest" -> string` — The capability row of `Harvesting.Hit` and `Harvesting.TargetOf`: `abilities.harvest`.
- `static Hit(EntityId entity, EntityId player) -> HarvestResult` — Gives `entity` one harvesting hit credited to `player`: the game makes the drops a player's hit makes (its yield...
- `static TargetOf(EntityId entity) -> HarvestResult` — What `Harvesting.Hit` would hit for `entity` now, without hitting: `HarvestResult.Ok` when it can be harvested, with...

## HarvestResource `0.2.45` — What a resource node gives when it is hit: the game's kind of gathered resource.
enum: Other, Wood, Stone

## HarvestResult `0.2.45` — The answer of `Harvesting.Hit` or `Harvesting.TargetOf`: whether the entity was (or can be) harvested with a hit, which entity the hit lands on, and why not.
- `DisplayName { get; init; } -> string` — The name players see for the target (or for `HarvestResult.Entity` when there is no target), never null or empty...
- `DisplayNameSource { get; init; } -> DisplayNameSource` — Where `HarvestResult.DisplayName` comes from.
- `Entity { get; } -> EntityId` — The entity you asked about.
- `Impact { get; init; } -> EntityId` — The short-lived impact entity that delivers the hit (`Harvesting.Hit`; it removes itself about a second later).
- `Ok { get; } -> bool` — True when the hit was sent to the game (`Harvesting.Hit`) or the entity can be harvested now (`Harvesting.TargetOf`).
- `Planted { get; init; } -> bool` — The target is a planted crop's growth stage: `HarvestResult.Entity` is the planted crop (its growth root), or the...
- `Reason { get; } -> string?` — Why not; null when `HarvestResult.Ok`.
- `Resource { get; init; } -> HarvestResource` — What the target gives when hit (the game's kind); `HarvestResource.Other` when there is no target.
- `Status { get; } -> HarvestStatus` — How it went.
- `Target { get; init; } -> EntityId` — The entity the hit lands on: `HarvestResult.Entity` itself for a plant, bush, tree, rock or ore vein, or a planted...
- `Template { get; init; } -> Guid?` — The target's template, when there is a target.
- `TemplateName { get; init; } -> string?` — The target's template name (the game's debug name), when there is a target.

## HarvestStatus `0.2.45` — How a `Harvesting.Hit` or a `Harvesting.TargetOf` went.
enum: Ok, NotHarvestable, NotLoaded, WrongSide, Unavailable, NotAPlayer

## HitCause `0.2.51` — Resolved source attribution for a hit (`Abilities.CauseOf`).
- `HitCause(EntityId OwnerPlayer, HitCauseKind Kind, ItemId Item, uint SkillId, uint ProgramId, string? TemplateName, string DisplayName, EntityId OriginEntity)`
- `DisplayName { get; init; } -> string` — Non-null player-readable label (item display name -> skill display name -> readable template name -> kind fallback).
- `Item { get; init; } -> ItemId` — Triggering weapon, spell, arrow, thrown totem/consumable, or gem item (`ItemId.None` when none).
- `Kind { get; init; } -> HitCauseKind` — Classification of what caused the hit.
- `OriginEntity { get; init; } -> EntityId` — Totem, summon, buff, or impact entity associated with the hit (`EntityId.None` if none).
- `OwnerPlayer { get; init; } -> EntityId` — Root player resolved transitively through summons, totems, projectiles, buffs, and impacts (`EntityId.None` when...
- `ProgramId { get; init; } -> uint` — FNV-1a of the Impact program GUID (`0` when unknown).
- `SkillId { get; init; } -> uint` — Skill node id from `SkillIdComponent` when `HitCause.Kind` is `HitCauseKind.Skill` (`0` otherwise).
- `TemplateName { get; init; } -> string?` — Specific template name captured along the entity/spawn chain, skipping generic wrappers such as `Generic_Empty` or...

## HitCauseKind `0.2.51` — Classification of how a hit or damage instance originated (`HitCause.Kind`).
enum: Unknown, Direct, Summon, DoT, Proc, Skill, Gem, Mod

## ImpactBuffEvent — applyBuff ran (args: 0 buff type, 1 target, 2 damage setup, 4 duration).
- `Buff { get; } -> Guid` — The buff type's GUID (argument 0); empty when it is not connected.
- `Duration { get; } -> TimeSpan` — The buff's duration (argument 4); zero when it is not connected.
- `Target { get; } -> EntityId` — The entity that gets the buff (argument 1).

## ImpactConfigIds — Config ids of the shared vocabulary (docs/re/abilities.md section 1) and the C++-read cost ids, for keys that are not program variable names.
- `const AttackCategory = 606890942 -> uint` — The config id of the shared `AttackCategory` variable.
- `const AttackMod = 2236524794 -> uint` — The config id of the shared `AttackMod` variable (the attack multiplier).
- `const BuffType = 1524311620 -> uint` — The config id of the shared `BuffType` variable (a buff GUID).
- `const Damage = 1921402148 -> uint` — The config id of the shared `Damage` variable (a `DamageSetup`).
- `const DamageScaleAttribute = 1395916278 -> uint` — The config id of the shared `DamageScaleAttribute` variable.
- `const Duration = 319426290 -> uint` — The config id of the shared `Duration` variable.
- `const FuelAmount = 3360236544 -> uint` — The config id the game's own code reads as the fuel amount when a PayUsageCost event pays.
- `const FuelCharges = 3919228920 -> uint` — The config id the game's own code reads as the fuel charges when a PayUsageCost event pays.
- `const HitReactionType = 2178607591 -> uint` — The config id of the shared `HitReactionType` variable.
- `const IgnoreConsecutiveHits = 3602621489 -> uint` — The config id of the shared `IgnoreConsecutiveHits` variable.
- `const ManaCost = 2938334926 -> uint` — The config id the game's own code reads as the mana cost when a PayUsageCost event pays.
- `const Material = 3205040191 -> uint` — The config id of the shared `Material` variable.
- `const NoiseRange = 2710833586 -> uint` — The config id of the shared `NoiseRange` variable.
- `static Parse(string key) -> uint` — "0x..." text or a known alias -> config id; 0 when neither.
- `const PostWaitTime = 2854198668 -> uint` — The config id of the shared `PostWaitTime` variable.
- `const PushBackStrength = 3844426053 -> uint` — The config id of the shared `PushBackStrength` variable.
- `const SpawnTemplate = 4138173901 -> uint` — The config id of the shared `SpawnTemplate` variable (a template GUID).
- `const SpawnTemplate2 = 699017590 -> uint` — The config id of the shared `SpawnTemplate2` variable (a template GUID).
- `const SpecialAbilityCost = 770044405 -> uint` — The config id the game's own code reads as the special-ability cost when a PayUsageCost event pays.
- `const StaminaCost = 1920827256 -> uint` — The config id the game's own code reads as the stamina cost when a PayUsageCost event pays.
- `const WaitTime = 3793439602 -> uint` — The config id of the shared `WaitTime` variable.

## ImpactConfigs — Config values for `Abilities.RunImpact` and `Abilities.RunProgram`: key = a variable alias or name of the program ("NoiseRange", "Damage1", "SpawnTemplate_Pre"), a...
- `ImpactConfigs()` — An empty set of config values; keys compare without regard to case.

## ImpactDamageEvent — applyDamage ran (args: 0 wasBlocked, 1 attacker/root, 2 target, 3 position, 6 AttackMod, 12 push-back, 13 hit reaction, 14 damage setup).
- `Attacker { get; } -> EntityId` — The attacker or root (argument 1).
- `AttackMod { get; } -> float` — The attack multiplier (argument 6); 1 when the call site passes none.
- `Blocked { get; } -> bool` — True when the hit was blocked (argument 0, wasBlocked).
- `Damage { get; } -> DamageSetup` — The damage setup (argument 14); default when it is not connected.
- `Position { get; } -> WorldPosition` — The position of the hit (argument 3); default when the argument holds none.
- `Target { get; } -> EntityId` — The target (argument 2).

## ImpactEndedEvent — An instance reported by `ImpactStartedEvent` or `ImpactStartingEvent` no longer exists (its program finished or its entity was destroyed).
- `Impact { get; } -> ImpactRef` — The instance that no longer exists.
- `Step { get; } -> ulong` — The step in which Kiln saw that it was gone.

## ImpactFate `upcoming` — What the game can still do with an impact instance (`ImpactInstanceInfo.Fate`).
enum: Owned, Ending, Orphaned

## ImpactInstance — A live instance (tick thread: Pre/Post, handlers, OnLoad).
- `Alive { get; } -> bool` — Whether the instance still exists.
- `Find(string key) -> ImpactVariable?` — A variable by alias or debug name ("NoiseRange", "NoiseRange::value"), config id text ("0xa19409b2") or a known...
- `Find(uint configId) -> ImpactVariable?` — The variable bound to this config id; null when there is none (and for 0).
- `Flags { get; } -> uint?` — Instance flags (Initialized 1, Executed 2, Halt 8, Error 0x10, Destroy 0x40), or null when gone.
- `GetBool(string key) -> bool?` — A 1-byte variable read as a bool; null when there is none.
- `GetDamage(string key) -> DamageSetup?` — A 52-byte variable read as a `DamageSetup`; null when there is none.
- `GetFloat(string key) -> float?` — A 4-byte variable (`key` as for `ImpactInstance.Find`) read as a float; null when there is none.
- `GetGuid(string key) -> Guid?` — A 16-byte variable read as a GUID; null when there is none.
- `GetInt(string key) -> int?` — A 4-byte variable read as an int; null when there is none.
- `GetTime(string key) -> TimeSpan?` — An 8-byte variable read as engine time (int64 nanoseconds); null when there is none.
- `ImpactId { get; } -> uint` — The game's id of the instance.
- `Info() -> ImpactInstanceInfo?` `upcoming` — A snapshot of the instance now (since 0.2.0-dev.32.37: `Impacts.Get`); null when it is gone.
- `Read(ImpactVariable v) -> byte[]?` — The variable's bytes now; null when the instance is gone or the read was refused.
- `Release() -> ImpactReleaseResult` `upcoming` — Ends the instance through the game's end path when it is orphaned (since 0.2.0-dev.32.37: `Impacts.Release`); the...
- `Set(string key, object value) -> bool` — Sets a variable from a value (float, int, bool, TimeSpan, Guid, DamageSetup, byte[]), converted to the variable's type.
- `SetFloat(string key, float value) -> bool` — `ImpactInstance.Set` with a float.
- `SetInt(string key, int value) -> bool` — `ImpactInstance.Set` with an int.
- `Variables { get; } -> IReadOnlyList<ImpactVariable>` — The instance's variables (read once, then kept).
- `Write(ImpactVariable v, ReadOnlySpan<byte> bytes) -> bool` — Writes a variable.

## ImpactInstanceInfo `upcoming` — A snapshot of one live impact instance of the server world (`Impacts.Live`, `Impacts.Get`, the impact events).
- `Age { get; } -> TimeSpan?` — How long it has existed; null when Kiln did not note its creation (made before Kiln watched the pool).
- `DisplayName { get; } -> string` — The name players would see for what made it, never null or empty: its template's name (`TemplateInfo.DisplayName`)...
- `DisplayNameSource { get; } -> DisplayNameSource` — Where `ImpactInstanceInfo.DisplayName` comes from.
- `Fate { get; } -> ImpactFate` — What the game can still do with it.
- `Flags { get; } -> uint` — The instance's flags: Initialized 1, Executed 2, Halt 8, Error 0x10, Destroy 0x40, ShutdownScheduled 0x80.
- `HasTemplate { get; } -> bool` — True when `ImpactInstanceInfo.Template` is known.
- `ImpactId { get; } -> uint` — The game's id of the instance (its generation in the top byte: a reused slot gets a new id).
- `Instance { get; } -> ImpactInstance` — The live handle of this instance (variables, `ImpactInstance.Release`).
- `IsOrphaned { get; } -> bool` — True when the game will never end it by itself.
- `OrphanedFor { get; } -> TimeSpan?` — How long it has been orphaned, as far as a track saw it; null when no track noted it.
- `Parent { get; } -> EntityId` — Its ImpactHierarchy parent; none when it has none or Kiln did not see it.
- `Program { get; } -> Guid` — Its program's GUID (`Guid.Empty` when this world's registry no longer has the program).
- `ProgramId { get; } -> uint` — Its program's id (FNV-1a of the program GUID's bytes).
- `Reason { get; } -> ImpactOrphanReason` — Why it is orphaned (`ImpactOrphanReason.None` unless `ImpactInstanceInfo.Fate` is `ImpactFate.Orphaned`).
- `Release() -> ImpactReleaseResult` — Ends it through the game's end path when it is an orphan whose entity is gone (`Impacts.Release`).
- `Root { get; } -> EntityId` — Its impact entity's ImpactHierarchy root: the attacker, caster or owner (the source); none when it has none or Kiln...
- `Self { get; } -> EntityId` — Its impact entity (the entity it runs on).
- `Target { get; } -> EntityId` — Its impact entity's target (keen::ecs::TargetEntity); none when it has none or Kiln did not see it.
- `Template { get; } -> Guid` — Its impact entity's template (the hit, projectile, zone or buff template), read while that entity lived...
- `TemplateName { get; } -> string` — The template's engine name ("Base_Melee_Hit"), or "" when the template is not known.
- `Tracked { get; } -> bool` — True when a track (any mod's) covers it.

## ImpactNativeAccess `0.2.4` — Generated code of `ImpactNativeAttribute` methods: typed views of a call's arguments, and the registration hand-over.
- `static Connected(ref NativeCall call, int i) -> bool` — Argument `i` is a variable (not 0, not a raw value).
- `static Context(ref NativeCall call) -> NativeContext` — The call as the method's `NativeContext`.
- `static Provide(Action register) -> void` — The generated module initializer of a mod's [ImpactNative] methods: `register` runs at the next tick for the mod...
- `static RawValue(ref NativeCall call, int i) -> uint` — A `[Raw] uint` argument: the variable's value, or the raw value the program pushed.
- `static Ref<T>(ref NativeCall call, int i, uint type) -> T` — A live view of argument `i`'s variable as `T`.
- `static SetTime(ref NativeCall call, int i, TimeSpan value) -> void` — Writes a `TimeSpan` into a Time variable (ns = ticks * 100, saturated).
- `static Time(ref NativeCall call, int i) -> TimeSpan` — A Time variable (int64 nanoseconds) as a `TimeSpan` (ticks = ns / 100).

## ImpactNativeAttribute `0.2.4` — Makes a static method of a mod a synchronous Impact native "\<modid>.`ImpactNativeAttribute.Name`" (since 0.2.0-dev.29).
- `ImpactNativeAttribute(string name)`
- `Name { get; } -> string` — The native's name without the mod id.

## ImpactNativeEntryAttribute `0.2.4` — Generated code: the impact/natives.json entry of one [ImpactNative] method ("args" as JSON), which the SDK's KilnImpactNatives build task writes into the output's...
- `ImpactNativeEntryAttribute(string name, string args)`
- `Args { get; } -> string` — The entry's "args" array as JSON text.
- `Name { get; } -> string` — The native's name without the mod id.

## ImpactNativeEvent — A vanilla native ran inside a program (observe only; posted in the next Pre).
- `ArgBytes(int i) -> ReadOnlySpan<byte>` — The bytes of argument i's variable when it was larger than 4 bytes (else empty).
- `ArgCount { get; } -> int` — The number of arguments of the call.
- `ArgEntity(int i) -> EntityId` — Argument `i` as an entity; none when it is not connected.
- `ArgFloat(int i) -> float` — `ImpactNativeEvent.ArgU32` read as a float.
- `ArgU32(int i) -> uint` — The first 4 bytes of argument i's variable after the call (or the raw value).
- `Error { get; } -> byte` — The native's error byte: 0 = ok, 1 to 3 = the call suspended.
- `Impact { get; } -> ImpactRef` — The instance whose program called the native.
- `IsConnected(int i) -> bool` — True when argument `i` is a variable handle (0xFFFF0000|index), not 0 or a raw value.
- `Native { get; } -> uint` — The native's hash: FNV-1a-32 of its name.
- `NativeName { get; } -> string` — The native's name; its hash as `0x<hash>` when it is unknown.
- `RawArg(int i) -> uint` — The raw argument (a handle 0xFFFF0000|index, 0 = not connected, or a raw value).
- `Result { get; } -> byte` — The value the native pushed (applyDamage: 1 = the hit was not blocked).
- `Site { get; } -> uint` — The call-site id of the call in the program.
- `Step { get; } -> ulong` — The step the call ran in.

## ImpactNativeInfo — A native in the game's registry.
- `ImpactNativeInfo(uint Hash, string Name, int Argc, ImpactNativeKind Kind)`
- `Argc { get; init; } -> int` — The number of arguments.
- `Hash { get; init; } -> uint` — FNV-1a-32 of the native's name: what a program's call names.
- `Kind { get; init; } -> ImpactNativeKind` — Who registered it.
- `Name { get; init; } -> string` — The native's display name.

## ImpactNativeKind — Who registered a native in the game's registry (`ImpactNativeInfo.Kind`).
enum: Vanilla, Wrapped, Builtin, Managed, Sync `0.2.4`

## ImpactOptions — Options of `Abilities.RunImpact` / `Abilities.RunProgram`.
- `Components { get; init; } -> IReadOnlyList<SpawnComponent>?` — More spawn components (kiln.spawn's `SpawnOptions.Components`).
- `Configs { get; init; } -> ImpactConfigs?` — Config values for the instance (see `ImpactConfigs`).
- `Faction { get; init; } -> byte?` — The impact's faction (FactionType: Player 7, PlayerAlly 11, Vukah 3, ...).
- `Root { get; init; } -> EntityId` — The caster: the impact's ImpactHierarchy root and parent (kill credit, faction and same-root filters: the caster is...
- `Tag { get; init; } -> string?` — The tag kiln.spawn stores for the spawned entity (`SpawnOptions.Tag`).
- `Track { get; init; } -> bool` — Record the entity in kiln.spawn's per-world list (default: no; impacts are short-lived and never saved: they always...
- `YawDegrees { get; init; } -> float` — The spawned entity's yaw in degrees about the up axis.

## ImpactOrphanedEvent `upcoming` — A tracked instance was seen orphaned for the first time (`Impacts.Track`): nothing names it any more and the game will never end it.
- `Instance { get; } -> ImpactInstanceInfo` — The instance when Kiln saw it orphaned.
- `Reason { get; } -> ImpactOrphanReason` — Why it is orphaned.
- `Step { get; } -> ulong` — The step Kiln saw it in.
- `Template { get; } -> Guid` — Its template (`Guid.Empty` when not known).

## ImpactOrphanReason `upcoming` — Why an instance is orphaned (`ImpactInstanceInfo.Reason`).
enum: None, EntityGone, ImpactGone, Replaced

## ImpactPool `upcoming` — One reading of the server world's impact pool (`Impacts.Pool`).
- `ImpactPool(long Live, long LivePeak, long UsedBytes, long PeakBytes, long CapacityBytes, int Tracks)`
- `CapacityBytes { get; init; } -> long` — The allocator's size in bytes (16 MiB per server world on every build seen; a client world has no pool).
- `Live { get; init; } -> long` — Live impact instances.
- `LivePeak { get; init; } -> long` — Their peak this world session.
- `PeakBytes { get; init; } -> long` — Their peak.
- `PeakPercent { get; } -> double` — The peak as a percentage of the capacity.
- `Tracks { get; init; } -> int` — Tracks live now (every mod's).
- `UsedBytes { get; init; } -> long` — Bytes of the impact allocator in use.
- `UsedPercent { get; } -> double` — Bytes in use as a percentage of the capacity (0 to 100).

## ImpactPoolPressureEvent `upcoming` — The server world's impact memory reached a mod's threshold (`Impacts.WatchPressure`).
- `Pool { get; } -> ImpactPool` — The pool then.
- `Threshold { get; } -> double` — The threshold it reached, in percent.

## ImpactPressureWatch `upcoming` — A mod's watch of the impact pool's usage (`Impacts.WatchPressure`).
- `Crossed -> Action<ImpactPoolPressureEvent>?` — The pool reached `ImpactPressureWatch.Percent` (also posted as `ImpactPoolPressureEvent`), in this mod's context.
- `Dispose() -> void` — Stops the watch.
- `Percent { get; } -> double` — The threshold, in percent of the pool's capacity.
- `RearmBelow { get; } -> double` — The usage it must fall below before the watch fires again (0: it fires once).

## ImpactProgramInfo — A program in the game's ImpactRegistry.
- `ImpactProgramInfo(uint Id, Guid Guid, int CodeWords, int ShutdownWords, int Variables, int DataBytes, int StackSize, int Streams, bool FromKiln)`
- `CodeWords { get; init; } -> int` — Words of code in the program.
- `DataBytes { get; init; } -> int` — Bytes of variable data one instance holds.
- `FromKiln { get; init; } -> bool` — True when Kiln inserted the program (a mod's), false for a game program.
- `Guid { get; init; } -> Guid` — The program's GUID.
- `Id { get; init; } -> uint` — The program's id: FNV-1a of its GUID's bytes (`Programs.IdOf`).
- `ShutdownWords { get; init; } -> int` — Words of shutdown code.
- `StackSize { get; init; } -> int` — The program's stack size.
- `Streams { get; init; } -> int` — The streams the program uses, as bits: OnCollision 1, OnHit 2, OnParry 4, EntityInRange 8.
- `Variables { get; init; } -> int` — The number of variables.

## ImpactRef — A running Impact program instance: the game's impact id, its program, the entity it runs on and that entity's ImpactHierarchy root (the caster of a player ability...
- `ImpactRef()`
- `ImpactRef(uint ImpactId, uint ProgramId, EntityId Self, EntityId Root)`
- `ImpactId { get; init; } -> uint` — The game's id of the instance.
- `ProgramId { get; init; } -> uint` — The id of the instance's program (FNV-1a of its GUID's bytes).
- `Root { get; init; } -> EntityId` — The entity's ImpactHierarchy root: the caster of a player ability; none when it has none.
- `Self { get; init; } -> EntityId` — The entity the program runs on.

## ImpactReleasedEvent `upcoming` — Kiln put an instance on the game's end list for a mod: a track's clean-up (`ImpactReleasedEvent.Track` is that tracker) or a mod's `Impacts.Release`...
- `Instance { get; } -> ImpactInstanceInfo` — The instance when Kiln ended it.
- `Step { get; } -> ulong` — The step it was ended in.
- `Track { get; } -> ImpactTracker?` — The tracker whose clean-up ended it; null for a `Impacts.Release`.

## ImpactReleaseResult `upcoming` — What `Impacts.Release` did.
enum: Released, AlreadyEnding, Owned, EntityAlive, NotSetUp, NotFound

## ImpactSignalEvent — A program called kiln.Signal(value, tag): Kiln's bridge from Impact programs to mods (fire and forget; posted in the next Pre).
- `AsEntity { get; } -> EntityId` — `ImpactSignalEvent.Value` as an entity id (its first 4 bytes).
- `AsFloat { get; } -> float` — `ImpactSignalEvent.Value` as a float (its first 4 bytes); 0 when it is shorter.
- `AsInt { get; } -> int` — `ImpactSignalEvent.Value` as an int: its first 4 bytes, or a 1-byte value as that byte; 0 otherwise.
- `Impact { get; } -> ImpactRef` — The instance whose program signalled.
- `Site { get; } -> uint` — The call-site id of the signal in the program.
- `Step { get; } -> ulong` — The step the program signalled in.
- `Tag { get; } -> uint` — The tag the program passed (the second argument of `kiln.Signal`).
- `Value { get; } -> byte[]` — The bytes of the value argument: a variable's bytes, or the raw 32-bit value.
- `ValueTypeHash { get; } -> uint` — The value variable's type hash (0 = a raw u32).

## ImpactSpawnEvent — spawnEntity ran (args: 0 the spawned entity (when connected), 5 template, 6 transform).
- `Position { get; } -> WorldPosition` — Position of the transform argument (32.32 fixed point in the engine).
- `Spawned { get; } -> EntityId` — The spawned entity (argument 0); none when it is not connected.
- `Template { get; } -> Guid` — The template's GUID (argument 5); empty when it is not connected.
- `TemplateName { get; } -> string?` — The template's name; null when there is no template or Kiln does not know it.

## ImpactStartedEvent — An Impact instance was created and the game copied its config values in (observe only; one step later).
- `Impact { get; } -> ImpactRef` — The instance that was created.
- `Instance { get; } -> ImpactInstance` — The live instance, to read or write its variables while it exists.
- `Step { get; } -> ulong` — The step the instance was created in.
- `TemplateName { get; } -> string?` — The entity's template name (looked up now; null when the entity is gone).

## ImpactStartingEvent — Before an instance's first run (Forge-style "per cast" tweak): the instance exists with the game's config values and has not run yet; handlers change its variables...
- `Cancel() -> void` `0.2.33` — Cancels the instance before its first run (the entity is destroyed), told to the Gate as this mod's write of...
- `GetFloat(string key) -> float?` — A 4-byte variable read as a float (`key` as for `ImpactInstance.Find`); null when the program has no such variable.
- `Impact { get; } -> ImpactRef` — The instance that is about to run for the first time.
- `Instance { get; } -> ImpactInstance` — The instance, to read or write its variables before its first run.
- `RootIsPlayer { get; } -> bool` — True when the instance's root (the caster) is a player.
- `Scale(string key, float factor) -> bool` — Multiplies a float variable (e.g. "AttackMod", "NoiseRange").
- `Set(string key, object value) -> bool` — Sets a variable from a value (float, int, bool, `TimeSpan`, `Guid`, `DamageSetup` or byte[]), converted to the...
- `SetFloat(string key, float value) -> bool` — Writes a float variable.
- `Step { get; } -> ulong` — The step the instance was created in.
- `TemplateName { get; } -> string?` — The entity's template name (looked up now); null when the entity is gone.

## ImpactTracker `upcoming` — A mod's track of an impact program's or template's instances (`Impacts.Track`).
- `Active { get; } -> bool` — False once disposed (or once its mod unloaded).
- `AutoRelease { get; } -> bool` — Kiln ends this track's orphans whose impact entity is gone by itself.
- `AutoReleaseAfter { get; } -> TimeSpan` — After how long.
- `DisplayName { get; } -> string` — The name of what it tracks, never null or empty: the template's name, a name Kiln ships for the program, else one...
- `Dispose() -> void` — Stops the track and its clean-up.
- `Key { get; } -> Guid` — The program's or template's GUID the track covers.
- `Live() -> IReadOnlyList<ImpactInstanceInfo>` — Its live instances now (`Impacts.Live` of `ImpactTracker.Key`).
- `Orphaned -> Action<ImpactOrphanedEvent>?` — One of its instances was seen orphaned (`ImpactOrphanedEvent`), in this mod's context.
- `Released -> Action<ImpactReleasedEvent>?` — Its clean-up ended one of its instances (`ImpactReleasedEvent`), in this mod's context.

## ImpactTrackOptions `upcoming` — Options of a track (`Impacts.Track`).
- `AutoRelease { get; init; } -> bool` — True: Kiln ends this track's orphans whose impact entity is gone by itself, through the game's end path (the track's...
- `AutoReleaseAfter { get; init; } -> TimeSpan` — How long an instance must have been orphaned before `ImpactTrackOptions.AutoRelease` ends it (0: as soon as Kiln...

## ImpactValueType — What a variable holds, from its engine type.
enum: Bytes, UInt32, Int32, Float, Bool, Time, Entity, Float3, Guid, Damage

## ImpactVariable — A program variable.
- `ImpactVariable(int Index, uint NameHash, uint ConfigId, uint Type, int Size, int Offset, string Name)`
- `Alias { get; } -> string` — The name without the "::value" suffix and node prefixes ("NoiseRange", "Damage1").
- `ConfigId { get; init; } -> uint` — The config id that binds the variable to a config value; 0 when it is not bound.
- `Index { get; init; } -> int` — Its index (handle 0xFFFF0000 | index).
- `Name { get; init; } -> string` — Debug name, e.g. "NoiseRange::value".
- `NameHash { get; init; } -> uint` — The hash of the variable's name.
- `Offset { get; init; } -> int` — Where the variable sits in the instance's variable data, in bytes.
- `Size { get; init; } -> int` — The variable's size in bytes.
- `Type { get; init; } -> uint` — The engine's type hash (`ImpactVariable.ValueType` sorts the common ones).
- `ValueType { get; } -> ImpactValueType` — What the variable holds, from its type and size.

## ImpactVariableChangedEvent `0.2.2` — A mod changed a variable of a live Impact instance (`ImpactInstance.Write`, `ImpactInstance.Set` and the typed setters).
- `ImpactId { get; } -> uint` — The instance's id (`ImpactInstance.ImpactId`).
- `Instance { get; } -> ImpactInstance` — The instance, to read the value now.
- `Involves(EntityId entity) -> bool` — Whether the event is about `entity` (the instance's self).
- `Origin { get; } -> string` — The id of the mod that made the change ("" when Kiln made it for no mod).
- `ProgramId { get; } -> uint` — Its program.
- `Self { get; } -> EntityId` — Its self entity.
- `Variable { get; } -> string` — The variable's name.

## ItemUseResult `0.2.13` — What `Abilities.UseItem` did.
enum: Started, NotConsumable, NotOwnSlot, EmptySlot, SlotChanged, NotAPlayer, Dead, NotReady, Busy, ServerOnly

## NativeArg `0.2.4` — One argument of a typed native declaration (`Natives.DeclareTyped`), in ECALL order: argument 0 is the value the program pushes last.
- `NativeArg()`
- `NativeArg(string Type, NativeArgDirection Direction = NativeArgDirection.In, bool Optional = false, bool Raw = false, int Size = 0)`
- `Deconstruct(out string Type, out NativeArgDirection Direction, out bool Optional, out bool Raw, out int Size) -> void`
- `Direction { get; init; } -> NativeArgDirection` — What the native does with it (documentation; every argument is checked alike).
- `Equals(NativeArg other) -> bool`
- `static operator !=(NativeArg left, NativeArg right) -> bool`
- `static operator ==(NativeArg left, NativeArg right) -> bool`
- `Optional { get; init; } -> bool` — The program may leave it not connected (0).
- `Raw { get; init; } -> bool` — It takes a raw integer the program pushes (a literal), not only a variable.
- `Size { get; init; } -> int` — The variable's size in bytes; 0 = the size of `Type` when Kiln knows it, else any.
- `Type { get; init; } -> string` — The impact type name of the variable the program must pass: "sint32", "uint32", "float32", "bool", "Time"...

## NativeArgDirection `0.2.4` — What a native does with an argument (`NativeArg`).
enum: In, Out, InOut

## NativeAttachment `0.2.4` — A handler attached with `Natives.Attach`: its `NativeAttachment.State`; Dispose to detach.
- `Dispose() -> void` — Detaches it: from the next call on the handler is not called.
- `State { get; } -> NativeAttachmentState` — Where it stands now (any thread).

## NativeAttachmentState `0.2.4` — Where an attachment stands (`NativeAttachment.State`).
enum: Gone, Pending, Active, Off

## NativeCall — A synchronous call of a wrapped vanilla native, on the game's job thread inside the sim step.
- `ArgCount { get; } -> int` — The number of arguments of the call.
- `Bytes(int i) -> Span<byte>` — The bytes of argument i's variable, or empty (not connected, out of range).
- `CallOriginal() -> void` — Runs the game's native now with the current arguments (once).
- `Cancel() -> void` — The native does not run and the program gets 0 (applyDamage: no hit; applyBuff: no buff).
- `Decided { get; } -> bool` — The game's native ran (or a handler returned a value): later handlers see the outcome.
- `GetEntity(int i) -> EntityId` — `NativeCall.GetU32` as an entity id.
- `GetFloat(int i) -> float` — The variable's first 4 bytes as a float; 0 when the argument is not a variable of at least 4 bytes.
- `GetU32(int i) -> uint` — The variable's first 4 bytes as an unsigned integer; 0 when the argument is not a variable of at least 4 bytes.
- `ImpactId { get; } -> uint` — The id of the instance whose program made the call.
- `IsConnected(int i) -> bool` — True when argument `i` is a variable handle, not 0 or a raw value.
- `Native { get; } -> uint` — The native's hash: FNV-1a-32 of its name (`Natives.NameOf` gives the name).
- `ProgramId { get; } -> uint` — The id of that instance's program.
- `Raw(int i) -> uint` — Argument `i` as passed: a variable handle (0xFFFF0000|index), 0 (not connected) or a raw value.
- `ResultValue { get; } -> byte` — The value the program gets so far: the game's native's result, or the value a handler returned.
- `Return(byte value) -> void` — The native does not run; the program gets `value`.
- `Self { get; } -> EntityId` — The entity the program runs on.
- `SetFloat(int i, float v) -> bool` — Writes a float into a 4-byte variable.
- `SetU32(int i, uint v) -> bool` — Writes an unsigned integer into a 4-byte variable.
- `Site { get; } -> uint` — The call-site id of the call in the program.
- `VariableType(int i) -> uint` — The type hash of the variable argument `i` names; 0 when it is not a variable.

## NativeContext `0.2.4` — The call an `ImpactNativeAttribute` method answers (its optional first parameter, `in NativeContext ctx`): which instance, program and call site.
- `ImpactId { get; } -> uint` — The program instance's id.
- `Post(Action action) -> void` — Runs `action` on the tick thread before the next step's Pre handlers, as the native's mod (its...
- `Program { get; } -> uint` — The calling program's id (FNV-1a-32 of its GUID).
- `Root { get; } -> EntityId` — The instance's root entity (whose cast, hit or spawn it belongs to): the root of its `ImpactHierarchy`, read through...
- `Self { get; } -> EntityId` — The instance's own entity.
- `Site { get; } -> uint` — The ECALL's call-site id.
- `TryRead<T>(EntityId entity, out T value) -> bool` — Reads component `T` of another entity (or the instance's own) through impact_simulation's own accessors (its...
- `TryWrite<T>(EntityId entity, in T value) -> bool` — Writes component `T` of another entity through impact_simulation's own other_write accessor with the job's tracker...

## NativeHandler — A managed native: returns the value the program's ECALL pushes (0..255).
- `Invoke(NativeInvocation call) -> byte`

## NativeInvocation — A call of a managed Kiln native (tick thread, the step after the program called it).
- `ArgCount { get; } -> int` — The number of arguments of the call.
- `GetBool(int i) -> bool` — Argument `i` as a bool: the variable's first byte is not 0, or the raw argument is not 0.
- `GetBytes(int i) -> byte[]?` — The bytes of the variable argument `i` names; null when it is not a variable.
- `GetEntity(int i) -> EntityId` — Argument `i` as an entity id (read like `NativeInvocation.GetInt`).
- `GetFloat(int i) -> float` — Argument `i` as a float: the variable's first 4 bytes, or the raw argument when it is not a variable.
- `GetInt(int i) -> int` — Argument `i` as an int: the variable's first 4 bytes, or the raw argument when it is not a variable.
- `Impact { get; } -> ImpactRef` — The instance whose program made the call.
- `Instance { get; } -> ImpactInstance` — The live instance, to read or write the program's variables.
- `IsVariable(int i) -> bool` — True when argument `i` is a variable handle (0xFFFF0000|index), not 0 or a raw value.
- `Name { get; } -> string` — The native's name.
- `Raw(int i) -> uint` — Argument i as passed: a handle 0xFFFF0000|index, 0 (not connected) or a raw value.
- `SetBool(int i, bool value) -> bool` — Writes a bool into the variable argument `i` names, converted to its type.
- `SetEntity(int i, EntityId value) -> bool` — Writes an entity id into the variable argument `i` names.
- `SetFloat(int i, float value) -> bool` — Writes a float into the variable argument `i` names, converted to its type.
- `SetInt(int i, int value) -> bool` — Writes an int into the variable argument `i` names, converted to its type.
- `Site { get; } -> uint` — The ECALL's call-site id (unique per call site; the editor node id).
- `Variable(int i) -> ImpactVariable?` — The variable argument i names (null for a raw value or a variable index out of range).

## NativeParameter `0.2.4` — One parameter of an `ImpactNativeAttribute` native (`NativeRef`): its C# name and its typed declaration.
- `NativeParameter(string Name, NativeArg Arg)`
- `Arg { get; init; } -> NativeArg` — Its type, size, direction and flags.
- `Name { get; init; } -> string` — The parameter's name in the C# method (what Blocks bind by).

## NativeRef `0.2.4` — A mod's own `ImpactNativeAttribute` native, as the build generated it (`Natives.<Name>`): its name, its parameters and, once Kiln registered it (at the first tick...
- `NativeRef(string name, NativeParameter[] parameters)` — Generated code: one per [ImpactNative] method.
- `FullName { get; } -> string?` — "\<modid>.\<Name>" once registered; null before.
- `HashFor(string modId) -> uint` — The hash a program's ECALL names for this native in mod `modId` (FNV-1a-32 of "\<modid>.\<Name>").
- `Name { get; } -> string` — The native's name without the mod id.
- `Parameters { get; } -> IReadOnlyList<NativeParameter>` — The parameters in ECALL order (argument 0 first).
- `Register(NativeSyncHandler thunk) -> NativeResult` — Generated code: registers the native for the mod whose code runs (its typed declaration, then `Natives.RegisterSync`).
- `Registration { get; } -> NativeResult?` — The registration's result; null until Kiln registered it.

## NativeRegistrationRefusedEvent `0.2.4` — A synchronous native that `Natives.RegisterSync` accepted before the server world existed, and that the world's native registry then had no room for (posted in the...
- `Hash { get; } -> uint` — FNV-1a-32 of `NativeRegistrationRefusedEvent.Name`.
- `Name { get; } -> string` — "\<modid>.\<Name>".
- `Reason { get; } -> string` — Why.

## NativeResult `0.2.4` — What `Natives.RegisterSync` did: `NativeResult.Ok` with the native's `NativeResult.Hash`, or the game-state limit that refused it (`NativeResult.Reason`: the native...
- `NativeResult(bool Ok, string? Reason, uint Hash)`
- `Hash { get; init; } -> uint` — FNV-1a-32 of the full name (what a program's ECALL names), also when refused.
- `Ok { get; init; } -> bool` — The native is registered.
- `Reason { get; init; } -> string?` — Why not; null when `Ok`.

## NativeStage `0.2.4` — Where an attached handler runs in a native call (`Natives.Attach`).
enum: Before, Instead, After

## NativeState `0.2.4` — Where a Kiln native stands (`Natives.StateOf`).
enum: None, Waiting, Live, Refused, Dead

## NativeSyncHandler `0.2.4` — A synchronous Kiln native (`Natives.RegisterSync`): runs inside the program's ECALL, on the thread that runs the game's Impact programs, and returns the value the...
- `Invoke(ref NativeCall call) -> byte`

## NativeWrapHandler — A handler of `Natives.Wrap`: runs synchronously on the game's job thread for every call of the wrapped native.
- `Invoke(ref NativeCall call) -> void`

## OfferedGem `0.2.7` — One gem an offer listed: its token (Kiln's, unguessable), the gem, its slot and level when offered.
- `OfferedGem(ulong Token, ItemInstanceRef Gem, SlotId Slot, int Level)`
- `Gem { get; init; } -> ItemInstanceRef` — The gem item.
- `Level { get; init; } -> int` — Its level when it was offered.
- `Slot { get; init; } -> SlotId` — Its slot in the container that was offered from.
- `Token { get; init; } -> ulong` — Kiln's token for the offered gem; it cannot be guessed.

## `Optional<T>` `0.2.4` — An argument of an `ImpactNativeAttribute` method that the program may leave not connected (0): `Optional.HasValue` false then.
- `Optional()` — A connected argument.
- `Optional(T value)` — A connected argument.
- `GetValueOrDefault(T fallback = default(T)) -> T` — The value, or `fallback` when the argument is not connected.
- `HasValue { get; } -> bool` — The program connected the argument.
- `Value { get; } -> T` — The value.

## PreviewEffect `0.2.34` — One input of a preview: included in its numbers, or named as left out with the reason.
- `PreviewEffect(string Id, string DisplayName, DisplayNameSource DisplayNameSource, PreviewEffectKind Kind, bool Included, string Detail)`
- `Detail { get; init; } -> string` — What it adds, or why it is left out.
- `DisplayName { get; init; } -> string` — Its name for players, never null or empty.
- `DisplayNameSource { get; init; } -> DisplayNameSource` — Where `DisplayName` comes from.
- `Id { get; init; } -> string` — Kiln's id of the thing (an items or perks registry id, or a kind such as `caster.attributes`).
- `Included { get; init; } -> bool` — True when the numbers include it.
- `Kind { get; init; } -> PreviewEffectKind` — What kind of input it is.

## PreviewEffectKind `0.2.34` — What a preview took into account, or names as left out.
enum: Staff, Spell, Perk, Gem, CasterAttributes, Talent, Buff, Target

## PreviewGap `0.2.34` — Why a `PreviewValue` has no number.
enum: None, NotMapped, NotApplicable

## PreviewValue `0.2.34` — One number of a preview with its unit, or the reason it has none.
- `PreviewValue()`
- `PreviewValue(double? Value, string Unit, PreviewGap Gap, string? Why)`
- `Gap { get; init; } -> PreviewGap` — None, or why there is no number.
- `Known { get; } -> bool` — True when `PreviewValue.Value` is a number.
- `Unit { get; init; } -> string` — What it counts (`damage points per hit`, `probability (0-1)`, `s`, ...).
- `Value { get; init; } -> double?` — The number; null when `Gap` says why not.
- `Why { get; init; } -> string?` — The reason in words; null when there is a number.

## PushBack `upcoming` — How hard a hit pushes what it hits back.
enum: None, VerySmall, Small, Normal, Big, VeryBig, PullSmall, PullNormal

## RawAttribute `0.2.4` — On a `uint` parameter of an `ImpactNativeAttribute` method: the program may pass a raw integer (a literal) as well as a variable.

## SequenceEndedEvent — An actor's sequence ended (replaced by none or by another sequence).
- `Actor { get; } -> EntityId` — The actor whose sequence ended.
- `Duration { get; } -> TimeSpan` — Wall time it was seen running.
- `Sequence { get; } -> uint` — The sequence that ended: FNV-1a of the ActorSequenceResource GUID (`Abilities.IdOf`).

## SequenceOptions — How `Abilities.PlaySequence` starts a sequence.
- `AbortCurrent { get; init; } -> bool` — Abort the actor's current sequence (trigger ExternalAbortAndOverride, as fall damage does); false = ExternalTrigger...
- `static readonly Default -> SequenceOptions` — Abort what the actor is doing (ExternalAbortAndOverride), hold the keep-alive states.
- `HoldInputs { get; init; } -> bool` — Hold the states the sequence's KeepAlive and Loop events wait for (InRangeCombat, InRangeCombatShooting, ...: what a...
- `static readonly Queue -> SequenceOptions` — ExternalTrigger (the trigger the game's emotes use), hold the keep-alive states.

## SequenceStartedEvent — An actor started an action sequence (attack, spell cast, ability, hit reaction ...): its `Actor.sequenceRuntimeId` changed.
- `Actor { get; } -> EntityId` — The actor that started the sequence.
- `CallIndex { get; } -> int` — The sequence's call index (`Abilities.SequenceOf`).
- `Sequence { get; } -> uint` — FNV-1a of the ActorSequenceResource GUID (`Abilities.IdOf`).
- `TriggerTime { get; } -> long` — The sequence's trigger time, in ECS nanoseconds (`Abilities.SequenceOf`).

## SocketedGem `0.2.5` — A gem in a socket: the carrier item, the gem item and its level.
- `SocketedGem()`
- `SocketedGem(ItemInstanceRef Carrier, ItemId Gem, int Level)`
- `Carrier { get; init; } -> ItemInstanceRef` — The item that holds the socket.
- `Gem { get; init; } -> ItemId` — The gem item in the socket.
- `Level { get; init; } -> int` — The gem's level.

## SpellCombatPreview `0.2.34` — What `CombatPreview.PreviewSpell` found: the numbers Kiln has mapped, each with its unit, and the others as gaps with their reason; the inputs it took into account...
- `SpellCombatPreview(SpellPreviewStatus Status, string? Reason, EntityId Actor, ulong ContextRevision, ItemInstanceRef Staff, string StaffDisplayName, DisplayNameSource StaffDisplayNameSource, int StaffLevel, int StaffPower, ItemId Spell, string SpellDisplayName, DisplayNameSource SpellDisplayNameSource, int SpellLevel, int SpellPower, IReadOnlyList<SpellDamagePart> HitDamage, PreviewValue BaseHitDamage, PreviewValue CritProbability, PreviewValue CritFactor, PreviewValue CritDamage, PreviewValue ExpectedDamagePerCycle, PreviewValue CastInterval, IReadOnlyList<PreviewEffect> Effects)`
- `Actor { get; init; } -> EntityId` — The caster.
- `BaseHitDamage { get; init; } -> PreviewValue` — Their sum, damage points per hit, before the caster's attributes, critical hits and the target.
- `CastInterval { get; init; } -> PreviewValue` — The time from one legal cast start to the next.
- `ContextRevision { get; init; } -> ulong` — The context's current revision (also on a refusal: ask again with it).
- `CritDamage { get; init; } -> PreviewValue` — The damage of a critical hit on the neutral target (for a hit with a random factor, at its lowest...
- `CritFactor { get; init; } -> PreviewValue` — The game's raw critical factor (CritDamageMod): a critical hit adds (factor - 1) times the hit's base damage, so it...
- `CritProbability { get; init; } -> PreviewValue` — The chance of a critical hit (0-1): the sum the game compares its roll against (the caster's critical chance plus...
- `Effects { get; init; } -> IReadOnlyList<PreviewEffect>` — The inputs (a copy).
- `ExpectedDamagePerCycle { get; init; } -> PreviewValue` — The expected damage of one cast on one target: `SpellCombatPreview.HitsPerCast` hits, critical hits weighted by...
- `HitDamage { get; init; } -> IReadOnlyList<SpellDamagePart>` — The hit's damage per kind (a copy).
- `Ok { get; } -> bool` — True for `SpellPreviewStatus.Ok`.
- `Reason { get; init; } -> string?` — Why, for anything but Ok (it starts with the status: `StaleContext: ...`).
- `Spell { get; init; } -> ItemId` — The spell item.
- `SpellDisplayName { get; init; } -> string` — The spell's name for players.
- `SpellDisplayNameSource { get; init; } -> DisplayNameSource` — Where it comes from.
- `SpellLevel { get; init; } -> int` — The spell's level used.
- `SpellPower { get; init; } -> int` — The spell's power at that level.
- `Staff { get; init; } -> ItemInstanceRef` — The staff.
- `StaffDisplayName { get; init; } -> string` — The staff's name for players.
- `StaffDisplayNameSource { get; init; } -> DisplayNameSource` — Where it comes from.
- `StaffLevel { get; init; } -> int` — The staff's level.
- `StaffPower { get; init; } -> int` — The staff's power at that level (the game's formula).
- `Status { get; init; } -> SpellPreviewStatus` — Ok, or why not.

## SpellDamagePart `0.2.34` — The part of a hit of one kind of damage.
- `SpellDamagePart()`
- `SpellDamagePart(GearDamageKind Kind, double Damage)`
- `Damage { get; init; } -> double` — Damage points per hit of that kind.
- `Kind { get; init; } -> GearDamageKind` — The kind (cut to poison).

## SpellPreviewStatus `0.2.34` — How a `CombatPreview.PreviewSpell` ended.
enum: Ok, StaleContext, StaleStaff, NotOwned, NotAStaff, NotASpell, NotAPlayer

## SpellTargetKind `0.2.34` — The target a preview assumes.
enum: Neutral

## SpellTargetProfile `0.2.34` — The target of a preview (only `SpellTargetProfile.Neutral` in this release).
- `SpellTargetProfile(SpellTargetKind Kind)`
- `Kind { get; init; } -> SpellTargetKind` — The kind of target.
- `static Neutral { get; } -> SpellTargetProfile` — One eligible, dry, neutral target (no armour, no susceptibility).

## TerrainBlast `upcoming` — A crater for `ExplosionSpec.Terrain`: a terrain blast at the explosion's centre.
- `TerrainBlast(float Radius, TerrainStrength Strength)`
- `Keep { get; init; } -> bool` — As `TerrainDamageOptions.Keep`.
- `Radius { get; init; } -> float` — The crater's radius in metres (0.25 to `Explosions.MaxRadius`).
- `RespectKilnZones { get; init; } -> bool` — As `TerrainDamageOptions.RespectKilnZones`.
- `Strength { get; init; } -> TerrainStrength` — How hard it hits each hardness of material (`TerrainStrength.Tnt` ...).

## TerrainDamageOptions `upcoming` — Options of `Terrain.Damage` (Kiln.Terrain).
- `AllowLargeRadius { get; init; } -> bool` — Lets the radius go past `Explosions.MaxRadius` up to `Explosions.LargeRadiusLimit`.
- `Edit { get; init; } -> TerrainEdit` — What the blast does.
- `Keep { get; init; } -> bool` — Keep the crater over restarts (`Build.Keep` over the sphere's box).
- `LoadTimeout { get; init; } -> TimeSpan` — How long to wait for the ground under the sphere to load before giving up (`TerrainRefusal.NotLoaded`).
- `Owner { get; init; } -> EntityId` — Who the blast is for.
- `RespectKilnZones { get; init; } -> bool` — Kiln's protection zones that deny terraforming refuse the blast when they reach into its sphere (true, the default...

## TerrainDamageResult `upcoming` — What a terrain blast did.
- `TerrainDamageResult(bool Ran, TerrainRefusal Refusal)`
- `Confirmed { get; init; } -> bool` — True when Kiln saw the game's answer (the terraforming call of the blast's impact).
- `Impact { get; init; } -> EntityId` — The blast's impact entity (it removes itself after two seconds); none when nothing was spawned.
- `Ran { get; init; } -> bool` — The game's terraforming ran on the sphere.
- `Reason { get; init; } -> string` — What happened, in plain words, never null.
- `Refusal { get; init; } -> TerrainRefusal` — Why it did not, or `TerrainRefusal.None`.
- `ZoneId { get; init; } -> uint` — The zone that refused it (`TerrainRefusal.KilnZone`), else 0.

## TerrainEdit `upcoming` — What a terrain blast does to the ground (the game's terraforming kinds).
enum: Remove, Flatten, FlattenHorizontal, OvergrowthAdd, OvergrowthRemove, DecayAdd, DecayRemove

## TerrainRefusal `upcoming` — Why an explosion or a terrain blast did not happen, or did only in part.
enum: None, KilnZone, GamePermission, NotLoaded, Budget, Failed

## TerrainStrength `upcoming` — How hard a terrain blast hits each hardness of material: the damage it deals to one cell of that hardness (the game's `DamageTerraformingSetup`).
- `TerrainStrength()`
- `TerrainStrength(int Soft, int SlightlyHard, int ModeratelyHard, int Hard, int VeryHard)`
- `static readonly Barrel -> TerrainStrength` — An explosive barrel: 6000, 5500, 5000, 4500, 100.
- `Hard { get; init; } -> int` — Damage to hard material.
- `IsValid { get; } -> bool` — True when every damage is 0 or more.
- `static readonly Meteor -> TerrainStrength` — A meteor (and an explosive arrow): 3000, 2500, 2000, 1500, 100.
- `static readonly Mine -> TerrainStrength` — A scavenger mine: 4000, 3500, 3000, 2500, 100.
- `ModeratelyHard { get; init; } -> int` — Damage to moderately hard material (rough stone).
- `Scaled(double factor) -> TerrainStrength` — The same strength with every damage multiplied by `factor` (rounded half away from zero, at least 0).
- `SlightlyHard { get; init; } -> int` — Damage to slightly hard material (rough wood).
- `Soft { get; init; } -> int` — Damage to soft material (dirt, sand, snow).
- `static readonly SoftOnly -> TerrainStrength` — Soft ground only (a creature's small blast): 200, 100, 0, 0, 0.
- `static readonly Tnt -> TerrainStrength` — A first-tier bomb (TNT T1): 3000, 2500, 2000, 1500, 25.
- `static readonly TntT3 -> TerrainStrength` — A third-tier bomb (TNT T3): 3000, 2500, 2000, 1500, 50.
- `static readonly TntT4 -> TerrainStrength` — A fourth-tier bomb (TNT T4): 3000, 2500, 2000, 1500, 75.
- `VeryHard { get; init; } -> int` — Damage to very hard material (granite, iron, gold).
