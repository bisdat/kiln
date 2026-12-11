// SPDX-License-Identifier: MIT
// What a status does that its buff program can't (K5, K6; since 0.2.0-dev.32.37), on the server world (dedicated server and host):
//  - an absorb shield (StatusBlock.Absorbs): a pool per holder and status that each hit's damage comes out of first, in Kiln.Combat's EntityHurtEvent (the hit's
//    damage after armour and resistances, before it applies). What it absorbed from a hit runs OnAbsorb on whoever dealt it.
//  - a stun (StatusBlock.Controls = Stun) on a creature: the game's long stun as it starts, then a Kiln.CreatureControl hold (AI off, the body stands) until it ends.
// Who has which: the status's program signals its holder when it starts and when it ends (kiln.Signal, one tag for the status and one for its end), so creatures and
// NPCs count as players do, with no watch and no poll. A refresh of a running status (Refreshes, the game's ResetTime) is no new start: its pool is what is left.
// Nothing subscribes until a block needs it.
namespace Kiln;

internal static class StatusControls
{
    /// <summary>What one status asks of the runtime.</summary>
    /// <param name="Mod">The mod.</param>
    /// <param name="Status">The status block's name.</param>
    /// <param name="Absorb">The pool, or null for no shield.</param>
    /// <param name="Types">The damage it absorbs; null: every type.</param>
    /// <param name="OnAbsorb">The program that runs OnAbsorb on whoever dealt the hit (its target variable is the configs' <see cref="EffectEmitter.CfgTarget"/>).</param>
    /// <param name="Stun">A creature that has it is held still.</param>
    internal sealed record Spec(string Mod, string Status, int? Absorb, DamageType[]? Types, Guid? OnAbsorb, bool Stun);

    /// <summary>One holder of one status, while it lasts.</summary>
    internal sealed class Held
    {
        public int Pool;
        public ControlLeaseId? Lease;
    }

    /// <summary>The signal tags of statuses: <c>0xB10E....</c>; the bit <see cref="EndBit"/> says it ended.</summary>
    internal const uint TagBit = 0xB10E0000, EndBit = 0x8000;

    private static readonly object Gate = new();
    private static readonly Dictionary<string, uint> Tags = new(StringComparer.Ordinal);
    private static readonly Dictionary<uint, Spec> Specs = new();
    private static readonly Dictionary<(uint Entity, uint Tag), Held> Holders = new();
    private static IDisposable? _tick, _signals, _hurt;

    private static bool ServerSide => Client.IsDedicatedServer || Client.IsHosting;

    /// <summary>The tag a status's program signals with: the same for the same mod and status, a clash takes the next one.</summary>
    public static uint TagOf(string mod, string key)
    {
        var name = $"{mod}|{key}";
        lock (Gate)
        {
            if (Tags.TryGetValue(name, out var had)) return had;
            var low = BlockIds.Fnv(System.Text.Encoding.UTF8.GetBytes(name)) & 0x7FFF;
            while (Tags.ContainsValue(TagBit | low)) low = (low + 1) & 0x7FFF;
            return Tags[name] = TagBit | low;
        }
    }

    /// <summary>What a status asks for. A mod that makes its blocks again replaces it.</summary>
    public static void Add(uint tag, Spec spec)
    {
        lock (Gate)
        {
            Specs[tag] = spec;
            _tick ??= BlocksBridge.AddTick("kiln blocks statuses", OnTick);
        }
    }

    /// <summary>A mod makes its blocks again or goes: its statuses say nothing until they are made again, and the creatures they held are let go.</summary>
    internal static void Forget(string mod)
    {
        List<ControlLeaseId> release = [];
        lock (Gate)
        {
            var gone = Specs.Where(x => x.Value.Mod == mod).Select(x => x.Key).ToHashSet();
            foreach (var t in gone) Specs.Remove(t);
            foreach (var k in Holders.Keys.Where(k => gone.Contains(k.Tag)).ToList())
            {
                if (Holders[k].Lease is { } l) release.Add(l);
                Holders.Remove(k);
            }
        }
        foreach (var l in release) Let(l);
    }

    /// <summary>For tests: what the runtime holds for an entity's status.</summary>
    internal static Held? HeldOf(EntityId entity, uint tag)
    {
        lock (Gate) return Holders.GetValueOrDefault((entity.Value, tag));
    }

    /// <summary>For tests: what a status asks for.</summary>
    internal static Spec? SpecOf(uint tag)
    {
        lock (Gate) return Specs.GetValueOrDefault(tag);
    }

    private static void OnTick(ulong step)
    {
        if (!ServerSide || step % 10 != 6) return;
        // from the service's own tick, so that the subscriptions are the service's
        lock (Gate)
        {
            if (Specs.Count == 0) return;
            _signals ??= Events.On<ImpactSignalEvent>(OnSignal);
            if (Specs.Values.Any(s => s.Absorb != null)) _hurt ??= Events.On<EntityHurtEvent>(OnHurt);
        }
    }

    internal static void OnSignal(ImpactSignalEvent e)
    {
        if ((e.Tag & 0xFFFF0000) != TagBit) return;
        var tag = e.Tag & ~EndBit;
        var ended = (e.Tag & EndBit) != 0;
        var holder = e.AsEntity;
        if (holder.IsNone) return;
        Spec? spec;
        Held? held = null;
        lock (Gate)
        {
            if (!Specs.TryGetValue(tag, out spec)) return;
            if (ended)
            {
                if (Holders.Remove((holder.Value, tag), out var h)) held = h;
            }
            else
            {
                // a start while it runs (the game replaced it): the pool is full again, a hold stays
                held = Holders.TryGetValue((holder.Value, tag), out var h) ? h : Holders[(holder.Value, tag)] = new Held();
                held.Pool = spec.Absorb ?? 0;
            }
        }
        if (ended)
        {
            if (held?.Lease is { } lease) Let(lease);
            return;
        }
        if (spec.Stun && held!.Lease == null) Stun(holder, tag, held, spec);
    }

    // A creature (not a player: the game has no hold for a player's input yet, and its status roots it) stands still: the game's long stun now, the hold from when its
    // current action has ended until the status does.
    private static void Stun(EntityId holder, uint tag, Held held, Spec spec)
    {
        if (holder.Value is < 1024 or > 0x7fffffff) return;   // a player's id, or a reserved one: no body Kiln can hold
        try
        {
            _ = Combat.Damage(holder, 0, options: new DamageOptions { Reaction = HitReaction.LongStun, ForceInterrupt = true, Aggro = 0 });
        }
        catch (Exception e) when (e is InvalidOperationException or ArgumentException or NotSupportedException)
        {
            BlocksBridge.Log(LogLevel.Debug, $"blocks: {spec.Mod}: status {spec.Status}: no long stun on {holder}: {e.Message}");
        }
        if (!CreatureControl.Available || !Capabilities.Is(CreatureControl.Caps.Operational)) return;
        try
        {
            var r = CreatureControl.AcquireAs("kiln.blocks", null, new EntityRef(holder, 0), ControlRole.PetStay);
            if (r.Ok)
            {
                bool keep;
                lock (Gate) keep = Holders.TryGetValue((holder.Value, tag), out var still) && ReferenceEquals(still, held);
                if (keep) held.Lease = r.Lease;
                else Let(r.Lease);
            }
            else BlocksBridge.Log(LogLevel.Debug, $"blocks: {spec.Mod}: status {spec.Status}: {holder} is not held: {r.Reason}");
        }
        catch (Exception e) when (e is InvalidOperationException or ArgumentException or KilnUnavailableException)
        {
            BlocksBridge.Log(LogLevel.Debug, $"blocks: {spec.Mod}: status {spec.Status}: {holder} is not held: {e.Message}");
        }
    }

    private static void Let(ControlLeaseId lease)
    {
        try { CreatureControl.ReleaseNow(lease); }
        catch (Exception e) when (e is InvalidOperationException or ArgumentException or KilnUnavailableException) { }
    }

    /// <summary>How much of a hit a shield of these types may take: all of it, or the hit's share of those types (the game's own split; damage it can't
    /// attribute, Kiln's true damage, is no type's).</summary>
    internal static int Takes(DamageAmounts byType, int amount, DamageType[]? types) =>
        types is null ? amount : Math.Min(amount, types.Sum(t => byType[t]));

    // A hit on a holder of a shield: as much of its damage as the pool holds (of the types it takes) is taken away.
    internal static void OnHurt(EntityHurtEvent e)
    {
        if (e.Canceled || e.Amount <= 0) return;
        List<(Spec Spec, int Absorbed)>? done = null;
        lock (Gate)
        {
            if (Holders.Count == 0) return;
            foreach (var ((entity, tag), held) in Holders)
            {
                if (entity != e.Target.Value || held.Pool <= 0 || !Specs.TryGetValue(tag, out var spec) || spec.Absorb == null) continue;
                var absorbed = Math.Min(held.Pool, Takes(e.DamageByType, e.Amount, spec.Types));
                if (absorbed <= 0) continue;
                held.Pool -= absorbed;
                e.Amount -= absorbed;
                (done ??= []).Add((spec, absorbed));
                if (e.Amount <= 0) break;
            }
        }
        if (done == null) return;
        var attacker = e.Attacker;
        foreach (var (spec, _) in done)
        {
            if (spec.OnAbsorb is not { } program || attacker.IsNone || attacker == e.Target || !World.TryGetPosition(attacker, out var at)) continue;
            var t = Abilities.RunProgram(program, at, new ImpactOptions
            {
                Root = e.Target, Tag = $"blocks:{spec.Mod}:{spec.Status}",
                Configs = new ImpactConfigs { [$"0x{EffectEmitter.CfgTarget:x8}"] = attacker },
            });
            if (t.IsFaulted) BlocksBridge.Log(LogLevel.Warn, $"blocks: {spec.Mod}: status {spec.Status}: onAbsorb did not start: {t.Exception?.GetBaseException().Message}");
        }
    }
}

/// <summary>What Kiln keeps for one holder of a status with a shield or a stun (<see cref="Blocks.StatusOn"/>). Since 0.2.0-dev.32.37.</summary>
/// <param name="ShieldLeft">What is left of its <see cref="StatusBlock.Absorbs"/> pool; null for a status with no shield.</param>
/// <param name="Held">A stun's Kiln.CreatureControl hold is in place (the broker admitted it; the body stands once its current action has ended).</param>
public sealed record StatusHold(int? ShieldLeft, bool Held);

public static partial class Blocks
{
    /// <summary>What Kiln keeps for <paramref name="entity"/>'s <paramref name="status"/> while it runs: what is left of its shield, whether a stun holds it
    /// (a HUD line of the pool, a check). Null when the entity doesn't have it, or the status has neither a shield nor a stun. Server side. Since 0.2.0-dev.32.37.</summary>
    /// <exception cref="ArgumentException"><paramref name="status"/> is not a status block.</exception>
    [ServerOnly]
    [AnyThread]
    public static StatusHold? StatusOn(EntityId entity, BlockHandle status)
    {
        ArgumentNullException.ThrowIfNull(status);
        if (status is not BlockHandle<StatusBlock> s) throw new ArgumentException($"{status} is a {status.BlockType.Name}, not a status", nameof(status));
        var tag = StatusControls.TagOf(s.Mod, s.Block.Was ?? s.Name);
        var spec = StatusControls.SpecOf(tag);
        var held = StatusControls.HeldOf(entity, tag);
        return spec == null || held == null ? null : new StatusHold(spec.Absorb != null ? held.Pool : null, held.Lease != null);
    }
}
