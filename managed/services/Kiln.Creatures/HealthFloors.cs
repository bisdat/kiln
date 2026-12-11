// SPDX-License-Identifier: MIT
// /creature set <e> min-health <n> [refill] and /creature dummy (since 0.2.0-dev.32.37): a creature that takes damage (the
// hits land, with their numbers) but never goes below n health. Server side: an EntityHurtEvent handler filtered to the
// floored entities (kiln.combat holds only their hits) lowers a hit that would take it below the floor. With refill (the
// dummy), its health goes back to its maximum at the next step once a hit leaves it at half or less, so later hits keep
// showing their whole numbers. Session only, as the command's other changes; /creature reset ends it.
using System.Globalization;

namespace Kiln;

internal static class HealthFloors
{
    private sealed record Floor(int Min, bool Refill, EventSubscription Hurt);

    private static readonly object Gate = new();
    private static readonly Dictionary<uint, Floor> Floors = new();
    private static readonly HashSet<uint> Refills = new();
    private static IDisposable? _tick;
    private static int _tickGeneration = -1;
    private static ulong _steps;

    /// <summary>The hit's amount that leaves at least <paramref name="min"/> health: unchanged when it does already, else
    /// what is above the floor (0 at or under it). An unknown health (-1) changes nothing.</summary>
    internal static int Clamp(int healthBefore, int amount, int min)
    {
        if (healthBefore < 0 || healthBefore - amount >= min) return amount;
        return Math.Max(0, healthBefore - min);
    }

    /// <summary>A refilling floor puts the health back once a hit leaves it at half its maximum or less (or at the floor).</summary>
    internal static bool NeedsRefill(int healthAfter, int max, int min) => healthAfter <= min || (max > 0 && healthAfter * 2 <= max);

    /// <summary><c>max-health</c>'s value: a number, or <c>xN</c> (N times the creature's own maximum).</summary>
    internal static int MaxHealthTarget(string value, int natural)
    {
        value = value.Trim();
        if (value.StartsWith('x') || value.StartsWith('X'))
        {
            var f = double.Parse(value[1..], CultureInfo.InvariantCulture);
            if (!(f > 0) || natural <= 0) throw new FormatException($"max-health {value}: a factor above 0 of a known maximum ({natural})");
            return (int)Math.Clamp(Math.Round(natural * f, MidpointRounding.AwayFromZero), 1, 1_000_000_000);
        }
        var n = int.Parse(value, CultureInfo.InvariantCulture);
        if (n is < 1 or > 1_000_000_000) throw new FormatException($"max-health {n}: 1 to 1,000,000,000");
        return n;
    }

    internal static (int Min, bool Refill)? Of(EntityId e)
    {
        lock (Gate) return Floors.TryGetValue(e.Value, out var f) ? (f.Min, f.Refill) : null;
    }

    internal static void Set(EntityId e, int min, bool refill)
    {
        if (e.IsNone) throw new ArgumentException("no entity");
        Clear(e);
        var sub = Events.On<EntityHurtEvent>(OnHurt, EventFilter.ForEntity(e), EventPriority.Lowest);
        lock (Gate) Floors[e.Value] = new Floor(min, refill, sub);
        EnsureTick();
    }

    internal static bool Clear(EntityId e)
    {
        Floor? f;
        lock (Gate)
        {
            if (!Floors.Remove(e.Value, out f)) return false;
            Refills.Remove(e.Value);
        }
        f.Hurt.Dispose();
        return true;
    }

    /// <summary>/creature reset: the floor, Kiln's max-health raise and god mode the command set. A note for the reply.</summary>
    internal static string Reset(EntityId e)
    {
        var notes = new List<string>();
        if (Clear(e)) notes.Add("min-health off");
        try
        {
            if (Combat.GetMaxHealth(e) is { Ok: true, Bonus: > 0 }) { Combat.ReleaseMaxHealth(e); notes.Add("max-health released"); }
        }
        catch (KilnUnavailableException) { }
        try
        {
            if (Combat.GetHealth(e) is { Invulnerable: true }) { Combat.SetInvulnerable(e, false); notes.Add("invulnerable off"); }
        }
        catch (Exception ex) when (ex is KilnUnavailableException or InvalidOperationException) { }
        return notes.Count > 0 ? $"; {string.Join(", ", notes)}" : "";
    }

    private static void OnHurt(EntityHurtEvent h)
    {
        Floor? f;
        lock (Gate) if (!Floors.TryGetValue(h.Target.Value, out f)) return;
        var amount = Clamp(h.HealthBefore, h.Amount, f.Min);
        if (amount != h.Amount) h.Amount = amount;
        if (f.Refill && h.HealthBefore >= 0 && NeedsRefill(h.HealthBefore - amount, h.HealthMax, f.Min))
            lock (Gate) Refills.Add(h.Target.Value);
    }

    private static void EnsureTick()
    {
        lock (Gate)
        {
            if (_tick is not null && _tickGeneration == ServiceTick.Generation) return;
            _tickGeneration = ServiceTick.Generation;
            _tick = ServiceTick.Add("kiln creature health floors", static (in TickInfo _) => Pump());
        }
    }

    private static void Pump()
    {
        uint[] refill;
        uint[] all = [];
        lock (Gate)
        {
            if (Floors.Count == 0) return;
            refill = [.. Refills];
            Refills.Clear();
            if (++_steps % 150 == 0) all = [.. Floors.Keys];
        }
        foreach (var id in refill)
        {
            var e = new EntityId(id);
            try
            {
                if (Combat.GetHealth(e) is { Dead: false, Max: > 0 } h) Combat.SetHealth(e, h.Max);
            }
            catch (Exception ex) when (ex is KilnUnavailableException or InvalidOperationException) { }
        }
        // a creature gone from the world (despawned, unloaded, died another way) lets go of its handler
        foreach (var id in all)
        {
            bool gone;
            try { gone = !World.Exists(new EntityId(id)); }
            catch (KilnUnavailableException) { gone = false; }
            if (gone) Clear(new EntityId(id));
        }
    }
}

/// <summary>What /creature despawn dead and spawned pick (since 0.2.0-dev.32.37): never a player.</summary>
internal static class Despawn
{
    /// <summary>The corpses among creatures found near: dead, or at 0 health.</summary>
    internal static List<EntityId> Dead(IEnumerable<(EntityId Entity, Health? Health)> near) =>
        near.Where(x => !x.Entity.IsPlayer && x.Health is { } h && (h.Dead || (h.Max > 0 && h.Current <= 0)))
            .Select(x => x.Entity).Distinct().ToList();

    /// <summary>The live entities Kiln.Spawn tracks (what commands and mods spawned) within the radius.</summary>
    internal static List<EntityId> Spawned(IEnumerable<(EntityId Entity, bool IsLive, WorldPosition Position)> tracked, WorldPosition at, double radius) =>
        tracked.Where(t => t.IsLive && !t.Entity.IsNone && !t.Entity.IsPlayer && t.Position.DistanceTo(at) <= radius)
            .Select(t => t.Entity).Distinct().ToList();
}
