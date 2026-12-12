// SPDX-License-Identifier: MIT
// debuff-perkhits (0.2.0-dev.32.37): a perk's OnHit and Leech run on every hit of a Kiln spell's delivery, not only its main hit, and
// what a trigger does never runs it again. A character holds a sword whose enhancement (unlocked) has an OnHit of a small ice hit (its
// proc, counted by its program) and a leech of half the triggering hit; a spell's zone (its main hit, fire 6, and a second hit, fire 8,
// each tick) is placed on a Vukah with the character as its root, as a staff's cast places it. The perk's onHit also applies a status
// whose ticks deal damage (review: perk -> status -> tick -> perk must not loop). Then an ability's zone (its hits stay marked Other)
// and a Combat.Damage hit (true damage) are told for comparison.
using Kiln;

namespace BlocksAbilitiesTest;

public sealed partial class BlocksAbilitiesTestMod
{
    private const string KilnHitsZone = Me + ".kiln-hits-zone.delivery";

    private void DefineKilnHits()
    {
        // review (debuff-perkhits): the perk's onHit also applies a status whose ticks deal damage (lightning 1): the chain perk -> status ->
        // tick -> perk. The ticks' hits are marked Other, so they never run the perk: its procs stay one per landed hit of the spell
        var scorch = Blocks.Define("kiln-hits-scorch", new StatusBlock
        {
            Name = "Kiln Hits Scorch", Seconds = 3, TickEvery = 0.5, OnTick = [new EffectBlock { Damage = Damage.Lightning(1), Flinch = Flinch.None }],
        });
        var perk = Blocks.Define("kiln-hits-perk", new PerkBlock
        {
            // Run = Frost counts each proc (RunNatives.Calls: two procs of one step on one target are one applyDamage event of the program's)
            Name = "Thirst", OnHit = [new EffectBlock { Run = Natives.Frost, Damage = Damage.Ice(2), Flinch = Flinch.None, Leech = new LeechBlock { Health = 0.5f }, Applies = new StatusApply { Status = scorch } }],
        });
        Blocks.Define("kiln-hits-sword", new WeaponBlock { Name = "Thirst Sword", Class = WeaponClass.Sword, Stats = new WeaponStats { Level = 5, Power = 20, Rarity = Rarity.Uncommon }, Perks = [perk] });
        EffectBlock Fire(float n) => new() { Damage = Damage.Fire(n), Flinch = Flinch.None };
        Blocks.Define("kiln-hits-zone", new SpellBlock
        {
            Name = "Kiln Hits Zone", Cast = new CastBlock { ManaCost = 5 },
            Delivery = new ZoneBlock { Radius = 4, Seconds = 1.2, TickEvery = 0.5, Effects = [Fire(6), Fire(8)] },
        });
        Blocks.Define("kiln-hits-ability", new AbilityBlock { Name = "Kiln Hits Ability", Delivery = new ZoneBlock { Radius = 5, Seconds = 1.2, TickEvery = 0.5, Effects = [Fire(5)] } });
    }

    private async Task PerkKilnHits()
    {
        // the lab's bot (a player standing on the ground: a fresh Vukah is an enemy of a player's zone; a character spawned here floats
        // above it, and its zones found no enemy in runs 1-3), else a character; the Vukah 3 m in front of it
        var bot = LabBots.All().FirstOrDefault(b => b.InGame && !b.Ended)?.Entity ?? EntityId.None;
        var wearer = !bot.IsNone ? bot : await Character(24, 25);
        if (!bot.IsNone) Combat.SetInvulnerable(wearer, true);
        var standing = World.Position(wearer)!.Value;
        var target = await Make("Enemy_Vukah_Melee", new WorldPosition(standing.X + 3, standing.Y, standing.Z));
        Info($"kiln hits: the wearer is {(bot.IsNone ? "a character" : "the lab bot")} {wearer}");
        var sword = Blocks.Find("kiln-hits-sword", Me)!;
        var perk = ProgramOf("kiln-hits-perk", ".perk");
        var zone = ProgramOf("kiln-hits-zone", ".delivery");
        var scorch = ProgramOf("kiln-hits-scorch", ".status");
        var ability = ProgramOf("kiln-hits-ability", ".delivery");
        Info($"kiln hits: give the sword: {await Items.Give(wearer, sword.GameName, 1)}");
        await Steps(20);
        var slot = Items.Read(wearer)?.Slots.FirstOrDefault(x => !x.IsEmpty && x.Item.Value == sword.Id);
        if (!Check(slot is { ItemEntity.IsNone: false }, $"kiln hits: the sword is in the bag with an item entity: slot {slot?.Slot}")) return;
        var index = (uint)slot!.Slot.Index;
        Check(GameTree.GameRequest(slot.ItemEntity, 4, 1), "kiln hits: the perk unlocked");
        GameTree.GameRequest(wearer, 5, index);
        await Steps(24);
        // a fresh Vukah is no one's enemy until something hits it (the teleport-blink lane's resist check: a blast took 0 before): wake it
        Info($"kiln hits: wake the Vukah: {(await Combat.Damage(target, 1, wearer)).State}");
        await Steps(30);
        var dealt = new List<EntityDamagedEvent>();
        using var sub = Events.On<EntityDamagedEvent>(e => { if (e.RootTarget == target) lock (dealt) dealt.Add(e); });

        // the spell's zone on the Vukah, the character its root (as a staff's cast places it); the character down to 40 health for the leech
        // (god mode puts a lost health back at the next step: off for the write, on again from 40, so the Vukah's hits do not count)
        Combat.SetInvulnerable(wearer, false);
        Combat.SetHealth(wearer, 40);
        Combat.SetInvulnerable(wearer, true);
        await Steps(2);
        var before = Combat.GetHealth(wearer)?.Current ?? 0;
        _hits.Clear();
        RunNatives.Calls.Clear();
        var ran = Ran(zone);
        var at = World.Position(target)!.Value;
        var placed = await Abilities.RunImpact(KilnHitsZone, at, new ImpactOptions { Root = wearer, Tag = Me });
        Info($"kiln hits: programs perk 0x{perk:x8}, spell zone 0x{zone:x8}, ability zone 0x{ability:x8}; the zone placed {placed} (alive {World.Exists(placed)}) at {at}; the character at {World.Position(wearer)}, the Vukah at {World.Position(target)}");
        await Steps(60);
        Info($"kiln hits: the zone's program started {Ran(zone) - ran} time(s); its hits on anyone: {_hits.Count(h => h.Impact.ProgramId == zone)} " +
             $"({string.Join(", ", _hits.Where(h => h.Impact.ProgramId == zone).Select(h => $"{h.Target}:{h.Damage.Fire}").Take(8))}); every hit seen: {_hits.Count}");
        if (World.Exists(placed)) Spawn.Destroy(placed);
        // the perk's status ticks on after the zone is gone (3 s, every 0.5 s): a loop would show as procs after the spell's last hit
        await Steps(90);
        var after = Combat.GetHealth(wearer)?.Current ?? 0;
        var spell = _hits.Where(h => h.Target == target && h.Impact.ProgramId == zone).ToList();
        var main = spell.Count(h => Math.Abs(h.Damage.Fire - 6) < 1e-3);
        var second = spell.Count(h => Math.Abs(h.Damage.Fire - 8) < 1e-3);
        var procs = RunNatives.Calls.Count(c => c.Target == target);
        Info($"kiln hits: the perk's own hit events on the Vukah: {_hits.Count(h => h.Impact.ProgramId == perk && h.Target == target)} (one per step and target)");
        var ticks = _hits.Where(h => h.Target == target && h.Impact.ProgramId == scorch).ToList();
        List<EntityDamagedEvent> mine;
        lock (dealt) mine = [.. dealt.Where(e => e.Attacker == wearer && e.Target == target)];
        var spellTook = mine.Where(e => !e.Attacks.HasFlag(AttackCategories.Other)).Sum(e => e.Amount);
        Info($"kiln hits: the spell's hits' kinds {string.Join(", ", mine.Select(e => e.Attacks.DisplayName()).Distinct())}; health {before} -> {after}");
        Check(main > 0 && second > 0, $"kiln hits: the spell's zone hits the Vukah each tick, its main and its second hit: {main} + {second}");
        Check(mine.Any(e => e.Attacks == AttackCategories.Magic), $"kiln hits: its second hit is a plain magic hit, not marked Other: {string.Join(", ", mine.Select(e => e.Attacks.DisplayName()).Distinct())}");
        // the game lands one hit per program, target and step (the conclusion keeps the larger: here the zone's second hit, fire 8, a plain
        // Magic hit that was marked Other before 32.37): the perk runs once on each landed hit, never on its own (run blocks7: 2 for 2)
        var landed = mine.Where(e => !e.Attacks.HasFlag(AttackCategories.Other)).Select(e => e.Step).Distinct().Count();
        Check(landed > 0 && procs == landed,
            $"kiln hits: the perk's onHit runs on every landed hit of the spell's delivery, the plain second hit too, once each (no loop: its own hits do not run it): {procs} proc(s) for {landed} landed hit(s) of {main} + {second} applied");
        // the status the perk applied ticked on the Vukah (its hits marked Other), and those ticks ran the perk no time: the procs above
        // are the spell's landed hits alone
        var tickKinds = mine.Where(e => e.Attacks.HasFlag(AttackCategories.Other)).Select(e => e.Attacks.DisplayName()).Distinct();
        Info($"kiln hits: the perk's status ticked {ticks.Count} time(s) on the Vukah; Other hits the wearer dealt: {string.Join(", ", tickKinds)}");
        Check(ticks.Count > 0 && procs == landed,
            $"kiln hits: perk -> status -> its damaging tick -> perk does not loop: {ticks.Count} tick hit(s) of the perk's status, {procs} proc(s) for {landed} landed spell hit(s)");
        Check(spellTook > 0 && after - before >= spellTook * 0.4,
            $"kiln hits: the perk's leech heals from every hit of the spell: {after - before} health back for {spellTook} the spell's hits took (half of it is the leech)");

        // an ability's zone: its hits stay marked (what an effect's Casts starts), so the perk does not run on them
        _hits.Clear();
        RunNatives.Calls.Clear();
        lock (dealt) dealt.Clear();
        var cast = Abilities.Cast(wearer, $"{Me}:kiln-hits-ability");
        await Steps(60);
        var abilityHits = _hits.Count(h => h.Target == target && h.Impact.ProgramId == ability);
        var abilityProcs = RunNatives.Calls.Count(c => c.Target == target);
        lock (dealt) mine = [.. dealt.Where(e => e.Attacker == wearer && e.Target == target)];
        Info($"kiln hits: the ability's cast {cast.Ok} {cast.Reason}; its hits' kinds {string.Join(", ", mine.Select(e => e.Attacks.DisplayName()).Distinct())}");
        if (abilityHits > 0)
            Check(abilityProcs == 0 && mine.All(e => e.Attacks.HasFlag(AttackCategories.Other)),
                $"kiln hits: an ability's hits stay marked Other and run no on-hit effect (an effect's Casts never loops): {abilityHits} hit(s), {abilityProcs} proc(s)");
        else Info("kiln hits: the ability's zone hit nothing here (not judged)");

        // Combat.Damage: Kiln's true damage, no attack kind; told, not judged (the game's hit stream decides whether a perk sees it)
        _hits.Clear();
        RunNatives.Calls.Clear();
        var r = await Combat.Damage(target, 3, wearer);
        await Steps(10);
        Info($"kiln hits: Combat.Damage(Vukah, 3, wearer): {r.State}; the perk's onHit ran {RunNatives.Calls.Count(c => c.Target == target)} time(s) for it");
        GameTree.GameRequest(wearer, 5, index == 0 ? 1u : 0u);
        await Steps(10);
        if (!bot.IsNone) Combat.SetInvulnerable(wearer, false);
        Spawn.Destroy(target);
    }
}
