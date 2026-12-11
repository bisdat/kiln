// SPDX-License-Identifier: MIT
// Lab only (0.2.0-dev.32.37, More Spells lane F). Once a lab bot is in the world (run.sh sends one), this mod prints
// "combat-status-test: PASS|FAIL|INFO ..." and "combat-status-test: done":
//  - attack kinds: EntityDamagedEvent.Attacks of the game's own explosions made for the bot on a Vukah (Explosions.Explode,
//    the vanilla carrier: its AttackCategoryMask is the template's; the Fireball's is [Magic, AoE]), each look logged; a
//    Vukah's swing at the bot (Melee) and a Scavenger crossbowman's shot (Ranged) when they attack it (a lab bot has no game
//    client: creatures may never attack it, then INFO, not a result);
//  - a status's onHitDealt: the next magic hit the bot deals (the fireball again) runs the status's effect once on what it
//    hit, then the status is taken off (consume), and a later hit runs nothing;
//  - Abilities.RemoveBuffsTagged(bot, BuffTag.Poison) takes Poisoned off and leaves the Frost Slow on;
//  - healing received: a Combat.Heal of 20 on the bot with a +100% share (half from Combat.AddHealingReceived, half from a
//    status block's healing-received while the bot has it: Kiln's mod attribute kiln:healing-received, granted by the game's
//    own applyAttributeValue and taken back by its revert) heals 40, and 20 again without them.
using System.Diagnostics;
using Kiln;

namespace CombatStatusTest;

public sealed class CombatStatusTestMod : Mod
{
    private const uint Poisoned = 0x5f425faf, FrostSlow = 0x5f5d2f5c;
    private int _pass, _fail;
    private readonly List<EntityDamagedEvent> _damaged = [];
    private readonly List<EntityId> _spawned = [];
    private BlockHandle<StatusBlock>? _empower, _blessed;

    public override void OnLoad()
    {
        // onHitDealt: the next hit dealt runs a fire hit of 7 on what was hit, then the status goes
        _empower = Blocks.Define("empower", new StatusBlock
        {
            Name = "Empower", Kind = StatusKind.Buff, Seconds = 120, Tags = ["arcane"],
            OnHitDealt = new HitsDealtBlock { Hits = 1, Consume = true, Attacks = AttackCategories.Magic, Effects = [new EffectBlock { Damage = Damage.Fire(7) }] },
        });
        _blessed = Blocks.Define("blessed", new StatusBlock
        {
            Name = "Blessed", Kind = StatusKind.Buff, Seconds = 120,
            Modifies = new Dictionary<Stat, double> { [Stat.HealingReceived] = 0.5 },
        });
        Events.On<EntityDamagedEvent>(e =>
        {
            lock (_damaged) _damaged.Add(e);
        }, EventPriority.Monitor);
        _ = Run();
    }

    private void Info(string s) => Log.Info("combat-status-test: INFO " + s);
    private void Check(bool ok, string what)
    {
        if (ok) _pass++; else _fail++;
        Log.Info($"combat-status-test: {(ok ? "PASS" : "FAIL")} {what}");
    }

    private async Task Steps(int n)
    {
        for (var i = 0; i < n; i++) await Context.Scheduler.NextTick();
    }

    private List<EntityDamagedEvent> Hits(Func<EntityDamagedEvent, bool> which)
    {
        lock (_damaged) return _damaged.Where(which).ToList();
    }

    private async Task<EntityDamagedEvent?> WaitHit(Func<EntityDamagedEvent, bool> which, int seconds)
    {
        var sw = Stopwatch.StartNew();
        while (sw.Elapsed.TotalSeconds < seconds)
        {
            if (Hits(which).FirstOrDefault() is { } e) return e;
            await Steps(6);
        }
        return null;
    }

    private async Task<EntityId> Enemy(string template, WorldPosition at)
    {
        var e = await Spawn.Entity(template, at, 0, new SpawnOptions { Tag = "combat-status-test", Flags = SpawnFlags.Transient });
        _spawned.Add(e);
        return e;
    }

    private void Gone(EntityId e)
    {
        try { if (Spawn.Exists(e)) Spawn.Destroy(e); } catch { }
    }

    private void TopUp(EntityId bot)
    {
        if (Combat.GetHealth(bot) is { } h && h.Max > 0) Combat.SetHealth(bot, h.Max);
    }

    private async Task Run()
    {
        try
        {
            var sw = Stopwatch.StartNew();
            while (!Spawn.WorldRunning && sw.Elapsed.TotalSeconds < 300) await Steps(1);
            EntityId bot = EntityId.None;
            WorldPosition at = default;
            while (sw.Elapsed.TotalSeconds < 900)
            {
                var p = Players.All.FirstOrDefault();
                if (p is not null && World.Position(p.Entity) is { } pos)
                {
                    bot = p.Entity;
                    at = pos;
                    break;
                }
                await Steps(15);
            }
            if (bot.IsNone) { Check(false, "a lab bot joined (no player came within 15 minutes)"); return; }
            Info($"bot {bot} at {at}, health {Combat.GetHealth(bot)}; empower {_empower?.Guid} blessed {_blessed?.Guid}");
            await Steps(120);
            await TestMelee(bot, at);
            await TestRanged(bot, at);
            var target = await TestMagic(bot, at);
            await TestHitDealt(bot, target);
            await TestCleanse(bot);
            await TestHealing(bot);
        }
        catch (Exception e)
        {
            Check(false, $"threw: {e}");
        }
        finally
        {
            foreach (var e in _spawned) Gone(e);
            Info($"summary: {_pass} PASS, {_fail} FAIL");
            Log.Info("combat-status-test: done");
        }
    }

    private async Task TestMelee(EntityId bot, WorldPosition at)
    {
        TopUp(bot);
        var vukah = await Enemy("Enemy_Vukah_Melee", new WorldPosition(at.X + 2, at.Y + 0.5, at.Z));
        var hit = await WaitHit(e => e.Attacker == vukah && e.Target == bot && e.Amount > 0, 60);
        Info($"melee: {(hit is null ? "no swing at the bot in 60 s (no game client)" : $"{hit.Amount} with AttackCategory {hit.AttackCategory} = {hit.Attacks}")}");
        if (hit is not null)
            Check(hit.Attacks.HasFlag(AttackCategories.Melee) && (hit.Attacks & (AttackCategories.Ranged | AttackCategories.Magic)) == 0,
                $"a Vukah's swing at the bot is a Melee hit on EntityDamagedEvent ({hit.Attacks.ToString()})");
        Gone(vukah);
        TopUp(bot);
    }

    private async Task TestRanged(EntityId bot, WorldPosition at)
    {
        var archer = await Enemy("Enemy_Scavenger_Ranger_Crossbow02", new WorldPosition(at.X + 10, at.Y + 0.5, at.Z));
        var hit = await WaitHit(e => e.Attacker == archer && e.Target == bot && e.Amount > 0, 60);
        Info($"ranged: {(hit is null ? "no shot at the bot in 60 s (no game client)" : $"{hit.Amount} with AttackCategory {hit.AttackCategory} = {hit.Attacks}")}");
        if (hit is not null)
            Check(hit.Attacks.HasFlag(AttackCategories.Ranged), $"a Scavenger crossbowman's shot at the bot is a Ranged hit ({hit.Attacks.ToString()})");
        Gone(archer);
        TopUp(bot);
    }

    private async Task<EntityId> TestMagic(EntityId bot, WorldPosition at)
    {
        var spot = new WorldPosition(at.X + 6, at.Y + 0.5, at.Z);
        var target = await Enemy("Enemy_Vukah_Melee", spot);
        await Steps(10);
        foreach (var look in new[] { ExplosionLook.Tnt, ExplosionLook.IceBolt, ExplosionLook.Meteor, ExplosionLook.Fireball })
        {
            var since = Hits(_ => true).Count;
            var r = await Blast(bot, target, look);
            await Steps(15);
            List<EntityDamagedEvent> got;
            lock (_damaged) got = _damaged.Skip(since).Where(e => e.Target == target && e.Amount > 0).ToList();
            Info($"{look}: {r.Path} via {r.Carrier}: {string.Join(", ", got.Select(e => $"{e.Amount} by {e.Attacker} {e.AttackCategory} = {e.Attacks.ToString()}"))}");
            if (look == ExplosionLook.Fireball)
                Check(got.Count > 0 && got.All(e => e.Attacker == bot && e.Attacks.HasFlag(AttackCategories.Magic)),
                    $"the game's Fireball explosion made for the bot is a Magic hit by the bot on EntityDamagedEvent ({string.Join(", ", got.Select(e => e.Attacks.ToString()))})");
            if (Combat.GetHealth(target) is { } h && h.Max > 0) Combat.SetHealth(target, h.Max);
        }
        return target;
    }

    private async Task TestHitDealt(EntityId bot, EntityId target)
    {
        if (_empower is null || !World.Exists(target)) { Check(false, "onHitDealt: no status or no target"); return; }
        var buff = BuffId.Of(_empower.Guid);
        Check(BuffTags.Has(buff, new BuffTag("arcane")), "a status block's tags are its buff's (BuffTags.Of)");
        // the earlier blasts' burns tick on as the bot's hits: wait until the bot deals none for 3 s, or one would use the status
        var quiet = Stopwatch.StartNew();
        for (var last = Hits(e => e.Attacker == bot).Count; quiet.Elapsed.TotalSeconds < 60;)
        {
            await Steps(90);
            var now = Hits(e => e.Attacker == bot).Count;
            if (now == last) break;
            Info($"the bot still deals hits: {string.Join(", ", Hits(e => e.Attacker == bot).Skip(last).Select(e => $"{e.Amount} {e.Attacks} on {e.Target}"))}");
            last = now;
        }
        await Abilities.ApplyBuff(bot, _empower.Guid);
        await Steps(6);
        Check(Abilities.BuffsOf(bot).Any(b => b.Id == buff.Value), "the bot has Empower");
        var since = Hits(_ => true).Count;
        await Blast(bot, target, ExplosionLook.Fireball);
        await Steps(30);
        List<EntityDamagedEvent> after;
        lock (_damaged) after = _damaged.Skip(since).Where(e => e.Target == target).ToList();
        var effect = after.Where(e => e.Attacks.HasFlag(AttackCategories.Other)).ToList();
        Info($"onHitDealt: hits on the target after the cast: {string.Join(", ", after.Select(e => $"{e.Amount} {e.Attacks} by {e.Attacker}"))}");
        Check(effect.Count == 1 && effect[0].Attacker == bot, $"onHitDealt ran its effect once on what the bot hit, with the bot as caster ({effect.Count} effect hit(s))");
        Check(!Abilities.BuffsOf(bot).Any(b => b.Id == buff.Value), "consume: Empower is gone after its one hit");
        since = Hits(_ => true).Count;
        await Blast(bot, target, ExplosionLook.Fireball);
        await Steps(30);
        lock (_damaged) after = _damaged.Skip(since).Where(e => e.Target == target).ToList();
        Check(after.Count > 0 && !after.Any(e => e.Attacks.HasFlag(AttackCategories.Other)), $"a later hit without the status runs nothing ({after.Count} hit(s), none the effect's)");
    }

    // A game explosion on the target, the bot its owner: its hits are the bot's, with the template's own attack kinds.
    private static async Task<ExplosionResult> Blast(EntityId bot, EntityId target, ExplosionLook look)
    {
        var at = World.Position(target) ?? throw new InvalidOperationException("the target is gone");
        return await Explosions.Explode(new WorldPosition(at.X, at.Y + 0.5, at.Z),
            new ExplosionSpec { Radius = 2.5f, Damage = new DamageSetup { Fire = 15 }, Look = look, Owner = bot, Terrain = null });
    }

    private async Task TestCleanse(EntityId bot)
    {
        await Abilities.ApplyBuffById(bot, Poisoned, TimeSpan.FromSeconds(60));
        await Abilities.ApplyBuffById(bot, FrostSlow, TimeSpan.FromSeconds(60));
        await Steps(6);
        var had = Abilities.BuffsOf(bot);
        Info($"before: {string.Join(", ", had.Select(b => $"{b.DisplayName} [{string.Join(" ", b.Tags)}]"))}");
        Check(had.Any(b => b.Id == Poisoned && b.Has(BuffTag.Poison)), "the bot has Poisoned, tagged poison");
        var r = await Abilities.RemoveBuffsTagged(bot, BuffTag.Poison);
        await Steps(6);
        var now = Abilities.BuffsOf(bot);
        Info($"RemoveBuffsTagged: {string.Join("; ", r)}; after: {string.Join(", ", now.Select(b => b.DisplayName))}");
        Check(r.Any(x => x.Ok && x.Buff == Poisoned) && !now.Any(b => b.Id == Poisoned), "RemoveBuffsTagged(poison) took Poisoned off");
        Check(now.Any(b => b.Id == FrostSlow), "and left the Frost Slow (frost, slow) on");
        await Abilities.RemoveBuff(bot, FrostSlow);
    }

    private async Task TestHealing(EntityId bot)
    {
        if (_blessed is null) { Check(false, "healing: no status"); return; }
        var max = Combat.GetHealth(bot)?.Max ?? 0;
        if (max < 100) { Check(false, $"healing: the bot's maximum health is {max}"); return; }
        using (Combat.AddHealingReceived(bot, 0.5))
        {
            await Abilities.ApplyBuff(bot, _blessed.Guid);
            await Steps(6);
            Info($"multiplier {Combat.HealingReceivedOf(bot)}");
            Check(Math.Abs(Attributes.HealingReceived.Get(bot) - 0.5) < 1e-6, $"the status granted kiln:healing-received through the game's apply ({Attributes.HealingReceived.Get(bot)})");
            Check(Math.Abs(Combat.HealingReceivedOf(bot) - 2.0) < 1e-6, $"HealingReceivedOf: 1 + 0.5 (code) + 0.5 (status) = {Combat.HealingReceivedOf(bot)}");
            Combat.SetHealth(bot, max / 2);
            var healed = Combat.Heal(bot, 20);
            var h = Combat.GetHealth(bot)?.Current;
            Info($"heal 20 with the shares: healed {healed}, health {max / 2} -> {h}");
            Check(h == max / 2 + 40, $"a heal of 20 healed 40 ({h - max / 2})");
            await Abilities.RemoveBuff(bot, BuffId.Of(_blessed.Guid));
        }
        await Steps(6);
        Check(Math.Abs(Attributes.HealingReceived.Get(bot)) < 1e-6, $"its end took the attribute back through the game's revert ({Attributes.HealingReceived.Get(bot)})");
        Combat.SetHealth(bot, max / 2);
        Combat.Heal(bot, 20);
        var plain = Combat.GetHealth(bot)?.Current;
        Check(plain == max / 2 + 20, $"without them a heal of 20 heals 20 ({plain - max / 2}); multiplier {Combat.HealingReceivedOf(bot)}");
        TopUp(bot);
    }
}
