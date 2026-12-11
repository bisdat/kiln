// SPDX-License-Identifier: MIT
// 0.2.0-dev.32.37 deliveries (lane C): a line and a ring, a zone that moves forward or after the nearest enemy, an aura with a first burst, a chain that
// falls back on the caster, an allied summon in a look of its own, and what a held beam puts in the game. The held beam itself needs a player who holds a
// staff (a bot cannot charge one): here its data, and the game's channel sequence played on a character with Kiln holding its inputs.
using Kiln;

namespace BlocksAbilitiesTest;

public sealed partial class BlocksAbilitiesTestMod
{
    private EntityId? DeliveryOf(string block) => Spawn.FindByName($"{Me}.{block}.delivery", max: 5).Select(x => (EntityId?)x).FirstOrDefault();

    private async Task Deliveries3237()
    {
        var caster = await Character(60, 0);
        var front = await Enemy(60, 4);
        var far = await Enemy(60, 11);
        var side = await Enemy(63, 6);
        var back = await Enemy(60, -3);
        var near = await Enemy(61, 1);
        var all = new[] { front, far, side, back, near };
        foreach (var e in all) Combat.SetInvulnerable(e, true);
        string Names(IEnumerable<EntityId> list) => string.Join(",", list.Distinct().Select(e => e == front ? "front" : e == far ? "far" : e == side ? "side" : e == back ? "back" : e == near ? "near" : e == caster ? "caster" : e.ToString()));
        Info($"lane C place {Off(60, 0)}");

        // ---- a line ahead of the caster: front and far are on it, side is beside it, back is behind
        Check(await Cast(caster, "wall", 12), "Wall casts");
        var walled = Struck(35).Distinct().ToList();
        Check(walled.Contains(front) && walled.Contains(far) && !walled.Contains(side) && !walled.Contains(back), $"Line zone, 10 m from 2 m ahead, 2 m wide: only what is on the line: {Names(walled)}");

        // ---- a ring around the caster: within 7 m and not within 3.5 m
        Check(await Cast(caster, "ring", 12), "Ring casts");
        var ringed = Struck(36).Distinct().ToList();
        Check(ringed.Contains(front) && ringed.Contains(side) && !ringed.Contains(back) && !ringed.Contains(near) && !ringed.Contains(far), $"Ring zone, 3.5..7 m: {Names(ringed)}");

        // ---- an aura: on the caster, its burst once, then its hits
        Check(await Cast(caster, "aura", 70), "Aura casts");
        Check(Struck(38).Count(e => e == near) == 1, $"Aura's onStart: one burst on who stands in it: {Struck(38).Count(e => e == near)}");
        Check(Struck(39).Count(e => e == near) is >= 3 and <= 5, $"and its lasting hits every 0.5 s for 2 s: {Struck(39).Count(e => e == near)}");

        // ---- a zone that moves on along its facing: 4 m/s, a step every 0.5 s
        _hits.Clear();
        var r = Abilities.Cast(caster, $"{Me}:drift-zone");
        Check(r.Ok, "Drift zone casts");
        // where its entity is at each step, while it lives: the farthest it went from where it was first seen
        WorldPosition? start = null, last = null;
        EntityId? zone = null;
        for (var i = 0; i < 150; i++)
        {
            await Steps(1);
            zone ??= DeliveryOf("drift-zone");
            if (zone is not { } z || !World.Exists(z) || World.Position(z) is not { } at) continue;
            start ??= at;
            last = at;
        }
        var moved = start is { } a && last is { } b ? b.Z - a.Z : double.NaN;
        Info($"drift zone {zone}: {start} -> {last}");
        Check(moved is >= 3 and <= 13, $"A moving zone moves along its facing: {moved:0.0} m over its 3 s at 4 m/s, a 2 m step every 0.5 s");
        Check(Struck(33).Contains(far) || Struck(33).Contains(front), $"and hits what it reaches: {Names(Struck(33))}");
        await Steps(40);

        // ---- a zone after the nearest enemy: it heads to near first (1.4 m), and reaches it
        Check(await Cast(caster, "hunt-zone", 40), "Hunt zone casts");
        Check(Struck(34).Contains(near), $"A zone after the nearest enemy reaches it: {Names(Struck(34))}");
        await Steps(60);

        // ---- a chain that falls back on the caster: no ally in front, the caster is the one
        var mark = Blocks.Find("mark", Me)!;
        _buffs.Clear();
        Check(await Cast(caster, "mend-self"), "Mend Self casts");
        Check(_buffs.Any(x => x.Buff == mark.Guid && x.Target == caster), "Chain AllyOrSelf with no ally in front: the caster gets it");

        // ---- an allied summon: a Vukah (smaller) on the players' side, fighting a Vukah. Creatures act only near a player: a lab bot, if one is in, is brought here
        foreach (var e in all) Spawn.Destroy(e);
        try
        {
            foreach (var pl in Players.All) Info($"player brought near: {await Teleport.To(pl.Entity, Off(60, -15))}");
        }
        catch (Exception x) { Info($"no player brought: {x.Message}"); }
        await Steps(60);
        await Steps(4);
        _hits.Clear();
        Check(await Cast(caster, "ally", 10), "Ally casts");
        var ally = Spawn.FindByName($"{Me}.ally.summon", max: 5).FirstOrDefault();
        Check(!ally.IsNone, $"the summon is the styled copy of its template: {ally}");
        if (!ally.IsNone)
        {
            Faction side2;
            try { side2 = Creatures.Of(ally).Faction; } catch (Exception x) { side2 = Faction.None; Info($"faction read: {x.Message}"); }
            Check(side2 == Faction.PlayerAlly, $"of the side it was given: {side2}");
            var foe = await Enemy(60, 6);
            Info($"ally {ally} (at {World.Position(ally)}), foe {foe} (at {World.Position(foe)})");
            // the game's own relation of the two, as its AI and isEnemy read it (kiln.npcai's query)
            var relation = Factions.TryBetween(ally, foe);
            Check(relation is { Fights: true, Friends: false }, $"and the game has it fight a Vukah: {relation}");
            var toPlayer = Players.All.FirstOrDefault() is { } pl ? Factions.TryBetween(ally, pl.Entity) : null;
            Check(toPlayer is null or { Fights: false }, $"and not the players: {toPlayer}");
            // a fight needs the world streamed around them, which a lab bot does not do: what happens is told, not judged
            _hits.Clear();
            try { await Combat.Damage(foe, 1, ally); } catch (Exception x) { Info($"first blow: {x.Message}"); }
            await Steps(600);
            Info($"in 20 s: hits on the Vukah {_hits.Count(h => h.Target == foe)}, on the ally {_hits.Count(h => h.Target == ally)}; ally at {World.Position(ally)}, foe at {World.Position(foe)}");
            Spawn.Destroy(foe);
            Spawn.Destroy(ally);
        }

        // ---- a held beam: what it puts in the game
        var beam = Content.Templates.Get($"{Me}.held.delivery");
        Check(beam != null && Math.Abs(beam.GetNumber("MoveColliderWithRay.maxLength") - 25) < 1e-3, $"Held beam: the game's follow-beam with its range: {beam?.GetNumber("MoveColliderWithRay.maxLength")}");
        var seq = Content.Sequences.Get($"{Me}.held.cast");
        var spawns = seq?.Get("events[SpawnEntityEvent#0].templateReference");
        Check(seq != null && spawns?.Guid == beam?.Guid, $"its channel places it: {spawns}");
        var costs = Enumerable.Range(0, 4).Select(k => seq?.GetNumber($"events[PayUsageCost#{k}].impactValues.0xaf236ece") ?? -1).ToArray();
        Check(costs.SequenceEqual(new double[] { 8, 8, 7, 7 }), $"and pays 15 mana a second, 8 then 7: {string.Join(",", costs)}");
        var spellItem = Content.Items.Get($"{Me}.held");
        try { Info($"held beam item: {spellItem}, channelled: {spellItem?.Get("impactValues[0xd2a76272]")}"); }
        catch (Exception x) { Info($"held beam item: {spellItem} ({x.Message})"); }

        // the channel played on a character, Kiln holding its inputs: the beam comes, its program runs while the sequence holds
        var beamer = await Character(60, -10);
        var target = await Enemy(60, -4);
        Combat.SetInvulnerable(target, true);
        _hits.Clear();
        var started = Ran(ProgramOf("held", ".delivery"));
        var played = seq != null && Abilities.PlaySequence(beamer, seq.Guid, SequenceOptions.Default);
        Info($"held beam: PlaySequence {played}");
        EntityId? placed = null;
        var lived = 0;
        for (var i = 0; i < 240; i++)
        {
            await Steps(1);
            placed ??= DeliveryOf("held");
            if (placed is { } p && World.Exists(p)) lived++;
        }
        Info($"held beam played on a character: placed {placed}, alive {lived} steps of 240, program starts {Ran(ProgramOf("held", ".delivery")) - started}, hits {Names(Struck(40))}");
        Spawn.Destroy(beamer);
        Spawn.Destroy(target);
        Spawn.Destroy(caster);
    }
}
