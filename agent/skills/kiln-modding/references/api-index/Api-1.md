# Api (Kiln.Api): part 1 of 2

## ActionKind `0.2.28` — What an action speed applies to (`Kiln.ActionSpeed`, in Kiln.Combat), and the kind of a held item (`GameInputSample.HeldKind`, in Kiln.Client).
enum: Melee, Bow, Tool

## AdvancedApiAttribute — An advanced API: the mod's manifest needs `advanced: true` (analyzer rule).

## AnyThreadAttribute — Safe to call from any thread.

## BootContext `0.2.3` — What `Mod.OnBoot` gets: the mod's boot-author frame.
- `GameData { get; } -> IReadOnlyGameData` — The offline view of the game's data.
- `Generation { get; } -> ulong` — The process's boot generation.
- `ModId { get; } -> string` — The author's mod id.
- `Roles { get; } -> BootRoles` — Every role the mod may take in this process.

## BootDataResult `0.2.3` — What `IReadOnlyGameData.Read` found.
- `BootDataResult(bool Ok, string? Reason, BootDataValue? Data)`
- `Data { get; init; } -> BootDataValue?` — The record.
- `Ok { get; init; } -> bool` — True when `BootDataResult.Data` holds the record.
- `Reason { get; init; } -> string?` — Why not, in plain words; null when `BootDataResult.Ok`.

## BootDataValue `0.2.3` — One record of the game's data as the offline view read it.
- `BootDataValue(Guid ResourceId, uint TypeHash, int Part, Json.JsonElement Value)`
- `Part { get; init; } -> int` — The resource part.
- `ResourceId { get; init; } -> Guid` — The resource it came from.
- `TypeHash { get; init; } -> uint` — The resource type's hash.
- `Value { get; init; } -> Json.JsonElement` — The whole record as camelCase JSON (detached: valid after the frame).

## BootIssue `0.2.3` — One issue of the boot generation.
- `BootIssue(string ModId, string Kind, string Key, string Phase, string Code, string Reason)`
- `Code { get; init; } -> string` — What happened: DuplicateDefinition, CallbackFailed, Dependency, PrepareRefused, ShadowedByFile, ...
- `Key { get; init; } -> string` — The definition's key, or empty.
- `Kind { get; init; } -> string` — The definition's kind (plural, as in blocks/*.json), or empty.
- `ModId { get; init; } -> string` — The mod it is about (empty: none).
- `Phase { get; init; } -> string` — Where it happened: stage, callback, prepare, commit.
- `Reason { get; init; } -> string` — In plain words.

## BootModReport `0.2.3` — A mod's boot state, its committed definitions (`kind/key`) and its issues.
- `BootModReport(string ModId, ulong Generation, BootModState State, IReadOnlyList<string> Definitions, IReadOnlyList<BootIssue> Issues)`
- `Definitions { get; init; } -> IReadOnlyList<string>` — What it staged and the generation holds, as `kind/key`.
- `Generation { get; init; } -> ulong` — The process's boot generation (0: none).
- `Issues { get; init; } -> IReadOnlyList<BootIssue>` — Its issues.
- `ModId { get; init; } -> string` — The mod.
- `State { get; init; } -> BootModState` — Its part in it.

## BootModState `0.2.3` — A mod's part in this process's boot generation (`Mods.BootState`).
enum: NotParticipating, Staged, Committed, ExcludedCallback, ExcludedDependency, RejectedPrepare, GenerationAborted, MissedPhase, ActivationFault

## BootRoles `0.2.3` — Where a boot author runs, as the boot graph resolved it (a game client authors for every role it may take).
enum: DedicatedServer, HostedServer, Client

## BootThreadOnlyAttribute `0.2.3` — Call this only inside `Mod.OnBoot`, on the boot thread, before the game's entry point (a boot-author frame); no tick, world or player exists there.

## BuffId `upcoming` — A buff or debuff type: the game's BuffTypeId, FNV-1a-32 of the buff's 16 GUID bytes (the id the game's buff slots, saves and network carry, `GameBuffs.Ids.X`...
- `BuffId()`
- `BuffId(uint Value)`
- `DisplayName { get; } -> string` — The name players see for the buff, never null or empty: the game's text of its name (in the game's text language on...
- `DisplayNameIn(string? language) -> string` — The buff's name in `language` ("de-de"; null or "" for the game's text language), as `BuffId.DisplayName`.
- `DisplayNameSource { get; } -> DisplayNameSource` — Where `BuffId.DisplayName` comes from (`DisplayNameSource.Derived` for `BuffId.None`).
- `static FromGuidBytes(ReadOnlySpan<byte> guid) -> BuffId` — The id the game gives the buff with these 16 GUID bytes (as stored in the game's data).
- `static implicit operator BuffId(Guid buff) -> BuffId` — A buff's GUID, hashed as the game hashes it (`BuffId.Of`).
- `static implicit operator BuffId(uint id) -> BuffId` — A buff id (`GameBuffs.Ids.X`, `EntityBuff.Id`).
- `static implicit operator uint(BuffId id) -> uint` — The id, for every buff API that takes a `uint`.
- `IsNone { get; } -> bool` — True for `BuffId.None`.
- `static readonly None -> BuffId` — No buff (0).
- `static Of(Guid buff) -> BuffId` — The id the game gives the buff with this GUID: FNV-1a-32 of its 16 bytes (the game hashes a buff reference and reads...
- `static Parse(string text) -> BuffId` — A buff named as text: `"0x5ac4f364"` (a `GameBuffs.X` constant), `"5ac4f364"`, `"buff_5ac4f364"` (kiln.gamedata's...
- `static TryParse(string? text, out BuffId id) -> bool` — `BuffId.Parse` that answers false instead of throwing.
- `Value { get; init; } -> uint` — The id; 0 is none.

## BuffSlots `upcoming` — Where buffs sit on a character, as flags (the game's BuffSlotType: a food slot, the buffs, the debuffs, the rested slot, the terrain debuff slot).
enum: None, Food, Buff, Debuff, Rested, TerrainDebuff, All

## CancelableEvent — An event whose default outcome a handler can stop by setting `CancelableEvent.Canceled`.
- `Cancel() -> void` — Cancels the event: sets `CancelableEvent.Canceled`.
- `Canceled { get; set; } -> bool` — Set by a handler to stop the default outcome.
- `CanceledBy { get; } -> string?` — Who canceled it: the id of the mod whose handler set `CancelableEvent.Canceled` ("kiln" for Kiln's own handlers)...

## CancelableResultEvent — A `CancelableEvent` that also carries an `EventResult`.
- `Allow() -> void` — Sets `CancelableResultEvent.Result` to `EventResult.Allow`.
- `Decide(bool vanilla) -> bool` — The decision, with `vanilla` for `EventResult.Default`.
- `Deny() -> void` — Sets `CancelableResultEvent.Result` to `EventResult.Deny`.
- `Result { get; set; } -> EventResult` — The decision so far; `EventResult.Default` until a handler sets one.

## Capabilities — What works in this process, on this game build and side, and why something does not: one row per capability name, filled by the Kiln core (every sigdb feature, every...
- `static All { get; } -> IReadOnlyList<Capability>` — Every row, sorted by name (ordinal).
- `static Get(string name) -> Capability` — The row of `name`.
- `static Is(string name) -> bool` — Whether `name` works here: its row is `CapabilityState.Available`.
- `static IsHeld(string name) -> bool` `0.2.3` — Whether `name` is held back until its game test (`Capability.IsHeld`).
- `static Why(string name) -> string` — One sentence about `name` a mod can log: the name, the state, the reason in words, the reason code and who said so...

## Capability — One row of the capability registry: a name, whether it works, and why not.
- `Capability()`
- `Capability(string Name, CapabilityState State, CapabilityReason Reason, string ReasonText, string Source)`
- `IsAvailable { get; } -> bool` — `Capability.State` is `CapabilityState.Available`.
- `IsHeld { get; } -> bool` `0.2.3` — The capability is built but held back until it has been tested in a real game: it is `CapabilityState.Unavailable`...
- `Name { get; init; } -> string` — The capability's name: a sigdb feature (`items.fuel`), `kiln.<service>` for a service table being here...
- `Reason { get; init; } -> CapabilityReason` — Why it is off or pending; `CapabilityReason.None` when it works.
- `ReasonText { get; init; } -> string` — The reason in words, for a log line; empty when there is nothing to say (an available row may carry a note, such as...
- `SessionDependent { get; init; } -> bool` — The row depends on the session: it was reported `CapabilityState.Pending` at least once.
- `Source { get; init; } -> string` — Who made the report that is shown: `sigdb` (a feature row), `core` (a service row the core derived), else the...
- `State { get; init; } -> CapabilityState` — Whether it works.

## CapabilityChangedEvent — A row of the capability registry changed: posted on the bus (tick thread, at the start of the next step) for each row that is new, changed or removed.
- `Current { get; } -> Capability` — The row now.
- `Name { get; } -> string` — The capability's name.
- `Previous { get; } -> Capability` — The row before the change.

## CapabilityReason — Why a capability is off or pending (`Capability.Reason`).
enum: None, SymbolMissing, ServiceMissing, ServiceOlder, WrongSide, NeedsKilnClient, Policy, Faulted, Offline, Session, Unknown

## CapabilityState — Whether a capability works (`Capability.State`).
enum: Unavailable, Available, Pending

## CapacityChangedEvent `0.2.4` — A budget changed: its capacity, readiness or one of its counts.
- `Current { get; } -> CapacityInfo` — The budget now.
- `Previous { get; } -> CapacityInfo` — The budget before.
- `Quota { get; } -> string` — The quota's name: the capability row of the query that reads it (for example `gamedata.buff_budget`).

## CapacityInfo `0.2.4` — One budget: how much of a quota there is and who uses it.
- `CapacityInfo(uint Capacity, uint GameUsed, uint KilnUsed, uint Reserved, CapacityReadiness Readiness, bool Expanded, CapacityScope Scope, bool ExternalUsageUnknown, CapacityWorldToken? World, ulong Revision)`
- `Available { get; } -> uint?` — The room that is left, or null when the budget is not ready or its counts do not add up.
- `Capacity { get; init; } -> uint` — The quota.
- `Expanded { get; init; } -> bool` — The larger quota is really installed (not merely asked for in the configuration).
- `ExternalUsageUnknown { get; init; } -> bool` — Another loader's use could not be measured.
- `GameUsed { get; init; } -> uint` — What the game itself uses and Kiln cannot have.
- `KilnUsed { get; init; } -> uint` — What is in active use through Kiln: mods, Kiln's own services, other loaders' mods that register through Kiln.
- `Readiness { get; init; } -> CapacityReadiness` — Whether the counts are valid.
- `Ready { get; } -> bool` — True when the counts are valid.
- `Reserved { get; init; } -> uint` — Occupied for another reason: records kept for a mod that is gone, placeholders, room Kiln's services reserved and do...
- `Revision { get; init; } -> ulong` — The answering service's own counter: it rises whenever what it publishes changes, so two reads with the same...
- `Scope { get; init; } -> CapacityScope` — One budget for the process, or one per world.
- `World { get; init; } -> CapacityWorldToken?` — The world of a per-world budget; null for a process budget and when there is no world.

## CapacityQueryResult `0.2.4` — The answer of a budget query.
- `CapacityQueryResult(bool Ok, string? Reason, CapacityInfo Budget)`
- `Budget { get; init; } -> CapacityInfo` — The budget; its counts are 0 when it is not ready.
- `Ok { get; init; } -> bool` — True when `Budget` is ready.
- `Reason { get; init; } -> string?` — Null when `Ok`; else the name of `CapacityInfo.Readiness` (`NotReady`, `NoWorld`, `WorldEnded`...

## CapacityReadiness `0.2.4` — Whether a budget can be read now, and if not, why.
enum: NotReady, Ready, NoWorld, WorldEnded, UnknownExternalUsage, AccountingMismatch, NotFound

## CapacityScope `0.2.4` — Whether a budget is one for the process or one per world.
enum: Process, World

## CapacityWorldKind `0.2.4` — The world a per-world budget belongs to.
enum: Server, Client

## CapacityWorldToken `0.2.4` — Names one world of this process while it lives: its kind and the session's counter of that kind.
- `CapacityWorldToken()`
- `CapacityWorldToken(CapacityWorldKind Kind, uint Generation)`
- `Generation { get; init; } -> uint` — The session's counter of that kind; never 0 for a real world.
- `Kind { get; init; } -> CapacityWorldKind` — Which world.

## ClientMainThreadAttribute `0.2.3` — Runs on, or must be called from, the game client's main thread: the thread that runs the game's own UI frame and steps the client world.

## ClientOnlyAttribute — Works on a game client only.

## CommentAttribute — Text written above a config entry or section (several lines: use \n).
- `CommentAttribute(string text)`
- `Text { get; } -> string` — The text; several lines separated by `\n`.

## Config — The registry of every loaded mod's configs (Forge's `ModLoadingContext.registerConfig` + `ConfigTracker`).
- `static All { get; } -> IReadOnlyList<ConfigFile>` — Every registered config, by id.
- `static Directory { get; } -> string` — The folder of the config files: the profile's configDir (KILN_PATH_CONFIG), else `kiln/config`.
- `static Find(string id) -> ConfigFile?` — A config by id ("mymod", "mymod-server"), or null.
- `static Register<T>(ConfigKind kind = ConfigKind.Common, string? name = null) -> ModConfig<T>` — Registers the calling mod's config of type `T` and loads it: the file...
- `static RegisterWorld<T>(string? name = null) -> WorldConfig<T>` — Registers the calling mod's per-world config of type `T`: one file for each world, in the world's sidecar folder...
- `static Schema() -> Json.Nodes.JsonArray` — Schema and values of every config, as one JSON array.

## ConfigChangedEvent — A config's values changed while the server runs (not raised for the first load).
- `Changed { get; } -> IReadOnlyList<string>` — Key paths ("pvp.enabled") whose running value changed.
- `Config { get; } -> ConfigFile` — The config that changed.
- `Has(string path) -> bool` — True when the key path (compared without regard to case) is in `ConfigChangedEvent.Changed`.
- `ModId { get; } -> string` — The id of the mod that registered the config ("kiln" for Kiln's own).
- `PendingRestart { get; } -> IReadOnlyList<string>` — Key paths marked `RequiresRestartAttribute` whose file value changed: the running value stays until the mod reloads.
- `Source { get; } -> ConfigChangeSource` — What changed the config.

## ConfigChangeSource — What changed a config.
enum: File, Api, Server, World

## ConfigEntry — One entry of a config, as of now.
- `ConfigEntry(string Path, string Type, string? Comment, object? Default, object? Value, object? FileValue, double? Min, double? Max, IReadOnlyList<string> Options, bool RequiresRestart, bool Synced)`
- `Comment { get; init; } -> string?` — The text of the entry's `CommentAttribute`; null when it has none.
- `Default { get; init; } -> object?` — The default value.
- `FileValue { get; init; } -> object?` — The value in the file; it differs from `Value` while a restart is pending.
- `FromServer { get; init; } -> bool` — The running value came from the server (client side, while connected; see `ConfigFile.IsFromServer`).
- `Max { get; init; } -> double?` — The highest allowed value; null when there is none.
- `Min { get; init; } -> double?` — The lowest allowed value of a number or duration (its `RangeAttribute`); null when there is none.
- `Options { get; init; } -> IReadOnlyList<string>` — The names an enum entry (or a list of enums) accepts; empty for any other entry.
- `Path { get; init; } -> string` — The dotted key path ("pvp.enabled").
- `PendingRestart { get; } -> bool` — True when the file's value differs from the running one, so the change waits for a reload or restart.
- `Personal { get; init; } -> string?` `upcoming` — The author's `PersonalAttribute` hint on the entry, a section around it or the config class: null when there is...
- `RequiresRestart { get; init; } -> bool` — The entry has `RequiresRestartAttribute`.
- `SoftMax { get; init; } -> bool` `0.2.26` — The high end of the entry's `RangeAttribute` is soft (`RangeAttribute.SoftMax`): `ConfigEntry.Max` is where a slider...
- `SoftMin { get; init; } -> bool` `0.2.26` — The low end of the entry's `RangeAttribute` is soft (`RangeAttribute.SoftMin`): `ConfigEntry.Min` is where a slider...
- `Step { get; init; } -> double?` `0.2.17` — The slider step of the entry's `RangeAttribute` (`[Range(min, max, step)]`): editors move a slider from...
- `Synced { get; init; } -> bool` — The entry is marked `SyncedAttribute` (or sits in a section that is).
- `Type { get; init; } -> string` — "bool", "int", "float", "string", "enum", "duration" or "list\<...>".
- `Value { get; init; } -> object?` — The running value.

## ConfigFile — A registered config file (see `Config`).
- `Changed -> Action<ConfigChangedEvent>?` — Raised on the tick thread after values changed (file edit or `ConfigFile.Set`), in the context of the mod that added...
- `Entries { get; } -> IReadOnlyList<ConfigEntry>` — Every entry with its running and file value.
- `FilePath { get; } -> string` — Full path of the JSONC file.
- `Get(string path) -> object?` — The running value at `path`. unknown path
- `Id { get; } -> string` — The file name without ".json": "\<modid>", "\<modid>-server", "\<modid>-\<name>".
- `IsFromServer(string path) -> bool` — Whether `path`'s running value is the server's (see `ConfigFile.ServerValues`).
- `Kind { get; } -> ConfigKind` — The kind of config: where it applies and which file it is.
- `LastError { get; } -> string?` — Why the last read of the file was refused (bad JSON), or null.
- `LastWriteError { get; } -> string?` `0.2.3` — Why the last write of the file failed ("cannot write", the file and the reason: a read-only folder, a full disk), or...
- `LoadedAt { get; } -> DateTime?` — When the file was last read (UTC); null before.
- `ModId { get; } -> string` — The mod that registered it ("kiln" for Kiln's own).
- `PendingRestart { get; } -> IReadOnlyList<string>` — Key paths waiting for a restart (file value differs from the running value).
- `PerWorld { get; } -> bool` — The config belongs to a world (`Config.RegisterWorld`): its file lies in the world's sidecar folder beside...
- `Reload() -> void` — Reads the file now (Kiln also does this by itself when the file changes).
- `Save() -> void` — Writes the running values into the file (after the mod changed its `Value` in code).
- `Schema() -> Json.Nodes.JsonObject` — The schema and values as JSON (for the dashboard and an in-game editor).
- `SchemaJson(bool indented = true) -> string` — `ConfigFile.Schema` as JSON text, indented unless `indented` is false.
- `SchemaSnapshot() -> Json.Nodes.JsonObject` — The offline schema snapshot (schema/config-schema.schema.json): `ConfigFile.Schema` without values, for the launcher...
- `ServerValues { get; } -> IReadOnlyList<string>` — Client side: the key paths whose running value is the server's ([Synced] entries of a server or common config, while...
- `Set(string path, object? value) -> void` — Like `ConfigFile.TrySet`, but throws `ArgumentException` when the value is refused.
- `SnapshotPath { get; } -> string` — `<configDir>/.schema/<id>.json` (contracts.md 5.5).
- `SyncedValuesJson() -> string` — The values marked `SyncedAttribute`, as JSON.
- `TrySet(string path, object? value, out string error) -> bool` — Changes one entry: validates it (out of range is refused, not clamped), applies it (unless it requires a restart...
- `Type { get; } -> Type` — The config class.
- `ValuesJson(bool syncedOnly = false) -> string` — The running values as a JSON object (only `SyncedAttribute` entries with `syncedOnly`): what a server would send its...
- `Warnings { get; } -> IReadOnlyList<string>` — Corrections made at the last read (out-of-range values clamped, bad values replaced).
- `WorldId { get; } -> string?` — Per-world configs: the id of the world whose file is loaded, or null (no world open yet).

## ConfigIgnoreAttribute — Not part of the config file.

## ConfigKeyAttribute — The JSON key of an entry (default: the member name in camelCase).
- `ConfigKeyAttribute(string key)`
- `Key { get; } -> string` — The JSON key.

## ConfigKind — Where a config applies (Forge's `ModConfig.Type`).
enum: Common, Server, Client

## DecisionCompletedEvent `0.2.4` — Posted once for every decision when it has ended, in the Pre of a later step than the one that held the action: whatever the handlers of the cancelable event said...
- `DecisionCompletedEvent(DecisionResult result)`
- `Involves(EntityId entity) -> bool`
- `Result { get; } -> DecisionResult` — How the decision ended.

## DecisionId `0.2.4` — Names one decision (a held action a mod may allow or refuse) for as long as the process runs: the server world's epoch and the request's number in it.
- `DecisionId()`
- `DecisionId(ulong WorldEpoch, ulong Request)`
- `Request { get; init; } -> ulong` — The request's number, never 0, never reused in this process.
- `WorldEpoch { get; init; } -> ulong` — Counts the server worlds of this process, from 1.

## DecisionResult `0.2.4` — The end of one decision.
- `DecisionResult(DecisionId Id, DecisionTerminal Status, EntityId Subject, EntityId Actor, int? RequestedHealth, int? HealthBefore, int? AppliedHealth, string? Reason)`
- `Actor { get; init; } -> EntityId` — The entity that acted (the player picking up), or `EntityId.None`.
- `AppliedHealth { get; init; } -> int?` — The health read back afterwards.
- `HealthBefore { get; init; } -> int?` — The health read right before the answer was carried out.
- `Id { get; init; } -> DecisionId` — The decision.
- `Ok { get; } -> bool`
- `Reason { get; init; } -> string?` — Why, when not `DecisionResult.Ok`.
- `RequestedHealth { get; init; } -> int?` — The health a canceling handler asked for.
- `Status { get; init; } -> DecisionTerminal` — How it ended.
- `Subject { get; init; } -> EntityId` — The entity the action was about (the dying entity, the item on the ground, the player).

## Decisions `0.2.4` — Decisions: things the game is about to do that a mod may refuse (a death, a walk-over pickup, an equipment change).
- `static ReevaluatePickup(EntityId drop, EntityId receiver) -> PickupReevaluationResult` — Asks again about walk-over pickups that were refused (or allowed) for their current exposure: each exposure of...

## DecisionTerminal `0.2.4` — How a decision ended.
enum: Allowed, Prevented, AlreadyAlive, StaleEntity, NoPositiveRange, WriteRefused, TimeoutReleased, CapabilityReleased, SourceChanged, QueueDropped, WorldEnded

## DefinitionRefusalCode `0.2.4` — Why a definition was refused, as a value a mod can branch on.
enum: None, CapacityExceeded, UnknownBase, IdCollision, NameTaken, RegistryClosed, NoWorld, NotReady, StorageFailure, NotFound, OwnerInactive, RegistrationFailedRetained, Superseded, Removed, GameRefused

## DefinitionRegistrationChangedEvent `0.2.4` — A registration changed: a definition was registered, stored for the next start, refused after it had a receipt, or a stored one was settled at this start.
- `Current { get; } -> DefinitionRegistrationResult` — The registration now (its id, definition, kind, state, room, reason and revision).
- `ModId { get; } -> string` — The mod that owns the definition.
- `PreviousSlotsConsumed { get; } -> uint` — The room it occupied before.
- `PreviousState { get; } -> DefinitionRegistrationState?` — Its state before; null when it had no receipt.
- `World { get; } -> CapacityWorldToken?` — The world it belongs to, for a per-world registry; else null.

## DefinitionRegistrationKind `0.2.4` — The kinds of definition that register with a result.
enum: Vfx, Buff, BuildingMaterialPool

## DefinitionRegistrationOptions `0.2.4` — Options of a result-bearing definition call.
- `DefinitionRegistrationOptions(DefinitionTiming Timing = DefinitionTiming.RequireRegistered)`
- `Timing { get; init; } -> DefinitionTiming` — What the call may settle for.

## DefinitionRegistrationResult `0.2.4` — The answer of a result-bearing definition call, and of a receipt query.
- `DefinitionRegistrationResult(bool Ok, string? Reason, DefinitionRefusalCode Code, Guid RegistrationId, Guid Definition, DefinitionRegistrationKind Kind, DefinitionRegistrationState State, uint SlotsConsumed, ulong SnapshotRevision, IReadOnlyList<string> Warnings)`
- `Code { get; init; } -> DefinitionRefusalCode` — Why, as a value; `DefinitionRefusalCode.None` when `Ok`.
- `Definition { get; init; } -> Guid` — The definition's GUID.
- `Kind { get; init; } -> DefinitionRegistrationKind` — What was defined.
- `Ok { get; init; } -> bool` — True for `DefinitionRegistrationState.Registered` and `DefinitionRegistrationState.AcceptedNextStart`.
- `Reason { get; init; } -> string?` — Null when `Ok`; else why, in words.
- `RegistrationId { get; init; } -> Guid` — The receipt: stable for the same mod, kind, definition and content.
- `SlotsConsumed { get; init; } -> uint` — The room this definition occupies now (not an increase: a repeated call returns the same number); 0 when stored for...
- `SnapshotRevision { get; init; } -> ulong` — The service revision the answer was committed in (`CapacityInfo.Revision` of the same service).
- `State { get; init; } -> DefinitionRegistrationState` — What became of it.
- `Warnings { get; init; } -> IReadOnlyList<string>` — Things the author should know that did not stop it.

## DefinitionRegistrationState `0.2.4` — What became of a definition.
enum: Refused, Registered, AcceptedNextStart, Retained

## DefinitionTiming `0.2.4` — What a definition call may settle for.
enum: RequireRegistered, AllowNextStart

## DisplayNames `0.2.32` — Display names: what Kiln's types answer as `DisplayName` (since 0.2.0-dev.31.35).
- `static FromDebugName(string? debugName) -> string` — A readable name made from a game debug name: `"Material_T2_Ore_Copper"` is `"Copper Ore (T2)"`...

## DisplayNameSource `0.2.32` — Where a `DisplayName` came from.
enum: Derived, Game, Catalog, Mod

## EcsProgramBinding `0.2.4` — The outcome of `EcsPrograms.TryBind`.
- `EcsProgramBinding(bool Ok, string? Reason, WorldKind World, IDisposable? Handle)`
- `Handle { get; init; } -> IDisposable?` — The binding: dispose it to unbind (the mod's unload does too).
- `Ok { get; init; } -> bool` — True when the callback is bound and the world that runs now took the program, or no world of that kind runs yet (the...
- `Reason { get; init; } -> string?` — Why not, in words; null when `Ok`.
- `World { get; init; } -> WorldKind` — The world it was bound for.

## EcsProgramCallback — A worker-thread ECS update.
- `Invoke(EcsProgramContext context) -> void`

## EcsProgramContext — Access declared by this program.
- `EmitEvent(string name, ReadOnlySpan<byte> data) -> bool` — Sends an exact event payload through a declared output stream.
- `Entity { get; } -> EntityId` — The entity the callback runs for; none for a system program.
- `QueueAdd(EntityId entity, string component, ReadOnlySpan<byte> data) -> bool` — Adds component bytes at the end of this step.
- `QueueRemove(EntityId entity, string component) -> bool` — Removes a component at the end of this step.
- `ReadEvents(string name) -> byte[][]` — A copy of each event in this declared input stream, in queue order.
- `TryGet<T>(out T value, bool template = false) -> bool` `0.2.2` — `EcsProgramContext.TryRead` for a generated component type (`Kiln.Ecs.Health`): the declared name is the type's.
- `TryGetOther<T>(EntityId entity, out T value) -> bool` `0.2.2` — `EcsProgramContext.TryReadOther` for a generated component type.
- `TryGetWritable<T>(out T value) -> bool` `0.2.10` — `EcsProgramContext.TryReadWritable` for a generated component type (`Kiln.Ecs.SlotAttachment`): the declared name is...
- `TryRead<T>(string component, out T value, bool template = false) -> bool` — Reads a declared read component of the current entity.
- `TryReadOther<T>(EntityId entity, string component, out T value) -> bool` — Reads another entity through an otherRead declaration.
- `TryReadWritable<T>(string component, out T value) -> bool` `0.2.10` — Reads a declared write component of the current entity: its value now, before (or after) this call's...
- `TrySet<T>(T value) -> bool` `0.2.2` — `EcsProgramContext.TryWrite` for a generated component type.
- `TrySetOther<T>(EntityId entity, T value) -> bool` `0.2.2` — `EcsProgramContext.TryWriteOther` for a generated component type.
- `TryWrite<T>(string component, T value) -> bool` — Writes a declared write component of the current entity.
- `TryWriteOther<T>(EntityId entity, string component, T value) -> bool` — Writes another entity through an otherWrite declaration, marking replication/save dirtiness with the game's job tracker.
- `World { get; } -> WorldKind` `0.2.4` — The world this call runs in: `WorldKind.Server`, or for a client binding `WorldKind.Client` / `WorldKind.Prediction`.

## EcsProgramRefusedEvent `0.2.4` — A client world refused one of the calling mod's bound programs (a name that world's maps lack, a full program table, a fault of its callback there, its managed...
- `Key { get; } -> string` — Its key in the mod's kiln.programs.json.
- `ModId { get; } -> string` — The mod whose program it is.
- `Reason { get; } -> string` — Why, in kiln.world's words ("events_in: unknown event 'StopGuardingEvent'").
- `World { get; } -> WorldKind` — The world that refused it (`WorldKind.Client`, or `WorldKind.Prediction` for a prediction program, which lives in...

## EcsPrograms — Callbacks bound to scheduler declarations in the mod's kiln.programs.json.
- `static Available { get; } -> bool` — Whether boot declarations and callback binding work on this build.
- `static Bind(string key, EcsProgramCallback callback) -> IDisposable` — Binds one declaration belonging to the calling mod.
- `const ClientWorldCapability = "world.programs.client" -> string` `0.2.4` — The capability of `EcsPrograms.TryBind` for a client's worlds.
- `static SupportsOtherWrites { get; } -> bool` — Whether tracked other-entity writes work on this build.
- `static TryBind(string key, EcsProgramCallback callback, WorldKind world) -> EcsProgramBinding` `0.2.4` — Binds the calling mod's declaration `key` of its kiln.programs.json to `callback` for the world of `world`.

## EntityId — A server-world entity id.
- `EntityId()`
- `EntityId(uint Value)`
- `IsNone { get; } -> bool` — True for `EntityId.None`.
- `IsPlayer { get; } -> bool` — True for ids 1 to 1023, the engine's range for player entities.
- `static readonly None -> EntityId` — No entity (0).
- `Value { get; init; } -> uint` — The id; 0 is none.

## EntityRef — An entity as it was when it was captured: its id and the spawn serial it had then.
- `EntityRef()`
- `EntityRef(EntityId Id, ulong Serial)`
- `HasSerial { get; } -> bool` — True when the ref carries a spawn serial.
- `Id { get; init; } -> EntityId` — The entity id.
- `static implicit operator EntityId(EntityRef r) -> EntityId` — The entity id, for every API that takes an `EntityId`.
- `IsAlive { get; } -> bool` — True while the id still belongs to the spawn this ref captured.
- `IsNone { get; } -> bool` — True when this refers to no entity.
- `static readonly None -> EntityRef` — No entity.
- `static Of(EntityId entity) -> EntityRef` — Captures the entity's current serial.
- `Serial { get; init; } -> ulong` — An opaque spawn stamp from the entity source; 0 when the entity has none (then `EntityRef.IsAlive` can only check...

## EventEntityKey `0.2.4` — Which life of an entity id an event is about.
- `EventEntityKey()`
- `EventEntityKey(uint Entity, bool HasSpawnTime, ulong SpawnTime, ulong LifeSerial, ulong PlayerHandle, ulong JoinedStep)`
- `Entity { get; init; } -> uint` — The entity id.
- `HasSpawnTime { get; init; } -> bool` — False for a player that is told apart by its session alone; then `SpawnTime` is 0 and means nothing.
- `JoinedStep { get; init; } -> ulong` — The step at which Kiln saw the player join; 0 for anything else.
- `LifeSerial { get; init; } -> ulong` — Kiln's serial of this life, unique in this process.
- `PlayerHandle { get; init; } -> ulong` — A player's connection handle; 0 for anything else.
- `SpawnTime { get; init; } -> ulong` — The entity's spawn time as the game stores it.

## EventFilter `0.2.2` — What a subscription receives (`Events.On`).
- `Entities { get; init; } -> IReadOnlySet<EntityId>?` — Only events about one of these entities (the event type must be an `IEntityEvent`).
- `static ForEntities(IEnumerable<EntityId> entities) -> EventFilter` — Events about any of `entities`.
- `static ForEntity(EntityId entity) -> EventFilter` — Events about `entity` only: every event that names it (`IEntityEvent.Involves`).
- `Passes(KilnEvent ev) -> bool` — Whether `ev` passes this filter.

## EventHandlerInfo — A row of `Diagnostics.Handlers`.
- `EventHandlerInfo(string Event, string Owner, string Handler, EventPriority Priority, bool ReceiveCanceled, EventHandlerStats Stats)`
- `Event { get; init; } -> string` — The event type's full name.
- `Handler { get; init; } -> string` — "Type.Method" of the handler.
- `Owner { get; init; } -> string` — The id of the mod that subscribed ("kiln" for Kiln's own code).
- `Priority { get; init; } -> EventPriority` — Where the handler runs.
- `ReceiveCanceled { get; init; } -> bool` — Whether it also runs for canceled events.
- `Stats { get; init; } -> EventHandlerStats` — The time it has used.

## EventHandlerStats — Time spent in one handler since it subscribed (or since `Diagnostics.ResetStats`).
- `EventHandlerStats()`
- `EventHandlerStats(long Calls, double TotalMs, double MaxMs, int Faults)`
- `AverageMs { get; } -> double` — `EventHandlerStats.TotalMs` divided by `EventHandlerStats.Calls`; 0 before the first call.
- `Calls { get; init; } -> long` — How many times the handler ran.
- `Faults { get; init; } -> int` — The exceptions it threw.
- `MaxMs { get; init; } -> double` — The longest single call, in milliseconds.
- `TotalMs { get; init; } -> double` — The time spent in it, in milliseconds.

## EventPriority — Order in which handlers run.
enum: Highest, High, Normal, Low, Lowest, Monitor

## EventResult — Outcome of an event that asks for a decision (Forge's `Event.Result`).
enum: Default, Allow, Deny

## Events — Kiln's event bus, shared by all mods and services (Forge's `EVENT_BUS`).
- `static Enqueue(KilnEvent ev) -> void` — Posts `ev` on the tick thread at the start of the next step.
- `static HasSubscribers(Type type) -> bool` — Whether anything listens for events of `type`.
- `static HasSubscribers<T>() -> bool` — Whether anything listens for `T` (or a base class of it).
- `const MaxDepth = 32 -> int` — How deep posts inside handlers may nest before `Events.Post` refuses (a loop between handlers).
- `const MaxFaults = 5 -> int` — A handler is removed after this many exceptions.
- `static On<T>(Action<T> handler, EventFilter filter, EventPriority priority = EventPriority.Normal, bool receiveCanceled = false) -> EventSubscription` `0.2.2` — Subscribes `handler` to the events of `T` that pass `filter`: with `EventFilter.Entities`, only events about one of...
- `static On<T>(Action<T> handler, EventPriority priority = EventPriority.Normal, bool receiveCanceled = false) -> EventSubscription` — Subscribes `handler` to `T` and every event derived from it.
- `static Post<T>(T ev) -> T` — Runs every handler for `ev` in priority order (then subscription order) and returns it, so the poster can read...
- `static Register(object target) -> IReadOnlyList<EventSubscription>` — Subscribes every `SubscribeAttribute` method of `target` (instance and static methods of its type; pass a `Type` for...
- `static Subscriptions { get; } -> IReadOnlyList<EventSubscription>` — All active subscriptions (diagnostics).
- `static Unregister(object target) -> int` — Removes every subscription `Events.Register` made for `target`.

## Events.Diagnostics — Handler timings and counters.
- `static HandlerCalls { get; } -> long` — Handler calls, since the start.
- `static Handlers { get; } -> IReadOnlyList<EventHandlerInfo>` — Every active handler with its timing, slowest total first.
- `static Posts { get; } -> long` — Posts that had at least one handler, since the start.
- `static Queued { get; } -> int` — Events waiting in `Events.Enqueue`'s queue.
- `static ResetStats() -> void` — Zeroes every handler's timing (not the fault counts).

## EventSubscription — One handler on the bus.
- `Active { get; } -> bool` — False once the subscription was removed: disposed, its mod unloaded, or too many faults.
- `Dispose() -> void` — Unsubscribes the handler.
- `Filter { get; } -> EventFilter?` `0.2.2` — What this handler receives (`Events.On`); null: every event of its type.
- `Name { get; } -> string` — "Type.Method" of the handler (diagnostics).
- `Owner { get; } -> string` — Id of the mod that subscribed ("kiln" for Kiln's own code).
- `Priority { get; } -> EventPriority` — Where the handler runs among the handlers of the event.
- `ReceiveCanceled { get; } -> bool` — Whether it also runs for events an earlier handler canceled.
- `Stats { get; } -> EventHandlerStats` — The time this handler has used.
- `Type { get; } -> Type` — The event type the handler subscribed to; a handler of a base class also receives derived events.

## Game — Process-wide facts about the running server and Kiln.
- `static AssertTickThread() -> void` — Throws unless this is the tick thread.
- `static HasFeature(string name) -> bool` — Whether a Kiln capability (e.g. `"tick"`, `"log.mirror"`, `"items.fuel"`) works here: `Capabilities.Is`, which also...
- `static IsHost { get; } -> bool` `0.2.39` — True when this code runs on the world's host: a game client that runs the world's server for a player of its own...
- `static IsHostPlayer(EntityId player) -> bool` `0.2.39` — True when `player` is the hosting player: the character of the game that runs this world on a host (`Game.IsHost`).
- `static IsTickThread { get; } -> bool` — True on the server-world tick thread, where game state may be touched.
- `static KilnVersion { get; } -> string` — The version of the Kiln that is running.
- `static Language { get; } -> string` — The language mod texts are shown in, as a lower-case tag: `"en-us"`, `"de-de"`, `"pt-br"` (the game's own language...

## GameEvents — The game's ECS events of one step, and posting events into its queue (kiln.types).
- `static Each(GameType type, Action<ReflectedValue> handler) -> int` `0.2.13` — `GameEvents.Each` for a type resolved once (`GameTypes.Find`, `GameTypes.Events`): no name lookup at all.
- `static Each(string type, Action<ReflectedValue> handler) -> int` — Every event of `type` the server world produced in the step that just ended (call it in `Context.Tick.Post`).
- `static Post(GameType type, IReadOnlyDictionary<string, object?> fields) -> bool` `0.2.13` — `GameEvents.Post` for a type resolved once.
- `static Post(string type, IReadOnlyDictionary<string, object?> fields) -> bool` — Posts an event with the named fields set (checked; unnamed fields, including timeStamp, are 0).

## GameField — A field of a reflected struct.
- `GameField()`
- `GameField(string Name, GameType Type, int Offset)`
- `Name { get; init; } -> string` — The field's name.
- `Offset { get; init; } -> int` — Where the field starts, in bytes, in the struct that declares it.
- `Type { get; init; } -> GameType` — The field's type.

## GameLogEvents — Lines of the game's own log.
- `Line -> Action<LogLevel, string>?` — One game log line (without trailing newline), on the tick thread, a step or so after it was written.

## GamePixelFormat `0.2.13` — The game's pixel formats (`keen::PixelFormat`), with the game's numbers: the value a texture resource stores is the enum value.
enum: None, R4G4UnormPack8, R4G4B4A4UnormPack16, B4G4R4A4UnormPack16, R5G6B5UnormPack16, B5G6R5UnormPack16, R5G5B5A1UnormPack16, B5G5R5A1UnormPack16, A1R5G5B5UnormPack16, R8Unorm, R8Snorm, R8Uscaled, R8Sscaled, R8Uint, R8Sint, R8Srgb, R8G8Unorm, R8G8Snorm, R8G8Uscaled, R8G8Sscaled, R8G8Uint, R8G8Sint, R8G8Srgb, R8G8B8Unorm, R8G8B8Snorm, R8G8B8Uscaled, R8G8B8Sscaled, R8G8B8Uint, R8G8B8Sint, R8G8B8Srgb, B8G8R8Unorm, B8G8R8Snorm, B8G8R8Uscaled, B8G8R8Sscaled, B8G8R8Uint, B8G8R8Sint, B8G8R8Srgb, R8G8B8A8Unorm, R8G8B8A8Snorm, R8G8B8A8Uscaled, R8G8B8A8Sscaled, R8G8B8A8Uint, R8G8B8A8Sint, R8G8B8A8Srgb, B8G8R8A8Unorm, B8G8R8A8Snorm, B8G8R8A8Uscaled, B8G8R8A8Sscaled, B8G8R8A8Uint, B8G8R8A8Sint, B8G8R8A8Srgb, A8B8G8R8UnormPack32, A8B8G8R8SnormPack32, A8B8G8R8UscaledPack32, A8B8G8R8SscaledPack32, A8B8G8R8UintPack32, A8B8G8R8SintPack32, A8B8G8R8SrgbPack32, A2R10G10B10UnormPack32, A2R10G10B10SnormPack32, A2R10G10B10UscaledPack32, A2R10G10B10SscaledPack32, A2R10G10B10UintPack32, A2R10G10B10SintPack32, A2B10G10R10UnormPack32, A2B10G10R10SnormPack32, A2B10G10R10UscaledPack32, A2B10G10R10SscaledPack32, A2B10G10R10UintPack32, A2B10G10R10SintPack32, R16Unorm, R16Snorm, R16Uscaled, R16Sscaled, R16Uint, R16Sint, R16Sfloat, R16G16Unorm, R16G16Snorm, R16G16Uscaled, R16G16Sscaled, R16G16Uint, R16G16Sint, R16G16Sfloat, R16G16B16Unorm, R16G16B16Snorm, R16G16B16Uscaled, R16G16B16Sscaled, R16G16B16Uint, R16G16B16Sint, R16G16B16Sfloat, R16G16B16A16Unorm, R16G16B16A16Snorm, R16G16B16A16Uscaled, R16G16B16A16Sscaled, R16G16B16A16Uint, R16G16B16A16Sint, R16G16B16A16Sfloat, R32Uint, R32Sint, R32Sfloat, R32G32Uint, R32G32Sint, R32G32Sfloat, R32G32B32Uint, R32G32B32Sint, R32G32B32Sfloat, R32G32B32A32Uint, R32G32B32A32Sint, R32G32B32A32Sfloat, R64Uint, R64Sint, R64Sfloat, R64G64Uint, R64G64Sint, R64G64Sfloat, R64G64B64Uint, R64G64B64Sint, R64G64B64Sfloat, R64G64B64A64Uint, R64G64B64A64Sint, R64G64B64A64Sfloat, B10G11R11UfloatPack32, E5B9G9R9UfloatPack32, D16Unorm, X8D24UnormPack32, D32Sfloat, S8Uint, D16UnormS8Uint, D24UnormS8Uint, D32SfloatS8Uint, BC1RgbUnormBlock, BC1RgbSrgbBlock, BC1RgbaUnormBlock, BC1RgbaSrgbBlock, BC2UnormBlock, BC2SrgbBlock, BC3UnormBlock, BC3SrgbBlock, BC4UnormBlock, BC4SnormBlock, BC5UnormBlock, BC5SnormBlock, BC6HUfloatBlock, BC6HSfloatBlock, BC7UnormBlock, BC7SrgbBlock

## GameSystem — One of the game's ECS systems, with its profiler numbers.
- `GameSystem(int Index, string Name, ulong Rva, bool Enabled, ulong Calls, double Milliseconds, string World)`
- `Calls { get; init; } -> ulong` — How many times it ran since the profiler started.
- `Enabled { get; init; } -> bool` — False while the system is switched off (the game skips it).
- `Index { get; init; } -> int` — The system's position in the list, which is sorted by name.
- `Milliseconds { get; init; } -> double` — CPU time since the profiler started, summed over every thread.
- `Name { get; init; } -> string` — The system's name (`stamina_depletion_sprint`).
- `Rva { get; init; } -> ulong` — Where the system's update function is, relative to the image base.
- `World { get; init; } -> string` — Where it ran while profiling: `"server"`, `"client"` or `"both"`; empty when it has no calls.

## GameSystems — The game's ECS systems (the code it runs every step: stamina drain, durability loss, fall damage, spawners...) and their profiling data (kiln.types).
- `static All { get; } -> IReadOnlyList<GameSystem>` — Every system, sorted by name.
- `static Available { get; } -> bool` — Whether switching and profiling work on this build.
- `static Find(string name) -> GameSystem?` — The system with this name; null when there is none, or kiln.types is not running.
- `static Hook(string name, Action? before = null, Action? after = null) -> IDisposable` — Runs callbacks immediately before and after a game's system update, once per slice.
- `static Profile(bool on) -> void` — On: starts the profiler from zero.
- `static ProfileSeconds { get; } -> double` — How long the profiler has run (or ran), seconds.
- `static Profiling { get; } -> bool` — True while the profiler runs.
- `static Search(string words) -> IEnumerable<GameSystem>` — Systems whose name holds every word: `Search("fall damage")` finds fall_damage_infliction.
- `static SetEnabled(string name, bool enabled) -> void` — Claims or releases this caller's disabling switch.
- `static Stats() -> IReadOnlyList<GameSystem>` — The systems that ran while profiling, costliest first.
- `static TurnAllOn() -> int` — Releases this caller's switches.

## GameTexture `0.2.13` — Game texture pixels in code: decodes the bytes of a game texture (any `GamePixelFormat` kiln mode's `image.decode_texture` reads) to RGBA8 pixels, and encodes RGBA8...
- `static ByteSize(GamePixelFormat format, int width, int height) -> int` — The bytes of one image of `width` x `height` in `format` (block formats: whole 4x4 blocks).
- `static Decode(ReadOnlySpan<byte> data, GamePixelFormat format, int width, int height) -> byte[]` — Decodes one image of `width` x `height` pixels in `format` to RGBA8 (`width * height * 4` bytes).
- `static DecodeMip(ReadOnlySpan<byte> mipChain, GamePixelFormat format, int width, int height, int mip) -> byte[]` — Decodes level `mip` of a mip chain: the levels one after another, largest first, as a game texture's data holds them.
- `static Encode(ReadOnlySpan<byte> rgba, int width, int height, GamePixelFormat format) -> byte[]` — Encodes RGBA8 pixels (`width * height * 4` bytes) to `format`.
- `static MipOffset(GamePixelFormat format, int width, int height, int mip) -> int` — Where level `mip` of a mip chain starts: the sum of `GameTexture.ByteSize` of the larger levels.

## GameType — One of the game's reflected types (about 11,000 on the server, 12,600 in the game).
- `Alignment { get; } -> int` — The type's alignment in bytes.
- `AllFields { get; } -> IEnumerable<GameField>` — Every field, base classes first.
- `ArrayLength { get; } -> int` — A static array's element count (0 for other kinds).
- `Base { get; } -> GameType?` — A struct's base class, or null.
- `Defaults { get; } -> byte[]?` — The game's default value (`GameType.Size` bytes), or null when the type has none.
- `EnumValues { get; } -> IReadOnlyList<(string Name, long Value)>` — An enum's or bitmask's values (name, value).
- `Field(string name) -> GameField?` — A field by name, base classes included (a derived class's field hides a base class's of the same name).
- `FieldCount { get; } -> int` — Own fields (struct) or values (enum, bitmask).
- `Fields { get; } -> IReadOnlyList<GameField>` — Own fields, in the game's order.
- `Flags { get; } -> byte` — The game's flags byte for the type.
- `Hash { get; } -> uint` — FNV-1a-32 of `GameType.QualifiedName`: the key of the game's component and event lookups.
- `ImpactName { get; } -> string?` `0.2.3` — The name Impact scripts use for this type: `"ecs.Health"` for `keen::ecs::Health`, `"float32"` for `keen::float32`...
- `Index { get; } -> int` — The type's position in the game's type table.
- `Inner { get; } -> GameType?` — A struct's base class; an array's, optional's or typedef's element or target; else null.
- `Kind { get; } -> GameTypeKind` — The game's primitive kind of the type.
- `Name { get; } -> string` — "Health".
- `QualifiedName { get; } -> string` — "keen::ecs::Health".
- `Resolved { get; } -> GameType` — The type a typedef names (followed to the end), else this type.
- `Size { get; } -> int` — The type's size in bytes.

## GameTypeKind — The game's primitive kinds (kiln_types.h KILN_TYPE_*).
enum: None, Bool, U8, S8, U16, S16, U32, S32, U64, S64, F32, F64, Enum, Bitmask8, Bitmask16, Bitmask32, Bitmask64, Typedef, Struct, StaticArray, DsArray, DsString, DsOptional, DsVariant, BlobArray, BlobString, BlobOptional, BlobVariant, ObjectReference, Guid

## GameTypes — The game's reflected types: every name, size, field, base class, enum value and default value of the running build, read from the game itself (kiln.types).
- `static All { get; } -> IEnumerable<GameType>` — Every type, in the game's order (read-only, built once per type table).
- `static Available { get; } -> bool` — Whether the type table was found on this build.
- `static ByHash(uint hash) -> GameType?` — The type whose `GameType.Hash` is `hash`; null when there is none or kiln.types is not running.
- `static ByImpactName(string impactName) -> GameType?` `0.2.3` — The one type whose `GameType.ImpactName` is `impactName` exactly (ordinal, case-sensitive; a short or qualified name...
- `static Components { get; } -> IReadOnlyList<GameType>` — The game's ECS component types (read-only, built once per type table).
- `static Count { get; } -> int` — The number of types in the table; 0 when kiln.types is not running.
- `static Events { get; } -> IReadOnlyList<GameType>` — The game's ECS event types (read-only, built once per type table).
- `static Find(string name) -> GameType?` — By name: "keen::ecs::Health" exactly, or a short name ("Health", "ItemInfo") that is unique.
- `static FindAllByImpactName(string impactName) -> IReadOnlyList<GameType>` `0.2.3` — Every type whose `GameType.ImpactName` is `impactName` exactly (ordinal), in the game's order; empty when none.
- `static Search(string words) -> IEnumerable<GameType>` — Types whose qualified name holds every word (any order, any case): `Search("player input")`.
- `static Status { get; } -> string` — What kiln.types found, in words ("" when everything works).
- `static TypeOf(object? value) -> GameType?` — The reflected type of a value (EML's `types.of`): a `ReflectedValue` (a component or an event copy), a...

## GameValueCodec — Reads and writes one scalar value with the game's layout and Kiln's checks.
- `static Fits(long v, GameTypeKind kind, int size) -> bool` — Whether `v` fits a field of that kind and size.
- `static Format(object value, GameTypeKind kind, IReadOnlyList<(string Name, long Value)>? enumValues = null) -> string` — A value as text: numbers, bools, bitmasks in hex, enums as `Name (n)`.
- `static IsScalar(GameTypeKind k) -> bool` — True for kinds stored as plain numbers (bool, integers, floats, enums, bitmasks).
- `static Read(ReadOnlySpan<byte> data, GameTypeKind kind, int size) -> object` — The value at `data`: bool, long (integers, enums, bitmasks), ulong (u64) or double (floats).
- `static Read(ReadOnlySpan<byte> data, GameTypeKind kind, int size, IReadOnlyList<(string Name, long Value)>? enumValues) -> object` — Reads a scalar, preserving declared enum values when their stored bits represent a negative value.
- `static Write(Span<byte> data, GameTypeKind kind, int size, object? value, IReadOnlyList<(string Name, long Value)>? enumValues = null, string field = "value") -> void` — Checks `value` against the field and writes it.

## IEntityEvent `0.2.2` — An event about entities (a hit's target and attacker, a death's victim).
- `Involves(EntityId entity) -> bool` — Whether the event is about `entity`: any entity it names as taking part (for a hit: the target, the part hit, the...

## `IGameAttribute<TSelf, TValue>` `0.2.2` — A generated ECS component that is a game attribute (its base chain runs through `keen::ecs::AttributeComponent`: `Health`, `Stamina`, `Fuel`, ...).
- `ValuesOf(ref TSelf self) -> Span<TValue>` — The value slots of `self`, over its own memory.

## `IGameComponent<TSelf>` `0.2.2` — A generated struct that is an ECS component of the game (the dump's component list).
