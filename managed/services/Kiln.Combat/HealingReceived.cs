// SPDX-License-Identifier: MIT
// healing-received: a share added to the heals an entity receives (since 0.2.0-dev.32.37). The game has no such attribute
// (its HealingMod is the healer's: applyDamage reads it from the attacker's components), so Kiln applies it in the heal
// event path: while any share is registered, kiln.combat's own EntityHealEvent handler scales the amount.
namespace Kiln;

public static partial class Combat
{
    /// <summary>Changes the healing <paramref name="entity"/> receives by <paramref name="share"/>: 0.25 is a quarter more,
    /// -0.5 half, -1 none. Every share on the entity is added up (this mod's, other mods', the statuses it has with a
    /// <c>healing-received</c> modifier), and the heal is multiplied by 1 + their sum, never below 0
    /// (<see cref="HealingReceivedOf"/>). It applies to healing hits (spells), effects that add health (potions, food,
    /// skills) and <see cref="Heal"/>; natural regeneration has its own stat (<c>Stat.HealthRegen</c>, the game's
    /// HealthRechargeMod) and is left alone. Kiln scales <see cref="PendingHitEvent.Amount"/> in an
    /// <see cref="EntityHealEvent"/> handler of its own at <see cref="EventPriority.High"/>, so a mod's handler at
    /// <see cref="EventPriority.Normal"/> sees the scaled amount and can still change it. The share holds until it is
    /// disposed or its mod unloads. Tick thread, server. Since 0.2.0-dev.32.37.</summary>
    /// <remarks>While any share is registered Kiln subscribes to <see cref="EntityHealEvent"/>, which holds every entity hit
    /// for one step (about 41 ms on a dedicated server), as any heal or hurt handler does.</remarks>
    /// <example><code>
    /// using var blessed = Combat.AddHealingReceived(player.Entity, 0.5);   // heals on this player are 50% stronger
    /// </code></example>
    /// <exception cref="ArgumentException"><paramref name="entity"/> is none, or <paramref name="share"/> is not a finite
    /// number.</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread.</exception>
    [ServerOnly]
    [TickThreadOnly]
    public static IDisposable AddHealingReceived(EntityId entity, double share)
    {
        Game.AssertTickThread();
        if (entity.IsNone) throw new ArgumentException("no entity", nameof(entity));
        if (!double.IsFinite(share)) throw new ArgumentException($"{share} is not a number", nameof(share));
        return HealingReceivedRuntime.Add(entity, share, ModContext.CurrentMod);
    }

    /// <summary>The multiplier the heals <paramref name="entity"/> receives get now: 1 + the sum of its healing-received
    /// shares (<see cref="AddHealingReceived"/> and statuses with a <c>healing-received</c> modifier), never below 0. 1 when
    /// it has none. Tick thread, server. Since 0.2.0-dev.32.37.</summary>
    [ServerOnly]
    [TickThreadOnly]
    public static double HealingReceivedOf(EntityId entity) => HealingReceivedRuntime.Multiplier(entity);
}

/// <summary>The healing-received shares and the heal handler that applies them.</summary>
internal static class HealingReceivedRuntime
{
    private sealed class Share(EntityId entity, double value, ModContext? owner) : IDisposable
    {
        public readonly EntityId Entity = entity;
        public readonly double Value = value;
        public readonly ModContext? Owner = owner;
        public Action? OnRetire;
        public void Dispose() => Remove(this);
    }

    private sealed class Provider(Func<EntityId, double> sum) : IDisposable
    {
        public readonly Func<EntityId, double> Sum = sum;
        public void Dispose() => RemoveProvider(this);
    }

    private static readonly object Gate = new();
    private static readonly List<Share> Shares = new();
    private static readonly List<Provider> Providers = new();
    private static IDisposable? _sub;

    /// <summary>Tests: the subscription is made (false keeps the seams pure).</summary>
    internal static bool Subscribes = true;

    internal static IDisposable Add(EntityId entity, double value, ModContext? owner)
    {
        var s = new Share(entity, value, owner);
        if (owner is not null)
        {
            s.OnRetire = () => Remove(s);
            owner.Retiring += s.OnRetire;
        }
        lock (Gate) Shares.Add(s);
        Sync();
        return s;
    }

    /// <summary>A source of shares other services keep (Kiln.Abilities' "while it has this buff"): the sum it gives for an
    /// entity is added to the entity's own shares. Disposing it takes it away.</summary>
    internal static IDisposable AddProvider(Func<EntityId, double> sum)
    {
        var p = new Provider(sum);
        lock (Gate) Providers.Add(p);
        Sync();
        return p;
    }

    private static void Remove(Share s)
    {
        lock (Gate)
            if (!Shares.Remove(s)) return;
        if (s.Owner is { } owner && s.OnRetire is { } retire) owner.Retiring -= retire;
        Sync();
    }

    private static void RemoveProvider(Provider p)
    {
        lock (Gate)
            if (!Providers.Remove(p)) return;
        Sync();
    }

    internal static int Count
    {
        get { lock (Gate) return Shares.Count + Providers.Count; }
    }

    /// <summary>1 + every share of the entity, never below 0.</summary>
    internal static double Multiplier(EntityId entity)
    {
        if (entity.IsNone) return 1;
        Share[] shares;
        Provider[] providers;
        lock (Gate)
        {
            if (Shares.Count == 0 && Providers.Count == 0) return 1;
            shares = Shares.ToArray();
            providers = Providers.ToArray();
        }
        var sum = 0.0;
        foreach (var s in shares)
            if (s.Entity == entity) sum += s.Value;
        foreach (var p in providers)
        {
            try { sum += p.Sum(entity); }
            catch (Exception x) when (x is InvalidOperationException or KilnUnavailableException or ArgumentException) { }
        }
        return Math.Max(0, 1 + sum);
    }

    /// <summary>The amount a heal of <paramref name="amount"/> becomes under <paramref name="multiplier"/>: rounded half away
    /// from zero, never below 0.</summary>
    internal static int Scale(int amount, double multiplier) =>
        multiplier == 1 ? amount : (int)Math.Max(0, Math.Min(int.MaxValue, Math.Round(amount * multiplier, MidpointRounding.AwayFromZero)));

    /// <summary>Applies the entity's multiplier to a heal (not natural regeneration).</summary>
    internal static void Apply(EntityHealEvent e)
    {
        if (e.Canceled || e.Cause == HealCause.Regeneration) return;
        var m = Multiplier(e.Target);
        if (m != 1) e.Amount = Scale(e.Amount, m);
    }

    // Kiln's subscription, not the calling mod's: it would end with that mod.
    private static void Sync()
    {
        if (!Subscribes) return;
        bool want;
        lock (Gate) want = Shares.Count > 0 || Providers.Count > 0;
        if (want && _sub is null)
        {
            var was = ModContext.CurrentMod;
            ModContext.CurrentMod = null;
            try { _sub = Events.On<EntityHealEvent>(Apply, EventPriority.High); }
            finally { ModContext.CurrentMod = was; }
        }
        else if (!want && _sub is { } sub)
        {
            _sub = null;
            sub.Dispose();
        }
    }
}
