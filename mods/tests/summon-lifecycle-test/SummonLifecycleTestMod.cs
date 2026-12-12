// SPDX-License-Identifier: MIT
// Lab only (0.2.0-dev.32.37: SummonBlock despawnWith, max and onMax; Kiln.Summons). Once a lab bot is in the world
// (mods/tests/summon-lifecycle-test/run.sh sends one), this mod casts summons as the bot and prints
// "summon-lifecycle-test: PASS|FAIL|INFO ..." and "summon-lifecycle-test: done":
//  - a cap of 2 that replaces the oldest keeps 2 after three casts: the first is gone, the newest two are there;
//  - a cap of 1 that refuses summons once, and the refused cast spawns nothing;
//  - a styled summon with a scale of one of the game's player totems (no ScaleComponent of their own) loads, spawns and has the scale;
//  - what an allied summon (side playerAlly) leaves when it is killed: by an enemy, by the bot, and a plain spawned Vukah killed by
//    the bot as the control (new entities near the body, the bot's experience): INFO lines, the answer for blocks.md;
//  - the bot logs out (drive.py, on "leave now": the game's own logout): every summon linked to it is gone, and the one that never
//    goes with its caster is still there.
//  - review (0.2.0-dev.32.37): a second bot ("Death Bot") casts and is killed: its linked summons go with its death (the game's dead
//    state), the never one stays; an allied summon killed (by an enemy or its caster) is no longer tracked, gives no experience,
//    and the bot looting its body (the game's LootInteractionEvent) gets nothing, where a plain Vukah's body gives its loot.
using System.Diagnostics;
using Kiln;

namespace SummonLifecycleTest;

public sealed class SummonLifecycleTestMod : Mod
{
    private const string Me = "summon-lifecycle-test";
    private const string MainBot = "Summon Bot", DeathBot = "Death Bot";
    private const string Bunny = "Enemy_Wildlife_Bunny_SM";
    // one of the game's player totems: its template has no ScaleComponent (the styled copy is given one)
    private const string Vukah = "Enemy_Vukah_Melee";
    private const string Totem = "Prop_Player_Ally_Totem_Projectile_Fire_1";
    private int _pass, _fail;

    public override void OnLoad()
    {
        Blocks.Define("imp-max", new AbilityBlock { Name = "Two at most", Delivery = new SummonBlock { Template = Bunny, Max = 2 } });
        Blocks.Define("imp-refuse", new AbilityBlock
        {
            Name = "One, refused after", Delivery = new SummonBlock { Template = Bunny, Max = 1, OnMax = SummonOverflow.Refuse },
        });
        Blocks.Define("imp", new AbilityBlock { Name = "Linked", Delivery = new SummonBlock { Template = Bunny } });
        Blocks.Define("totem", new AbilityBlock
        {
            Name = "Small totem", Delivery = new SummonBlock { Template = Totem, Style = new SummonStyle { Scale = 0.7 } },
        });
        Blocks.Define("ally", new AbilityBlock
        {
            Name = "Allied Vukah", Delivery = new SummonBlock { Template = Vukah, Side = Faction.PlayerAlly },
        });
        Blocks.Define("imp-free", new AbilityBlock { Name = "Never linked", Delivery = new SummonBlock { Template = Bunny, DespawnWith = SummonDespawn.Never, Max = 5 } });  // a cap: tracked, let go on leave
        _ = Run();
    }

    private void Info(string s) => Log.Info($"{Me}: INFO " + s);

    private bool Check(bool ok, string what)
    {
        if (ok) _pass++; else _fail++;
        Log.Info($"{Me}: {(ok ? "PASS" : "FAIL")} {what}");
        return ok;
    }

    private async Task Steps(int n)
    {
        for (var i = 0; i < n; i++) await Context.Scheduler.NextTick();
    }

    private static string Group(string block) => $"{Me}:{block}";

    private async Task<bool> Cast(EntityId bot, string block, int steps = 30)
    {
        var id = Blocks.Find(block, Me)!.GameName;
        var r = Abilities.Cast(bot, id);
        if (!r.Ok) Info($"cast {id}: {r.Reason}");
        await Steps(steps);
        return r.Ok;
    }

    private static HashSet<uint> BunniesNear(EntityId bot) =>
        World.Position(bot) is { } at ? Spawn.FindByName(Bunny, at, 40, 200).Select(e => e.Value).ToHashSet() : [];

    private static double Xp(EntityId bot) => Players.Find(bot)?.Attributes()?.Experience.Value ?? double.NaN;

    // every entity with a CurrentTransform within 10 m (a drop is one): one pass over the entity map, fine in a lab
    private static HashSet<uint> Near(WorldPosition at) =>
        World.Find("CurrentTransform").Where(e => World.Position(e) is { } q && q.DistanceTo(at) < 10).Select(e => e.Value).ToHashSet();

    // Kills `victim` with `killer` as the attacker; what came into the world near it after and the bot's experience change
    private static int Bag(EntityId bot) => Items.Read(bot)?.Slots.Sum(s => s.Count) ?? -1;

    private async Task<(int New, string Names, double Xp, int Looted)> Death(EntityId bot, EntityId victim, EntityId killer, string what)
    {
        var at = World.Position(victim);
        if (at is not { } p) { Info($"{what}: {victim} has no position"); return (-1, "", double.NaN, -1); }
        var before = Near(p);
        var xp0 = Xp(bot);
        HitResult? hit = null;
        try { hit = await Combat.Kill(victim, killer); } catch (Exception e) { Info($"{what}: kill threw {e.Message}"); }
        await Steps(150);
        var added = Near(p).Where(id => !before.Contains(id) && id != victim.Value).Select(id => new EntityId(id)).ToList();
        var names = string.Join(", ", added.Select(e => Spawn.Inspect(e)?.TemplateName ?? e.ToString()));
        var dxp = Xp(bot) - xp0;
        Info($"{what}: killed by {killer} ({hit?.ToString() ?? "no result"}), gone {!World.Exists(victim)}; new near the body: {added.Count} [{names}]; bot experience {xp0} -> {Xp(bot)} ({dxp:+0;-0;0})");
        // the bot loots the body as a player does (the game's LootInteractionEvent, all of it): what came into its bag
        var bag0 = Bag(bot);
        try { Gameplay.Inject.Loot(bot, victim); } catch (Exception e) { Info($"{what}: loot threw {e.Message}"); }
        await Steps(60);
        var looted = Bag(bot) - bag0;
        Info($"{what}: the bot looted the body: bag {bag0} -> {Bag(bot)} ({looted:+0;-0;0} items); still tracked {Summons.OwnerOf(victim) != EntityId.None}");
        return (added.Count, names, dxp, looted);
    }

    private async Task Deaths(EntityId bot)
    {
        var at = World.Position(bot)!.Value;
        var vukahs0 = Spawn.FindByName(Vukah, at, 30, 50).Select(e => e.Value).ToHashSet();
        Check(await Cast(bot, "ally"), "ally cast");
        var ally = Summons.Of(bot, Group("ally")).LastOrDefault();
        foreach (var v in Spawn.FindByName(Vukah, at, 30, 50).Where(e => !vukahs0.Contains(e.Value)))
            Info($"new Vukah {v} after the ally cast: health {Combat.GetHealth(v)?.ToString() ?? "none"}, tracked by {Summons.OwnerOf(v)}");
        var foe = await Spawn.Entity(Vukah, at with { X = at.X + 8 });  // after the ally is checked: it fights the ally at once
        await Steps(10);
        try { Combat.SetInvulnerable(foe, true); } catch (InvalidOperationException e) { Info($"foe {foe} not made invulnerable: {e.Message}"); }
        Check(!ally.IsNone && World.Exists(ally), $"an allied Vukah summon: {ally} ({Spawn.Inspect(ally)?.TemplateName})");
        if (!ally.IsNone)
        {
            var c = Creatures.Of(ally);
            Check(c.XpFactor == 0 && c.Loot.Disabled, $"an allied summon (noLoot by default) has XP factor 0 and its loot off: {c.XpFactor}, {c.Loot.Disabled}");
        }
        var byFoe = ally.IsNone ? (-1, "", double.NaN, -1) : await Death(bot, ally, foe, "allied summon killed by an enemy Vukah");
        Check(!ally.IsNone && Summons.OwnerOf(ally) == EntityId.None && !Summons.Of(bot, Group("ally")).Contains(ally),
            $"a killed summon is no longer tracked (its body stays the game's): {ally}");
        Spawn.Destroy(foe);  // lab 3: the invulnerable foe killed the second ally before the caster could
        await Steps(10);
        Check(await Cast(bot, "ally"), "ally cast 2");
        var ally2 = Summons.Of(bot, Group("ally")).LastOrDefault(e => World.Exists(e));
        if (!ally2.IsNone)
        {
            var c2 = Creatures.Of(ally2);
            Check(c2.XpFactor == 0 && c2.Loot.Disabled, $"the second allied summon has XP factor 0 and its loot off: {c2.XpFactor}, {c2.Loot.Disabled}");
        }
        var byBot = ally2.IsNone ? (-1, "", double.NaN, -1) : await Death(bot, ally2, bot, "allied summon killed by the bot (its caster)");
        var plain = await Spawn.Entity(Vukah, at with { X = at.X - 6 });
        await Steps(30);
        var control = await Death(bot, plain, bot, "control: a plain spawned Vukah killed by the bot");
        Log.Info($"{Me}: RESULT ally-by-enemy new={byFoe.Item1} xp={byFoe.Item3} looted={byFoe.Item4}; ally-by-caster new={byBot.Item1} xp={byBot.Item3} " +
                 $"looted={byBot.Item4}; control new={control.New} xp={control.Xp} looted={control.Looted}");
        Check(byFoe.Item3 == 0 && byBot.Item3 == 0 && control.Xp > 0,
            $"no experience from an allied summon's death, by an enemy ({byFoe.Item3}) or by its caster ({byBot.Item3}); a plain Vukah gives {control.Xp}");
        Check(byFoe.Item4 <= 0 && byBot.Item4 <= 0 && control.Looted > 0,
            $"no loot from an allied summon's body ({byFoe.Item4}, {byBot.Item4} items); a plain Vukah's body gives {control.Looted}");
    }

    // A second bot casts, then is killed: what is linked to it goes with its death (the sweep, about every 0.2 s), the never one stays.
    private async Task CasterDeath()
    {
        var sw = Stopwatch.StartNew();
        LabBotInfo? d = null;
        while (sw.Elapsed.TotalSeconds < 120 && d is null)
        {
            d = LabBots.All().FirstOrDefault(b => b.InGame && b.Name == DeathBot && World.Position(b.Entity) is not null);
            if (d is null) await Steps(15);
        }
        if (d is null) { Check(false, $"a second lab bot ({DeathBot}) joined"); return; }
        var caster = d.Entity;
        Check(await Cast(caster, "imp"), "death bot: imp cast");
        Check(await Cast(caster, "imp-max"), "death bot: imp-max cast");
        Check(await Cast(caster, "imp-free"), "death bot: imp-free cast");
        var free = Summons.Of(caster, Group("imp-free"));
        var linked = Summons.Of(caster).Except(free).ToList();
        Check(linked.Count == 2 && free.Count == 1 && linked.Concat(free).All(World.Exists),
            $"the death bot's summons: linked {string.Join(",", linked)}, never {string.Join(",", free)}");
        HitResult? hit = null;
        try { hit = await Combat.Kill(caster); } catch (Exception e) { Info($"death bot: kill threw {e.Message}"); }
        var t = Stopwatch.StartNew();
        while (t.Elapsed.TotalSeconds < 5 && linked.Any(World.Exists)) await Steps(1);
        var health = Combat.TryGetHealth(caster, out var h) ? $"current {h.Current}, dead {h.Dead}, actor {h.HasActor}" : "none";
        Info($"death bot {caster} killed ({hit?.ToString() ?? "no result"}); health {health}; in game " +
             $"{LabBots.All().Any(b => b.Id == d.Id && b.InGame)}; summons gone after {t.Elapsed.TotalSeconds:F2} s");
        Check(!linked.Any(World.Exists), $"every summon linked to the caster went when it died: {linked.Count(World.Exists)} of {linked.Count} left");
        Check(free.Count == 1 && World.Exists(free[0]), $"the summon that never goes with its caster stays after its death: {string.Join(",", free)}");
        Check(Summons.Count(caster) == 0, $"nothing is tracked for the dead caster: {Summons.Count(caster)}");
        foreach (var e in free) Spawn.Destroy(e);
    }

    private async Task Run()
    {
        try
        {
            var sw = Stopwatch.StartNew();
            while (!Spawn.WorldRunning && sw.Elapsed.TotalSeconds < 300) await Steps(1);
            while ((Abilities.Status?.ProgramsTotal ?? 0) < 500 && sw.Elapsed.TotalSeconds < 360) await Steps(10);
            LabBotInfo? found = null;
            while (sw.Elapsed.TotalSeconds < 900 && found is null)
            {
                found = LabBots.All().FirstOrDefault(b => b.InGame && b.Name == MainBot && World.Position(b.Entity) is not null);
                if (found is null) await Steps(15);
            }
            if (found is null) { Check(false, "a lab bot joined (none within 15 minutes)"); return; }
            await Steps(90);
            var bot = found.Entity;
            Info($"bot {found.Id} entity {bot} at {World.Position(bot)}; kiln.Summon {Abilities.Natives.StateOf(0xd7289858)}");

            // ---- a cap of 2 that replaces the oldest
            var first = new List<EntityId>();
            for (var i = 0; i < 3; i++)
            {
                Check(await Cast(bot, "imp-max"), $"imp-max cast {i + 1}");
                if (i == 0) first.AddRange(Summons.Of(bot, Group("imp-max")));
            }
            var kept = Summons.Of(bot, Group("imp-max"));
            Check(first.Count == 1, $"the first cast's summon is tracked for the bot: {string.Join(",", first)}");
            Check(kept.Count == 2 && kept.All(World.Exists), $"max 2 with replaceOldest keeps 2, both in the world: {string.Join(",", kept)}");
            Check(first.Count == 1 && !kept.Contains(first[0]) && !World.Exists(first[0]), $"... and the oldest ({string.Join(",", first)}) is gone");

            // ---- a cap of 1 that refuses
            Check(await Cast(bot, "imp-refuse"), "imp-refuse cast 1");
            var one = Summons.Of(bot, Group("imp-refuse"));
            Check(one.Count == 1 && World.Exists(one[0]), $"the first refusing cast summons one: {string.Join(",", one)}");
            var before = BunniesNear(bot);
            Check(await Cast(bot, "imp-refuse"), "imp-refuse cast 2 (the cast itself runs)");
            var after = BunniesNear(bot);
            var still = Summons.Of(bot, Group("imp-refuse"));
            var newer = after.Where(id => !before.Contains(id)).ToList();  // a bunny may wander off: only a new one counts
            Check(still.SequenceEqual(one) && newer.Count == 0, $"a refused summon does not spawn: tracked {string.Join(",", still)}, bunnies near {before.Count} -> {after.Count}, new {string.Join(",", newer)}");

            // ---- a scaled copy of a template without a ScaleComponent (orchestrator 12-11: the load failed with "no component ScaleComponent")
            Check(Blocks.Find("totem", Me) is not null, "the scaled totem block loaded");
            Check(await Cast(bot, "totem"), "totem cast");
            var totems = Summons.Of(bot, Group("totem"));
            var totem = totems.FirstOrDefault();
            var scaled = !totem.IsNone && World.TryRead<float>(totem, "ScaleComponent", out var scale) ? scale : (float?)null;
            Info($"totem {totem}: {Spawn.Inspect(totem)?.TemplateName}");
            Check(totems.Count == 1 && World.Exists(totem) && scaled is { } sc && Math.Abs(sc - 0.7f) < 1e-4,
                $"the scaled totem copy is in the world with ScaleComponent.uniformScale 0.7: {totem}, {scaled}");
            foreach (var t in totems) Spawn.Destroy(t);
            await Steps(15);

            // ---- what an allied summon leaves when it dies (orchestrator 12-11: loot or experience to farm?)
            await Deaths(bot);

            // ---- a caster's death (review: unit-tested only before)
            await CasterDeath();

            // ---- linked to the caster, and not
            Check(await Cast(bot, "imp"), "imp cast");
            Check(await Cast(bot, "imp-free"), "imp-free cast");
            var linked = Summons.Of(bot);
            var free = Summons.Of(bot, Group("imp-free"));
            var groups = new[] { "imp-max", "imp-refuse", "imp", "imp-free" }.Select(g => Summons.Count(bot, Group(g))).ToArray();
            Check(groups.SequenceEqual([2, 1, 1, 1]) && free.Count == 1, $"tracked per block (imp-max, imp-refuse, imp, imp-free): {string.Join(",", groups)}; all {string.Join(",", linked)}");
            Check(linked.Count > 0 && Summons.OwnerOf(linked[0]) == bot, "OwnerOf names the bot");

            // ---- the bot logs out (the game's own logout, sent by drive.py)
            Log.Info($"{Me}: leave now");
            var left = Stopwatch.StartNew();
            while (left.Elapsed.TotalSeconds < 90 && LabBots.All().Any(b => b.Id == found.Id && b.InGame)) await Steps(10);
            await Steps(30);
            Info($"bot gone after {left.Elapsed.TotalSeconds:F1} s: {!LabBots.All().Any(b => b.Id == found.Id && b.InGame)}");
            var stayed = linked.Except(free).Where(World.Exists).ToList();
            Check(stayed.Count == 0, $"every summon linked to the bot went when it left: {stayed.Count} of {linked.Count - free.Count} left in the world");
            Check(free.Count == 1 && World.Exists(free[0]), $"the summon that never goes with its caster is still there: {string.Join(",", free)}");
            Check(Summons.Count(bot) == 0, $"nothing is tracked for the bot any more: {Summons.Count(bot)}");
            foreach (var e in free) Spawn.Destroy(e);
        }
        catch (Exception e)
        {
            Check(false, $"threw: {e}");
        }
        finally
        {
            Log.Info($"{Me}: {_pass} passed, {_fail} failed");
            Log.Info($"{Me}: done");
        }
    }
}
