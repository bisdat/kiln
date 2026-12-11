// SPDX-License-Identifier: MIT
// Farm-animal produce (docs/re/taming.md 10): the game's own refill loop as mechanism. The server program
// interaction_loot_refill counts each producer's DynamicInteractionLootRefill.refillTimer down (nanoseconds, one step's
// time at a step, paused while the actor is Dead or Unhappy); when it reaches 0 it tops the entity's own inventory up by
// each template item's refillCount (never above its maxCount) and starts the next cycle from the template's
// InteractionLootRefill.waitTime, read again at every cycle. Kiln reads both, lets a mod set the time left (a raw store the
// program carries on), an animal's own cycle (kiln.creatures' private template copy) and a template's defaults
// (kiln.gamedata's layer), and turns a speed factor into one timer write per cycle (the remaining time divided by the
// factor when a cycle starts or the factor changes). Every value a mod sets is that mod's and goes when it unloads.
using System.Globalization;

namespace Kiln;

/// <summary>Which producers <see cref="AnimalProduce.All"/> lists and a world-wide <see cref="AnimalProduce.SetSpeed(double,
/// ProducerKinds)"/> reaches. Since 0.2.0-dev.32.37 (mod API 0.2.56).</summary>
[Flags]
public enum ProducerKinds
{
    /// <summary>None.</summary>
    None = 0,
    /// <summary>Tamed farm animals (the game's IsTame): the goats, yaks, turkeys and others players milk, shear or collect from.</summary>
    TameAnimals = 1,
    /// <summary>Wild animals of a producing kind: the game runs their refill too (they fill up a store nobody can reach
    /// until they are tamed).</summary>
    WildAnimals = 2,
    /// <summary>Everything else with the game's refill: player-planted fruit trees and bushes (dates, coconuts, bananas,
    /// coffee, hazelnuts), some test chests.</summary>
    Other = 4,
    /// <summary>Tame and wild animals.</summary>
    Animals = TameAnimals | WildAnimals,
    /// <summary>Every producer.</summary>
    All = TameAnimals | WildAnimals | Other,
}

/// <summary>One item a producer yields: <paramref name="PerCycle"/> of it at the end of each cycle, until it holds
/// <paramref name="Max"/>. Since 0.2.0-dev.32.37 (mod API 0.2.56).</summary>
/// <param name="Item">The item.</param>
/// <param name="PerCycle">How many the game adds at the end of a cycle (the template's refill count).</param>
/// <param name="Max">The most the producer holds of it: the game adds only up to this many (0: no limit).</param>
public sealed record ProduceItem(ItemId Item, int PerCycle, int Max)
{
    /// <summary>The item's name for players, never null or empty (the game's text, Kiln's catalog, or one made from its id).</summary>
    public string DisplayName => Item.IsNone ? DisplayNames.NoItem : ItemNames.Of(Item).Name;

    /// <summary>Where <see cref="DisplayName"/> comes from.</summary>
    public DisplayNameSource DisplayNameSource => Item.IsNone ? DisplayNameSource.Derived : ItemNames.Of(Item).Source;

    /// <summary>How many of it the producer holds now (all its inventory slots); null in a template's list and when its
    /// inventory cannot be read.</summary>
    public int? Stored { get; init; }
}

/// <summary>A template's produce: what every producer of it yields and its cycle, as the game reads them now (with every
/// mod's and pack's template edits). Since 0.2.0-dev.32.37 (mod API 0.2.56).</summary>
/// <param name="Template">The template.</param>
/// <param name="Cycle">The time between two refills.</param>
/// <param name="Items">The items, in the game's order (the index <see cref="AnimalProduce.SetTemplateItem"/> takes).</param>
public sealed record ProduceTemplate(Guid Template, TimeSpan Cycle, IReadOnlyList<ProduceItem> Items)
{
    /// <summary>The template's name for players, never null or empty.</summary>
    public string DisplayName { get; init; } = DisplayNames.Unnamed;

    /// <summary>Where <see cref="DisplayName"/> comes from.</summary>
    public DisplayNameSource DisplayNameSource { get; init; } = DisplayNameSource.Derived;
}

/// <summary>One producer as the game has it now (<see cref="AnimalProduce.Read"/>). Since 0.2.0-dev.32.37 (mod API 0.2.56).</summary>
/// <param name="Entity">The producer.</param>
/// <param name="Template">Its template (<see cref="Guid.Empty"/> when unknown).</param>
/// <param name="Cycle">The time between two refills this producer reads: its own cycle (<see cref="AnimalProduce.SetCycle"/>)
/// or its template's. A speed factor shortens it further (<see cref="Speed"/>).</param>
/// <param name="TimeLeft">Time to the next refill, as the game counts it now (after any speed factor). Zero or less: the
/// refill is due (the game tops up at its next step) or waits (an item that does not fit the inventory keeps the whole
/// refill back and the game tries again every step).</param>
/// <param name="Items">What it yields at the end of a cycle (its template's list), with how many it holds now.</param>
public sealed record ProduceState(EntityId Entity, Guid Template, TimeSpan Cycle, TimeSpan TimeLeft, IReadOnlyList<ProduceItem> Items)
{
    /// <summary>A tamed farm animal (the game's IsTame).</summary>
    public bool IsTame { get; init; }

    /// <summary>An animal, tame or wild (false for a fruit tree or a chest).</summary>
    public bool IsAnimal { get; init; }

    /// <summary>Which of <see cref="ProducerKinds"/> it is (exactly one flag).</summary>
    public ProducerKinds Kind => IsTame ? ProducerKinds.TameAnimals : IsAnimal ? ProducerKinds.WildAnimals : ProducerKinds.Other;

    /// <summary>True when <see cref="Cycle"/> is this producer's own (some mod set it), not its template's.</summary>
    public bool OwnCycle { get; init; }

    /// <summary>Its template's cycle; null when it cannot be read here (kiln.gamedata is off).</summary>
    public TimeSpan? TemplateCycle { get; init; }

    /// <summary>The speed factor on it now: the product of every mod's (1: the game's pace).</summary>
    public double Speed { get; init; } = 1;

    /// <summary>Where it is; null when unknown.</summary>
    public WorldPosition? Position { get; init; }

    /// <summary>Its name for players, never null or empty (its template's).</summary>
    public string DisplayName { get; init; } = DisplayNames.Unnamed;

    /// <summary>Where <see cref="DisplayName"/> comes from.</summary>
    public DisplayNameSource DisplayNameSource { get; init; } = DisplayNameSource.Derived;

    /// <summary>True when the refill is due or waiting for room (<see cref="TimeLeft"/> is zero or less).</summary>
    public bool Due => TimeLeft <= TimeSpan.Zero;
}

/// <summary>
/// Farm-animal produce: the game's own refill of milk, wool, eggs and the like into a tame animal's inventory (and of fruit
/// into a player-planted fruit tree), as mechanism. Read who produces what and when; set the time left, an animal's own
/// cycle or a template's defaults; and apply a speed factor ("farm animals produce 2 % faster per survivor"). The produce
/// lands in the producer's own inventory on the server, where players collect it with the game's own interaction; vanilla
/// clients see it as they see any inventory. Server only (the dedicated server, or the host of a local game).
/// Since 0.2.0-dev.32.37 (mod API 0.2.56). Guide: docs/kiln/services/taming.md "Farm-animal produce"; evidence:
/// docs/re/taming.md 10.
/// </summary>
/// <remarks>Everything a mod sets is its own: speed factors multiply across mods; a cycle or template edit is a layer
/// over the game's value; all of it goes when the mod unloads. Nothing is saved: set it again when the world loads.
/// Kiln sets no limits of its own.</remarks>
/// <example><code>
/// // 2 % faster per survivor in each base (Bases.Of is Kiln.Blocks'):
/// foreach (var a in AnimalProduce.All())
///     if (Bases.Of(a.Entity) is { } b) AnimalProduce.SetSpeed(a.Entity, 1 + 0.02 * SurvivorsIn(b.Id));
/// </code></example>
[ServerOnly]
public static class AnimalProduce
{
    /// <summary>The capability: <c>"taming.produce"</c>. On while a server world runs and this build's reflection has the
    /// refill's timer (kiln.world, kiln.types).</summary>
    public const string Capability = "taming.produce";

    /// <summary>True when produce can be read and driven here (<see cref="Capability"/> is on). Any thread.</summary>
    [AnyThread]
    public static bool Available => ProduceRuntime.Available();

    /// <summary>Every producer in the loaded world of <paramref name="kinds"/> (default: tame farm animals).</summary>
    /// <param name="kinds">Which producers.</param>
    /// <returns>Their states, in no particular order.</returns>
    /// <exception cref="KilnUnavailableException"><see cref="Capability"/> is off.</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread.</exception>
    [TickThreadOnly]
    [RequiresCapability(Capability)]
    public static IReadOnlyList<ProduceState> All(ProducerKinds kinds = ProducerKinds.TameAnimals)
    {
        Services.RequireTickThread("AnimalProduce.All");
        ProduceRuntime.Require("AnimalProduce.All");
        var templates = new Dictionary<Guid, ProduceTemplate?>();
        var list = new List<ProduceState>();
        foreach (var e in ProduceRuntime.World.Producers())
            if (ProduceRuntime.Read(e, templates) is { } s && (s.Kind & kinds) != 0)
                list.Add(s);
        return list;
    }

    /// <summary>One producer now; null when the entity has no refill (no producer, or gone).</summary>
    /// <exception cref="KilnUnavailableException"><see cref="Capability"/> is off.</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread.</exception>
    [TickThreadOnly]
    [RequiresCapability(Capability)]
    public static ProduceState? Read(EntityId entity)
    {
        Services.RequireTickThread("AnimalProduce.Read");
        ProduceRuntime.Require("AnimalProduce.Read");
        return ProduceRuntime.Read(entity, null);
    }

    /// <summary>Sets the time to the producer's next refill, as the game counts it (the speed factor on it now is not
    /// applied to it; a later change of the factor rescales it as any running cycle, and the factor applies whole again
    /// from the next cycle). <see cref="TimeSpan.Zero"/> or less: the refill happens at the game's next
    /// step. The value is the game's working state: written at once, carried on by the game, not saved by Kiln.</summary>
    /// <returns>False when the entity has no refill.</returns>
    /// <exception cref="KilnUnavailableException"><see cref="Capability"/> is off.</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread.</exception>
    [TickThreadOnly]
    [RequiresCapability(Capability)]
    public static bool SetTimeLeft(EntityId entity, TimeSpan left)
    {
        Services.RequireTickThread("AnimalProduce.SetTimeLeft");
        ProduceRuntime.Require("AnimalProduce.SetTimeLeft");
        return ProduceRuntime.SetTimeLeft(entity, left);
    }

    /// <summary>Gives the producer a cycle of its own (the calling mod's layer; other producers of its template keep the
    /// template's). It applies from the producer's next cycle: call <see cref="SetTimeLeft"/> as well to start one now. A
    /// template edit after it does not reach this producer while it has its own cycle.</summary>
    /// <param name="entity">The producer.</param>
    /// <param name="cycle">The time between two refills; more than zero (the game takes a zero cycle as "never").</param>
    /// <exception cref="ArgumentOutOfRangeException"><paramref name="cycle"/> is zero or less.</exception>
    /// <exception cref="ArgumentException">The entity has no refill, or kiln.creatures cannot give it its own copy.</exception>
    /// <exception cref="KilnUnavailableException"><see cref="Capability"/> or <c>kiln.creatures</c> is off.</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread, or not called from mod code.</exception>
    [TickThreadOnly]
    [RequiresCapability(Capability)]
    [RequiresCapability("kiln.creatures")]
    public static void SetCycle(EntityId entity, TimeSpan cycle)
    {
        Services.RequireTickThread("AnimalProduce.SetCycle");
        ProduceRuntime.Require("AnimalProduce.SetCycle");
        ProduceRuntime.CheckCycle(cycle, nameof(cycle));
        if (ProduceRuntime.World.Timer(entity) is null) throw new ArgumentException($"AnimalProduce.SetCycle: {entity} has no refill", nameof(entity));
        ProduceRuntime.World.SetEntityCycle(entity, cycle.TotalSeconds);
    }

    /// <summary>Takes the calling mod's own cycle of the producer off (it reads its template's again, or another mod's).</summary>
    /// <exception cref="KilnUnavailableException"><see cref="Capability"/> or <c>kiln.creatures</c> is off.</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread, or not called from mod code.</exception>
    [TickThreadOnly]
    [RequiresCapability(Capability)]
    [RequiresCapability("kiln.creatures")]
    public static void ResetCycle(EntityId entity)
    {
        Services.RequireTickThread("AnimalProduce.ResetCycle");
        ProduceRuntime.Require("AnimalProduce.ResetCycle");
        ProduceRuntime.World.ResetEntityCycle(entity);
    }

    /// <summary>The calling mod's speed factor for every producer of <paramref name="kinds"/> (default: tame farm animals):
    /// 2 is twice as fast (half the cycle), 0.5 half as fast. Factors of several mods multiply. A cycle that already runs
    /// is rescaled at once; the factor stays on new and later-tamed producers of those kinds.</summary>
    /// <param name="factor">More than zero; 1 takes the mod's world-wide factor for those kinds off.</param>
    /// <param name="kinds">Which producers.</param>
    /// <exception cref="ArgumentOutOfRangeException"><paramref name="factor"/> is not a finite number above zero.</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread.</exception>
    [TickThreadOnly]
    [RequiresCapability(Capability)]
    public static void SetSpeed(double factor, ProducerKinds kinds = ProducerKinds.TameAnimals)
    {
        Services.RequireTickThread("AnimalProduce.SetSpeed");
        ProduceRuntime.CheckFactor(factor, nameof(factor));
        ProduceRuntime.SetKinds(ModContext.CurrentMod, kinds, factor == 1 ? null : factor);
    }

    /// <summary>The calling mod's speed factor for one producer; it replaces the mod's world-wide factor for it (other
    /// mods' factors still multiply). Ends when the producer is gone, or with <see cref="ClearSpeed(EntityId)"/>.</summary>
    /// <param name="entity">The producer.</param>
    /// <param name="factor">More than zero.</param>
    /// <exception cref="ArgumentOutOfRangeException"><paramref name="factor"/> is not a finite number above zero.</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread.</exception>
    [TickThreadOnly]
    [RequiresCapability(Capability)]
    public static void SetSpeed(EntityId entity, double factor)
    {
        Services.RequireTickThread("AnimalProduce.SetSpeed");
        ProduceRuntime.CheckFactor(factor, nameof(factor));
        ProduceRuntime.SetEntity(ModContext.CurrentMod, entity, factor);
    }

    /// <summary>Takes the calling mod's factor for one producer off (its world-wide factor applies again).</summary>
    [TickThreadOnly]
    [RequiresCapability(Capability)]
    public static void ClearSpeed(EntityId entity)
    {
        Services.RequireTickThread("AnimalProduce.ClearSpeed");
        ProduceRuntime.SetEntity(ModContext.CurrentMod, entity, null);
    }

    /// <summary>Takes every speed factor of the calling mod off.</summary>
    [TickThreadOnly]
    [RequiresCapability(Capability)]
    public static void ClearSpeed()
    {
        Services.RequireTickThread("AnimalProduce.ClearSpeed");
        ProduceRuntime.ClearMod(ModContext.CurrentMod);
    }

    /// <summary>The speed factor on a producer now: the product of every mod's (1 when none).</summary>
    [TickThreadOnly]
    public static double Speed(EntityId entity)
    {
        Services.RequireTickThread("AnimalProduce.Speed");
        return ProduceRuntime.Factor(entity, ProduceRuntime.KindOf(entity));
    }

    /// <summary>A template's produce (its cycle and items, as the game reads them now); null when the template has none.</summary>
    /// <exception cref="KilnUnavailableException"><c>kiln.gamedata</c> is off.</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread.</exception>
    [TickThreadOnly]
    [RequiresCapability("kiln.gamedata")]
    public static ProduceTemplate? Template(Guid template)
    {
        Services.RequireTickThread("AnimalProduce.Template");
        return ProduceRuntime.World.Template(template);
    }

    /// <summary>Sets the cycle of every producer of a template that has no cycle of its own, from each one's next cycle
    /// (the game reads it again at every cycle). The calling mod's layer over the template; it goes when the mod unloads.</summary>
    /// <param name="template">The template (<see cref="ProduceState.Template"/>).</param>
    /// <param name="cycle">More than zero.</param>
    /// <exception cref="ArgumentOutOfRangeException"><paramref name="cycle"/> is zero or less.</exception>
    /// <exception cref="ArgumentException">The template has no produce, or the game refused the value.</exception>
    /// <exception cref="KilnUnavailableException"><c>kiln.gamedata</c> is off.</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread, or not called from mod code.</exception>
    [TickThreadOnly]
    [RequiresCapability("kiln.gamedata")]
    public static void SetTemplateCycle(Guid template, TimeSpan cycle)
    {
        Services.RequireTickThread("AnimalProduce.SetTemplateCycle");
        ProduceRuntime.CheckCycle(cycle, nameof(cycle));
        ProduceRuntime.World.SetTemplate(template, ProduceRuntime.CyclePath, cycle.TotalSeconds.ToString("R", CultureInfo.InvariantCulture));
    }

    /// <summary>Changes one item of a template's produce (the calling mod's layer): what it is, how many a cycle adds,
    /// the most a producer holds. Null leaves that part as it is. Producers of the template see it at their next refill.</summary>
    /// <param name="template">The template.</param>
    /// <param name="index">The item's place in <see cref="ProduceTemplate.Items"/>.</param>
    /// <param name="item">Another item; null keeps the item.</param>
    /// <param name="perCycle">How many a cycle adds (0 or more); null keeps it.</param>
    /// <param name="max">The most a producer holds (0: no limit); null keeps it.</param>
    /// <exception cref="ArgumentOutOfRangeException">A count is negative, or <paramref name="index"/> is not an item of the template.</exception>
    /// <exception cref="ArgumentException">The game refused a value (an item it has no data of).</exception>
    /// <exception cref="KilnUnavailableException"><c>kiln.gamedata</c> is off.</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread, or not called from mod code.</exception>
    [TickThreadOnly]
    [RequiresCapability("kiln.gamedata")]
    public static void SetTemplateItem(Guid template, int index, ItemId? item = null, int? perCycle = null, int? max = null)
    {
        Services.RequireTickThread("AnimalProduce.SetTemplateItem");
        if (perCycle is < 0) throw new ArgumentOutOfRangeException(nameof(perCycle), perCycle, "AnimalProduce.SetTemplateItem: a count is 0 or more");
        if (max is < 0) throw new ArgumentOutOfRangeException(nameof(max), max, "AnimalProduce.SetTemplateItem: a count is 0 or more");
        var t = ProduceRuntime.World.Template(template) ?? throw new ArgumentException($"AnimalProduce.SetTemplateItem: template {template} has no produce", nameof(template));
        if (index < 0 || index >= t.Items.Count)
            throw new ArgumentOutOfRangeException(nameof(index), index, $"AnimalProduce.SetTemplateItem: {t.DisplayName} has {t.Items.Count} item(s)");
        var at = $"{ProduceRuntime.ItemsPath}[{index}]";
        if (item is { } it)
        {
            if (it.IsNone) throw new ArgumentException("AnimalProduce.SetTemplateItem: no item given", nameof(item));
            ProduceRuntime.World.SetTemplateItem(template, at + ".lootableItemRef", it);
        }
        if (perCycle is { } p) ProduceRuntime.World.SetTemplate(template, at + ".refillCount", p.ToString(CultureInfo.InvariantCulture));
        if (max is { } m) ProduceRuntime.World.SetTemplate(template, at + ".maxCount", m.ToString(CultureInfo.InvariantCulture));
    }

    /// <summary>Takes the calling mod's edits of a template's produce off (cycle and items).</summary>
    /// <returns>False when the mod had none.</returns>
    [TickThreadOnly]
    [RequiresCapability("kiln.gamedata")]
    public static bool ResetTemplate(Guid template)
    {
        Services.RequireTickThread("AnimalProduce.ResetTemplate");
        return ProduceRuntime.World.ResetTemplate(template);
    }
}

/// <summary>What AnimalProduce reads and writes in the game (tests replace it).</summary>
internal interface IProduceWorld
{
    /// <summary>Every entity with the refill's per-entity timer.</summary>
    IReadOnlyList<EntityId> Producers();
    /// <summary>The refill timer in nanoseconds; null when the entity has none (or its size is another build's).</summary>
    long? Timer(EntityId e);
    bool SetTimer(EntityId e, long ns);
    bool Has(EntityId e, string component);
    Guid? TemplateOf(EntityId e);
    /// <summary>The cycle the entity reads (seconds) and whether it is its own copy; null when unknown.</summary>
    (double Seconds, bool Own)? EntityCycle(EntityId e);
    void SetEntityCycle(EntityId e, double seconds);
    void ResetEntityCycle(EntityId e);
    ProduceTemplate? Template(Guid template);
    void SetTemplate(Guid template, string path, string value);
    void SetTemplateItem(Guid template, string path, ItemId item);
    bool ResetTemplate(Guid template);
    WorldPosition? Position(EntityId e);
    (string Name, DisplayNameSource Source) NameOf(EntityId e);
    /// <summary>How many of each item the entity's inventory holds; null when it cannot be read.</summary>
    IReadOnlyDictionary<ItemId, int>? Stored(EntityId e);
}

internal sealed class GameProduceWorld : IProduceWorld
{
    public IReadOnlyList<EntityId> Producers() => Kiln.World.Find(ProduceRuntime.DynamicComponent);

    public long? Timer(EntityId e)
    {
        var l = ProduceRuntime.TimerLayout();
        if (l.Why is not null || e.IsNone || Kiln.World.ComponentSize(e, ProduceRuntime.DynamicComponent) != l.Size) return null;
        if (l.Offsets[0] == 0) return Kiln.World.TryRead<long>(e, ProduceRuntime.DynamicComponent, out var v) ? v : null;
        return Kiln.World.ReadBytes(e, ProduceRuntime.DynamicComponent) is { } b && b.Length >= l.Offsets[0] + 8
            ? System.Buffers.Binary.BinaryPrimitives.ReadInt64LittleEndian(b.AsSpan(l.Offsets[0])) : null;
    }

    public bool SetTimer(EntityId e, long ns)
    {
        var l = ProduceRuntime.TimerLayout();
        return l.Why is null && Kiln.World.ComponentSize(e, ProduceRuntime.DynamicComponent) == l.Size &&
               Kiln.World.WriteRaw(e, ProduceRuntime.DynamicComponent, l.Offsets[0], ns);
    }

    public bool Has(EntityId e, string component) => Kiln.World.Has(e, component);
    public Guid? TemplateOf(EntityId e) => Spawn.Inspect(e)?.Template;

    public (double Seconds, bool Own)? EntityCycle(EntityId e)
    {
        try
        {
            if (!Creatures.Available) return null;
            var text = Creatures.Of(e).Ai.Get(ProduceRuntime.CyclePath, out var own);
            return double.TryParse(text.TrimEnd('s', 'S'), NumberStyles.Float, CultureInfo.InvariantCulture, out var s) ? (s, own) : null;
        }
        catch (Exception x) when (x is ArgumentException or NotSupportedException or InvalidOperationException or KilnUnavailableException) { return null; }
    }

    public void SetEntityCycle(EntityId e, double seconds)
    {
        if (!Creatures.Available) throw new KilnUnavailableException("kiln.creatures", "AnimalProduce.SetCycle: kiln.creatures is not loaded");
        Creatures.Of(e).Ai.Set(ProduceRuntime.CyclePath, seconds.ToString("R", CultureInfo.InvariantCulture));
    }

    public void ResetEntityCycle(EntityId e)
    {
        if (!Creatures.Available) throw new KilnUnavailableException("kiln.creatures", "AnimalProduce.ResetCycle: kiln.creatures is not loaded");
        Creatures.Of(e).Ai.Reset(ProduceRuntime.CyclePath);
    }

    private static GameDataEntry? Entry(Guid template, string api)
    {
        if (!Content.GameDataAvailable) throw new KilnUnavailableException("kiln.gamedata", $"{api}: kiln.gamedata is not loaded");
        return Content.Templates.Get(template);
    }

    public ProduceTemplate? Template(Guid template)
    {
        var entry = Entry(template, "AnimalProduce.Template");
        if (entry is null) return null;
        double cycle;
        try { cycle = entry.Get(ProduceRuntime.CyclePath).AsDouble; }
        catch (Exception x) when (x is KeyNotFoundException or ArgumentException or InvalidOperationException) { return null; }
        var items = new List<ProduceItem>();
        for (var i = 0; i < ProduceRuntime.MaxItems; i++)
        {
            var at = $"{ProduceRuntime.ItemsPath}[{i}]";
            try
            {
                var item = entry.Get(at + ".lootableItemRef").Guid;
                var count = entry.Get(at + ".refillCount").Integer;
                var max = entry.Get(at + ".maxCount").Integer;
                items.Add(new ProduceItem(ItemId.FromGuidBytes(item.ToByteArray()), (int)Math.Clamp(count, 0, int.MaxValue), (int)Math.Clamp(max, 0, int.MaxValue)));
            }
            catch (Exception x) when (x is KeyNotFoundException or ArgumentException or InvalidOperationException) { break; }
        }
        var info = Spawn.Template(template);
        return new ProduceTemplate(template, ProduceRuntime.Seconds(cycle), items)
        {
            DisplayName = info?.DisplayName ?? DisplayNames.Derived(entry.Name, template.ToString("D")),
            DisplayNameSource = info?.DisplayNameSource ?? DisplayNameSource.Derived,
        };
    }

    public void SetTemplate(Guid template, string path, string value)
    {
        var entry = Entry(template, "AnimalProduce") ?? throw new ArgumentException($"AnimalProduce.SetTemplateCycle or SetTemplateItem: no template {template}", nameof(template));
        entry.SetJson(path, value);
    }

    public void SetTemplateItem(Guid template, string path, ItemId item)
    {
        var entry = Entry(template, "AnimalProduce.SetTemplateItem") ?? throw new ArgumentException($"AnimalProduce.SetTemplateCycle or SetTemplateItem: no template {template}", nameof(template));
        var guid = GameNames.AnyItemGuid(item) ?? throw new ArgumentException($"AnimalProduce.SetTemplateItem: no item {item} in this game", nameof(item));
        entry.Set(path, guid);
    }

    public bool ResetTemplate(Guid template)
    {
        var entry = Entry(template, "AnimalProduce.ResetTemplate");
        return entry is not null && entry.Reset(ProduceRuntime.Component);
    }

    public WorldPosition? Position(EntityId e) => Kiln.World.Position(e);

    public (string Name, DisplayNameSource Source) NameOf(EntityId e)
    {
        try { return Spawn.Inspect(e) is { } info ? (info.DisplayName, info.DisplayNameSource) : (DisplayNames.Derived(null, $"entity_{e.Value:x8}"), DisplayNameSource.Derived); }
        catch (Exception x) when (x is KilnUnavailableException or InvalidOperationException or NotSupportedException) { return (DisplayNames.Derived(null, $"entity_{e.Value:x8}"), DisplayNameSource.Derived); }
    }

    public IReadOnlyDictionary<ItemId, int>? Stored(EntityId e)
    {
        try
        {
            if (Items.Read(e) is not { } bag) return null;
            var counts = new Dictionary<ItemId, int>();
            foreach (var s in bag.Slots)
                if (!s.Item.IsNone) counts[s.Item] = counts.GetValueOrDefault(s.Item) + s.Count;
            return counts;
        }
        catch (Exception x) when (x is KilnUnavailableException or InvalidOperationException or NotSupportedException) { return null; }
    }
}

/// <summary>The reads, the mods' speed factors and the watch behind AnimalProduce.</summary>
internal static class ProduceRuntime
{
    internal const string Component = "InteractionLootRefill";
    internal const string DynamicComponent = "DynamicInteractionLootRefill";
    internal const string CyclePath = "InteractionLootRefill.waitTime";
    internal const string ItemsPath = "InteractionLootRefill.items";
    internal const int MaxItems = 64;

    // the per-entity timer (docs/re/taming.md 10): its offset and the component's size from this build's reflection
    private static readonly ReflectedShape TimerShape = new("keen::ecs::DynamicInteractionLootRefill", ("refillTimer.value", sizeof(long)));
    internal static Func<ReflectedShape.Layout> TimerLayout = TimerShape.Get;

    internal static IProduceWorld World = new GameProduceWorld();
    internal static Func<bool> Available = () => Capabilities.Is(AnimalProduce.Capability);

    internal static void Require(string api)
    {
        if (!Available()) throw new KilnUnavailableException(AnimalProduce.Capability, $"{api}: {Capabilities.Why(AnimalProduce.Capability)}");
        if (TimerLayout().Why is { } why) throw new KilnUnavailableException(AnimalProduce.Capability, $"{api}: {why}");
    }

    internal static TimeSpan Seconds(double s) =>
        double.IsFinite(s) ? TimeSpan.FromTicks((long)Math.Clamp(s * TimeSpan.TicksPerSecond, long.MinValue / 2, long.MaxValue / 2)) : TimeSpan.MaxValue;

    internal static TimeSpan Nanoseconds(long ns) => TimeSpan.FromTicks(ns / 100);

    internal static void CheckCycle(TimeSpan cycle, string name)
    {
        if (cycle <= TimeSpan.Zero)
            throw new ArgumentOutOfRangeException(name, cycle, "AnimalProduce.SetCycle and SetTemplateCycle take a cycle of more than zero (the game takes a zero cycle as never refilling)");
    }

    internal static void CheckFactor(double factor, string name)
    {
        if (!double.IsFinite(factor) || factor <= 0)
            throw new ArgumentOutOfRangeException(name, factor, "AnimalProduce.SetSpeed takes a finite factor above zero (1 is the game's pace)");
    }

    internal static ProducerKinds KindOf(EntityId e) =>
        World.Has(e, "IsTame") ? ProducerKinds.TameAnimals : World.Has(e, "DynamicWildlife") ? ProducerKinds.WildAnimals : ProducerKinds.Other;

    internal static ProduceState? Read(EntityId e, Dictionary<Guid, ProduceTemplate?>? templates)
    {
        if (World.Timer(e) is not { } ns) return null;
        var kind = KindOf(e);
        var template = World.TemplateOf(e) ?? Guid.Empty;
        ProduceTemplate? tpl = null;
        if (template != Guid.Empty)
        {
            if (templates is null || !templates.TryGetValue(template, out tpl))
            {
                try { tpl = World.Template(template); }
                catch (KilnUnavailableException) { tpl = null; }
                if (templates is not null) templates[template] = tpl;
            }
        }
        var own = World.EntityCycle(e);
        var cycle = own is { } c ? Seconds(c.Seconds) : tpl?.Cycle ?? TimeSpan.Zero;
        var stored = World.Stored(e);
        var items = (tpl?.Items ?? []).Select(i => i with { Stored = stored is null ? null : stored.GetValueOrDefault(i.Item) }).ToArray();
        var (name, source) = World.NameOf(e);
        return new ProduceState(e, template, cycle, Nanoseconds(ns), items)
        {
            IsTame = kind == ProducerKinds.TameAnimals,
            IsAnimal = kind != ProducerKinds.Other,
            OwnCycle = own is { Own: true },
            TemplateCycle = tpl?.Cycle,
            Speed = Factor(e, kind),
            Position = World.Position(e),
            DisplayName = name,
            DisplayNameSource = source,
        };
    }

    // ---- the mods' speed factors (tick thread) ----

    private sealed class ModFactors
    {
        public readonly Dictionary<ProducerKinds, double> Kinds = new();
        public readonly Dictionary<EntityId, double> Entities = new();
        public bool Empty => Kinds.Count == 0 && Entities.Count == 0;
    }

    private static readonly object Gate = new();    // a mod's unload may retire its factors off the tick thread
    private static readonly object NoMod = new();   // factors set outside any mod's code
    private static readonly Dictionary<object, ModFactors> ByMod = new(ReferenceEqualityComparer.Instance);
    private static readonly HashSet<ModContext> Watched = new(ReferenceEqualityComparer.Instance);
    private static readonly ProducerKinds[] Single = [ProducerKinds.TameAnimals, ProducerKinds.WildAnimals, ProducerKinds.Other];

    // per producer: the factor its running cycle's remaining time was divided by, and the timer Kiln last saw or wrote
    internal sealed class Scaled
    {
        public double Factor = 1;
        public long Last;
    }

    internal static readonly Dictionary<EntityId, Scaled> Applied = new();
    private static readonly Dictionary<EntityId, ProducerKinds> Kinds = new();
    private static IReadOnlyList<EntityId> _all = [];
    private static ulong _listed;
    private static bool _anyKinds;

    private static ModFactors Of(ModContext? mod)
    {
        if (mod is not null && Watched.Add(mod)) mod.Retiring += () => ClearMod(mod);
        var key = (object?)mod ?? NoMod;
        if (!ByMod.TryGetValue(key, out var f)) ByMod[key] = f = new ModFactors();
        return f;
    }

    private static void Prune(ModContext? mod)
    {
        var key = (object?)mod ?? NoMod;
        if (ByMod.TryGetValue(key, out var f) && f.Empty) ByMod.Remove(key);
        _anyKinds = ByMod.Values.Any(m => m.Kinds.Count > 0);
        _listed = 0;   // list the producers again at the next look
    }

    internal static void SetKinds(ModContext? mod, ProducerKinds kinds, double? factor)
    {
        lock (Gate) SetKindsLocked(mod, kinds, factor);
    }

    private static void SetKindsLocked(ModContext? mod, ProducerKinds kinds, double? factor)
    {
        var f = Of(mod);
        foreach (var k in Single)
            if ((kinds & k) != 0)
            {
                if (factor is { } x) f.Kinds[k] = x;
                else f.Kinds.Remove(k);
            }
        Prune(mod);
    }

    internal static void SetEntity(ModContext? mod, EntityId e, double? factor)
    {
        lock (Gate)
        {
            var f = Of(mod);
            if (factor is { } x) f.Entities[e] = x;
            else f.Entities.Remove(e);
            Prune(mod);
        }
    }

    internal static void ClearMod(ModContext? mod)
    {
        lock (Gate)
        {
            var key = (object?)mod ?? NoMod;
            if (mod is not null) Watched.Remove(mod);
            ByMod.Remove(key);
            _anyKinds = ByMod.Values.Any(m => m.Kinds.Count > 0);
        }
    }

    /// <summary>The product of every mod's factor for a producer: its own for the entity, else its world-wide one for
    /// the entity's kind, else 1.</summary>
    internal static double Factor(EntityId e, ProducerKinds kind)
    {
        lock (Gate)
        {
            var f = 1.0;
            foreach (var m in ByMod.Values)
                f *= m.Entities.TryGetValue(e, out var own) ? own : m.Kinds.TryGetValue(kind, out var k) ? k : 1.0;
            return f;
        }
    }

    internal static bool SetTimeLeft(EntityId e, TimeSpan left)
    {
        if (World.Timer(e) is null) return false;
        // a positive time: never 0, which the game takes as "no timer yet" and fills with a whole cycle
        var ns = left <= TimeSpan.Zero ? -1 : left >= TimeSpan.FromTicks(long.MaxValue / 200) ? long.MaxValue / 2 : Math.Max(1, left.Ticks * 100);
        if (!World.SetTimer(e, ns)) return false;
        // the time is the mod's as given: the speed factor applies again from the next cycle
        var f = Factor(e, KindOf(e));
        lock (Gate) Applied[e] = new Scaled { Factor = f, Last = ns };
        return true;
    }

    /// <summary>One look (the service tick calls it every step; it works every 5th).</summary>
    internal static void Tick(ulong step)
    {
        if (step % 5 != 0) return;
        lock (Gate) TickLocked(step);
    }

    private static void TickLocked(ulong step)
    {
        if ((ByMod.Count == 0 && Applied.Count == 0) || !Available() || TimerLayout().Why is not null) return;
        if (_anyKinds && (_listed == 0 || step >= _listed + 50))
        {
            _all = World.Producers();
            _listed = step;
            Kinds.Clear();
        }
        var seen = new HashSet<EntityId>();
        if (_anyKinds) foreach (var e in _all) Look(e, seen);
        foreach (var m in ByMod.Values.ToArray())
            foreach (var e in m.Entities.Keys.ToArray()) Look(e, seen);
        foreach (var e in Applied.Keys.ToArray()) Look(e, seen);
    }

    private static void Look(EntityId e, HashSet<EntityId> seen)
    {
        if (!seen.Add(e)) return;
        if (World.Timer(e) is not { } t)
        {
            // gone (or no producer): its factors and state go with it (a later entity may get the same id)
            Applied.Remove(e);
            Kinds.Remove(e);
            foreach (var m in ByMod.Values) m.Entities.Remove(e);
            return;
        }
        if (!Kinds.TryGetValue(e, out var kind)) Kinds[e] = kind = KindOf(e);
        var f = Factor(e, kind);
        if (!Applied.TryGetValue(e, out var s)) s = new Scaled { Factor = 1, Last = t };
        else if (t > s.Last) s.Factor = 1;   // the game started a new cycle: its whole wait, unscaled
        if (t > 0 && s.Factor != f)
        {
            var r = t * (s.Factor / f);
            t = r >= long.MaxValue / 2 ? long.MaxValue / 2 : Math.Max(1, (long)r);
            if (World.SetTimer(e, t)) s.Factor = f;
        }
        s.Last = t;
        if (s.Factor == 1 && f == 1) Applied.Remove(e);
        else Applied[e] = s;
    }

    internal static void Reset()
    {
        lock (Gate) ResetLocked();
    }

    private static void ResetLocked()
    {
        ByMod.Clear();
        Watched.Clear();
        Applied.Clear();
        Kinds.Clear();
        _all = [];
        _listed = 0;
        _anyKinds = false;
        TimerLayout = TimerShape.Get;
        World = new GameProduceWorld();
        Available = () => Capabilities.Is(AnimalProduce.Capability);
    }
}
