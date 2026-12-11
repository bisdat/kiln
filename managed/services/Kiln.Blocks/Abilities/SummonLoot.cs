// SPDX-License-Identifier: MIT
// SummonBlock.NoLoot (since 0.2.0-dev.32.37, orchestrator 12-11): a summon killed by its own caster gave the game's full experience
// (lab: an allied Vukah summon +100, as a plain Vukah) and kept its loot table, so a caster could farm their summons. Kiln.Abilities'
// summon table calls this on the tick thread as it tracks a summon whose rule says NoLoot: the creature's XP factor goes to 0 and its
// random loot off (Kiln.Creatures, per entity). Docs: docs/kiln/modding/blocks.md, "Summons: caster, cap and lifetime".
namespace Kiln;

internal static class SummonLoot
{
    private static int _warned;

    /// <summary>Tick thread: no experience and no loot from <paramref name="summon"/> when its rule says so.</summary>
    internal static void Apply(EntityId summon, SummonRule rule)
    {
        if (!rule.NoLoot) return;
        try
        {
            var c = Creatures.Of(summon);
            c.XpFactor = 0;
            c.Loot.Disabled = true;
        }
        catch (Exception e) when (e is KilnUnavailableException or InvalidOperationException or ArgumentException)
        {
            // not a creature (a totem, a zone: nothing to farm), or kiln.creatures is off here
            if (Interlocked.Exchange(ref _warned, 1) == 0)
                BlocksBridge.Log(LogLevel.Info, $"blocks: {rule.Group}: no experience/loot change on summon {summon}: {e.Message}");
        }
    }
}
