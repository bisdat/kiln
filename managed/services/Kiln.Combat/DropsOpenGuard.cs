// SPDX-License-Identifier: MIT
// kiln#244 (since 0.2.0-dev.32.37): EntityDropsEvent before a player first opens the container. Most enemy loot containers
// fill on that first open (docs/re/content.md 8.4c), and kiln.combat reports a drop 12 to 24 steps after it appears. While
// EntityDropsEvent has handlers, Kiln.Gameplay's InteractEvent and LootEvent (Pre, before the game handles the open) ask
// kiln.combat whether the host is a drop it has not reported yet (drop_claim); if it is, EntityDropsEvent is posted for it
// there, so LootLevel / LootNode (and CreatureRef.Loot) still change what it fills with. A canceled drop is destroyed and
// the open refused, as a canceled report destroys it.
using System.Runtime.CompilerServices;

namespace Kiln;

internal static unsafe class DropsOpenGuard
{
    private static EventSubscription? _interact, _loot;

    /// <summary>Claims a drop before its first open in place of kiln.combat's drop_claim (tests; null: kiln.combat's): the
    /// DROPS event, or null.</summary>
    internal static Func<EntityId, CombatNative.Event?>? Claim { get; set; }

    /// <summary>Destroys a canceled drop (tests replace it).</summary>
    internal static Func<EntityId, bool> Destroy { get; set; } = static e => Spawn.Destroy(e);

    /// <summary>The guard is on (tests).</summary>
    internal static bool On => _interact is not null;

    /// <summary>Combat's listener, once a step: on while EntityDropsEvent has handlers and kiln.combat can claim.</summary>
    internal static void Update(bool drops)
    {
        var want = drops && CanClaim();
        if (want == _interact is not null) return;
        if (want) Subscribe();
        else
        {
            _interact?.Dispose();
            _loot?.Dispose();
            _interact = _loot = null;
        }
    }

    // Apart from Update (called every step) so Kiln.Gameplay's types load only once the guard turns on.
    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void Subscribe()
    {
        // Kiln's own handlers (no mod: they live as long as Kiln.Combat), last, so a mod's cancel of the open counts
        var outer = ModContext.CurrentMod;
        ModContext.CurrentMod = null;
        try
        {
            _interact = Events.On<InteractEvent>(static e => Opening(e.Host, e.Cancel), EventPriority.Lowest);
            _loot = Events.On<LootEvent>(static e => Opening(e.Host, e.Cancel), EventPriority.Lowest);
        }
        finally { ModContext.CurrentMod = outer; }
    }

    /// <summary>A player opens (or loots) <paramref name="host"/>: a drop not reported yet is reported now. True when it was
    /// one. <paramref name="refuse"/> cancels the open when a handler canceled the drop.</summary>
    internal static bool Opening(EntityId host, Action refuse)
    {
        if (host.IsNone || host.IsPlayer || (Claim ?? ClaimNative)(host) is not { } e) return false;
        if (Events.Post(new EntityDropsEvent(e)).Canceled)
        {
            refuse();
            Destroy(host);
        }
        return true;
    }

    private static bool CanClaim() => Claim is not null || CombatNative.V6 is not null;

    private static CombatNative.Event? ClaimNative(EntityId host)
    {
        var t = CombatNative.V6;
        if (t == null) return null;
        CombatNative.Event e = default;
        e.Size = (uint)sizeof(CombatNative.Event);
        return t->DropClaim(host.Value, &e) == CombatNative.Ok ? e : null;
    }

    /// <summary>Turns the guard off (tests).</summary>
    internal static void Reset() => Update(false);
}
