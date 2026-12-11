// SPDX-License-Identifier: MIT
// Lab only (0.2.0-dev.32.37, lane vfx-zone-fixes). Once a lab bot is in the world (dev32/out/vfx-zone-fixes/lab-run.sh sends one), this
// mod works next to it and prints "vfx-zone-test: PASS|FAIL|INFO ..." and "vfx-zone-test: done":
//  - a line zone (the More Spells author's Wall of Fire, 10 m by 2 m) spawns its VFX's carrier five times along its line, 2 m apart, on
//    the server; a ring whose VFX loops plays it again each time it ends, around its middle circle, and what plays at its end goes;
//  - a fireball's explosion on a Vukah (which has a head weak spot) raises one SpellEvents.OnImpact per creature per step, the part as
//    data (an eachPart handler sees the rest); EntityDamagedEvent's weak-spot events say IsWeakSpot and name the Vukah as RootTarget;
//  - a stun with diminishing returns lasts its time, then half within its window; one that elites shrug off comes off an elite at once
//    and holds a Vukah;
//  - a buff's name on the server is the game's ("Burning"), not "Buff 25e2886a".
using System.Diagnostics;
using Kiln;

namespace VfxZoneTest;

public sealed class VfxZoneTestMod : Mod
{
    private const string Me = "vfx-zone-test";
    private int _pass, _fail;
    private volatile int _tick;
    private volatile bool _done;
    private readonly List<EntityId> _spawned = [];
    private readonly List<(int Tick, ImpactSpawnEvent Spawn)> _spawns = [];
    private readonly List<(int Tick, EntityId Target, EntityId Part, bool Repeat, uint Impact)> _impacts = [], _everyPart = [];
    private readonly List<(EntityId Target, EntityId Root, bool WeakSpot, uint Impact, ulong Step)> _damaged = [];

    public override void OnLoad()
    {
        var fire = VfxRef.Game("VFX_Dummy_Impact");
        Blocks.Define("wall", new AbilityBlock
        {
            Name = "Wall of Fire",
            Delivery = new ZoneBlock { Shape = AreaShape.Line, Length = 10, Width = 2, Ahead = 2, Seconds = 4, Vfx = fire, Affects = AreaAffects.Friends, Effects = [new EffectBlock { Heal = 1 }] },
        });
        Blocks.Define("ring", new AbilityBlock
        {
            Name = "Ring of Light",
            Delivery = new ZoneBlock { Shape = AreaShape.Ring, Radius = 5, Inner = 3, Seconds = 4.5, TickEvery = 0.5, Vfx = fire with { Seconds = 1.5, Loop = true },
                Affects = AreaAffects.Friends, Effects = [new EffectBlock { Heal = 1 }] },
        });
        // a plain effect VFX (a carrier with no zone): what World.Exists says of a carrier, for the zone's to compare with
        Blocks.Define("flash", new AbilityBlock { Name = "Flash", Delivery = new SelfBlock { Effects = [new EffectBlock { On = EffectOn.Caster, Vfx = fire with { Seconds = 3 } }] } });
        Blocks.Define("daze", new StatusBlock { Name = "Daze", Seconds = 6, Controls = StatusControl.Stun, StunDiminish = new StunDiminish { Window = 60, Factor = 0.5 } });
        Blocks.Define("bash", new StatusBlock { Name = "Bash", Seconds = 6, Controls = StatusControl.Stun, StunImmune = StunImmunity.Elite });
        Events.On<ImpactNativeEvent>(e =>
        {
            if (e is ImpactSpawnEvent s) lock (_spawns) _spawns.Add((_tick, s));
        });
        Events.On<EntityDamagedEvent>(e =>
        {
            lock (_damaged) _damaged.Add((e.Target, e.RootTarget, e.IsWeakSpot, e.ImpactId, e.Step));
        }, EventPriority.Monitor);
        SpellEvents.OnImpact((ref SpellImpactEvent e) =>
        {
            if (e.Kind != SpellImpactKind.Hit) return;
            lock (_impacts) _impacts.Add((_tick, e.Target, e.Part, e.IsRepeat, (uint)e.Delivery.Value));
        });
        SpellEvents.OnImpact((ref SpellImpactEvent e) =>
        {
            if (e.Kind != SpellImpactKind.Hit) return;
            lock (_everyPart) _everyPart.Add((_tick, e.Target, e.Part, e.IsRepeat, (uint)e.Delivery.Value));
        }, eachPart: true);
        _ = Count();
        _ = Run();
    }

    // the tick an impact handler sees: moved on between steps, so a step's impacts share one
    private async Task Count()
    {
        while (!_done)
        {
            await Context.Scheduler.NextTick();
            _tick++;
        }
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

    private static double Flat(WorldPosition a, WorldPosition b) => Math.Sqrt((a.X - b.X) * (a.X - b.X) + (a.Z - b.Z) * (a.Z - b.Z));

    private async Task Run()
    {
        try
        {
            var sw = Stopwatch.StartNew();
            while (!Spawn.WorldRunning && sw.Elapsed.TotalSeconds < 300) await Steps(1);
            while ((Abilities.Status?.ProgramsTotal ?? 0) < 500 && sw.Elapsed.TotalSeconds < 360) await Steps(10);
            EntityId bot = EntityId.None;
            WorldPosition anchor = default;
            while (sw.Elapsed.TotalSeconds < 900)
            {
                var p = Players.All.FirstOrDefault();
                if (p is not null && World.Position(p.Entity) is { } at)
                {
                    bot = p.Entity;
                    anchor = at;
                    break;
                }
                await Steps(15);
            }
            if (bot.IsNone) { Check(false, "a lab bot joined (no player came within 15 minutes)"); return; }
            await Steps(120);   // the items load a few seconds into the world: the spell catalog with them
            Info($"anchor: player {bot} at {anchor}; dedicated server {Client.IsDedicatedServer}; catalog {Vfx.GameLayoutsSource}");
            TestNames();
            await TestFlash(bot);
            await TestWall(bot);
            await TestRing(bot);
            await TestWeakSpot(anchor, bot);
            await TestStuns(anchor, bot);
        }
        catch (Exception e)
        {
            Check(false, $"threw: {e}");
        }
        finally
        {
            foreach (var e in _spawned) try { if (Spawn.Exists(e)) Spawn.Destroy(e); } catch { }
            Info($"summary: {_pass} PASS, {_fail} FAIL");
            Log.Info($"{Me}: done");
            _done = true;
        }
    }

    private static WorldPosition Near(WorldPosition a, double dx, double dz) => new(a.X + dx, a.Y + 0.3, a.Z + dz);

    private async Task<EntityId> Make(string template, WorldPosition at)
    {
        var e = await Spawn.Entity(template, at, 0, new SpawnOptions { Tag = Me, Flags = SpawnFlags.Transient });
        _spawned.Add(e);
        await Steps(10);
        return e;
    }

    private bool Cast(EntityId bot, string block)
    {
        var id = Blocks.Find(block, Me)!.GameName;
        var r = Abilities.Cast(bot, id);
        if (!r.Ok) Info($"cast {id}: {r.Reason}");
        return r.Ok;
    }

    // ------------------------------------------------------------------------------------------- buff names ----------

    private void TestNames()
    {
        var burning = new BuffId(0x25e2886a);
        Check(burning.DisplayName == "Burning" && burning.DisplayNameSource is DisplayNameSource.Catalog or DisplayNameSource.Game,
            $"a buff's name on the server: {burning} is \"{burning.DisplayName}\" ({burning.DisplayNameSource})");
        var frost = new BuffId(0x02ef7ad5);
        Info($"{frost}: \"{frost.DisplayName}\" ({frost.DisplayNameSource}); unknown {new BuffId(0x99)}: \"{new BuffId(0x99).DisplayName}\"");
    }

    // ------------------------------------------------------------------------------------------- zone VFX ------------

    private List<(int Tick, ImpactSpawnEvent Spawn)> SpawnsOf(EntityId bot, int from)
    {
        lock (_spawns) return _spawns.Where(s => s.Tick >= from && s.Spawn.Impact.Root == bot && s.Spawn.Template != Guid.Empty).ToList();
    }

    private async Task TestFlash(EntityId bot)
    {
        var from = _tick;
        if (!Cast(bot, "flash")) { Info("flash not cast"); return; }
        await Steps(30);
        var seen = SpawnsOf(bot, from);
        Info($"flash: {seen.Count} spawn(s) {string.Join(", ", seen.Select(s => $"{s.Spawn.Spawned} {s.Spawn.TemplateName}"))}; alive 0.5 s in: {seen.Count(s => World.Exists(s.Spawn.Spawned))}");
        await Steps(4 * 60);
        Info($"flash: alive 4.5 s in: {seen.Count(s => World.Exists(s.Spawn.Spawned))}");
    }

    private async Task TestWall(EntityId bot)
    {
        var from = _tick;
        if (!Check(Cast(bot, "wall"), "the wall of fire is cast")) return;
        await Steps(30);
        var seen = SpawnsOf(bot, from);
        var at = seen.Select(s => s.Spawn.Position).ToList();
        Info($"wall: {seen.Count} spawn(s) of {string.Join(", ", seen.Select(s => s.Spawn.TemplateName ?? s.Spawn.Template.ToString()).Distinct())} at {string.Join("; ", at)}");
        Check(seen.Count == 5 && seen.Select(s => s.Spawn.Template).Distinct().Count() == 1, $"a 10 m line's VFX is five carriers of one template ({seen.Count})");
        if (at.Count == 5)
        {
            var gaps = at.Zip(at.Skip(1), Flat).ToList();
            var line = Flat(at[0], at[4]);
            Check(gaps.All(g => Math.Abs(g - 2) < 0.3) && Math.Abs(line - 8) < 0.5,
                $"they stand along the line, 2 m apart, 8 m from first to last: gaps {string.Join(", ", gaps.Select(g => g.ToString("F2")))}, span {line:F2}");
            var alive = seen.Count(s => World.Exists(s.Spawn.Spawned));
            Info($"carriers alive 0.5 s in: {alive} of 5 (ids {string.Join(", ", seen.Select(s => s.Spawn.Spawned))})");
            await Steps(2 * 60);
            Info($"carriers alive 2.5 s in: {seen.Count(s => World.Exists(s.Spawn.Spawned))} of 5");
        }
        await Steps(2 * 60);
        var left = seen.Count(s => World.Exists(s.Spawn.Spawned));
        Check(left == 0, $"the carriers go with the zone (4 s): {left} left");
    }

    private async Task TestRing(EntityId bot)
    {
        var from = _tick;
        var start = World.Position(bot);
        if (!Check(Cast(bot, "ring"), "the ring of light is cast")) return;
        await Steps(2);
        var first = SpawnsOf(bot, from);
        var middle = first.Count > 0 ? first.Select(s => s.Spawn.Position).Aggregate((a, b) => new WorldPosition(a.X + b.X, a.Y + b.Y, a.Z + b.Z)) : default;
        if (first.Count > 0) middle = new WorldPosition(middle.X / first.Count, middle.Y / first.Count, middle.Z / first.Count);
        Info($"ring: {first.Count} at once, middle {middle} (bot at {start}), radii {string.Join(", ", first.Select(s => Flat(s.Spawn.Position, middle).ToString("F2")))}");
        // its middle circle (4 m) 2 m apart (its width): 13 copies of a VFX with no radius of its own
        Check(first.Count == 13 && first.All(s => Math.Abs(Flat(s.Spawn.Position, middle) - 4) < 0.3),
            $"a ring 3 to 5 m shows its VFX around its 4 m circle, its width apart: {first.Count} copies");
        await Steps(5 * 60);
        var all = SpawnsOf(bot, from);
        var plays = all.GroupBy(s => s.Tick / 15).Select(g => g.Count()).ToList();
        Info($"ring: {all.Count} spawns in all, by quarter second {string.Join(",", plays)}");
        Check(all.Count == first.Count * 3, $"a 1.5 s VFX looping on a 4.5 s zone plays three times (0, 1.5, 3 s): {all.Count} spawns of {first.Count} copies");
        var left = all.Count(s => World.Exists(s.Spawn.Spawned));
        Check(left == 0, $"what still played when the ring ended went with it: {left} left");
    }

    // ------------------------------------------------------------------------------------------- weak spots ----------

    // ImpactItemConfig {usedItem, ammunitionItem, perk} with the staff and the spell, by the build's reflection
    private static SpawnComponent ItemConfig(ItemId staff, ItemId spell)
    {
        var t = GameTypes.Find("keen::ecs::ImpactItemConfig")!;
        var id = GameTypes.Find("keen::ItemInstanceInfo")!.Field("itemId")!.Value.Offset;
        var b = new byte[t.Size];
        BitConverter.TryWriteBytes(b.AsSpan(t.Field("usedItem")!.Value.Offset + id), staff.Value);
        BitConverter.TryWriteBytes(b.AsSpan(t.Field("ammunitionItem")!.Value.Offset + id), spell.Value);
        return SpawnComponent.Of("ImpactItemConfig", b);
    }

    private async Task TestWeakSpot(WorldPosition anchor, EntityId bot)
    {
        var fireball = Items.Lookup("Ammo_T1_Spell_Fire_Ball_lvl10")?.Id ?? ItemId.None;
        var staff = Items.Lookup("Weapon_T1_2H_Staff_01")?.Id ?? ItemId.None;
        if (!Check(SpellEvents.IsSpell(fireball), $"the fireball is a spell ({fireball})")) return;
        var vukah = await Make("Enemy_Vukah_Melee", Near(anchor, 6, 0));
        await Steps(20);
        var at = World.Position(vukah)!.Value;
        lock (_impacts) _impacts.Clear();
        lock (_everyPart) _everyPart.Clear();
        lock (_damaged) _damaged.Clear();
        // three blasts at the Vukah's head height: each touches the body and, near enough, the weak spot on its head
        for (var i = 0; i < 3; i++)
        {
            await Abilities.RunImpact("Explosion_Player_Spell_Fireball_1", at with { Y = at.Y + 1.4 }, new ImpactOptions { Root = bot, Components = [ItemConfig(staff, fireball)] });
            await Steps(45);
        }
        List<(int Tick, EntityId Target, EntityId Part, bool Repeat, uint Impact)> mine, every;
        lock (_impacts) mine = _impacts.Where(x => x.Target == vukah).ToList();
        lock (_everyPart) every = _everyPart.Where(x => x.Target == vukah).ToList();
        Info($"impacts on the Vukah: {mine.Count} reported ({mine.Count(x => !x.Part.IsNone)} with a part), {every.Count} with each part ({every.Count(x => x.Repeat)} repeats); " +
             $"parts {string.Join(", ", every.Select(x => x.Part).Where(p => !p.IsNone).Distinct())}");
        Check(mine.Count >= 1 && mine.GroupBy(x => (x.Tick, x.Impact)).All(g => g.Count() == 1),
            $"one impact per creature per hit: {mine.Count} on the Vukah in {mine.Select(x => (x.Tick, x.Impact)).Distinct().Count()} hits");
        Check(mine.All(x => !x.Repeat) && every.Count >= mine.Count && every.All(x => x.Target == vukah),
            "the reported ones are firsts; an eachPart handler sees every part, each on the Vukah");
        List<(EntityId Target, EntityId Root, bool WeakSpot, uint Impact, ulong Step)> hurt;
        lock (_damaged) hurt = _damaged.Where(x => x.Root == vukah || x.Target == vukah).ToList();
        Info($"damaged events: {hurt.Count} ({hurt.Count(x => x.WeakSpot)} weak spot's, roots {string.Join(", ", hurt.Select(x => x.Root).Distinct())})");
        Check(hurt.Count > 0 && hurt.All(x => x.WeakSpot == (x.Target != vukah)) && hurt.Where(x => !x.WeakSpot).GroupBy(x => (x.Impact, x.Step)).All(g => g.Count() == 1),
            "EntityDamagedEvent: a weak spot's own event says IsWeakSpot and names the Vukah; without them one event per hit");
    }

    // ------------------------------------------------------------------------------------------- stuns ---------------

    private async Task<double> HeldFor(EntityId e, BlockHandle status, double atMost)
    {
        var clock = Stopwatch.StartNew();
        while (clock.Elapsed.TotalSeconds < 3 && Blocks.StatusOn(e, status) == null) await Steps(2);
        clock.Restart();
        while (clock.Elapsed.TotalSeconds < atMost && Blocks.StatusOn(e, status) != null) await Steps(2);
        return clock.Elapsed.TotalSeconds;
    }

    private async Task TestStuns(WorldPosition anchor, EntityId bot)
    {
        var daze = Blocks.Find("daze", Me)!;
        var bash = Blocks.Find("bash", Me)!;
        var vukah = await Make("Enemy_Vukah_Melee", Near(anchor, -6, 3));
        await Abilities.ApplyBuff(vukah, daze.Guid, source: bot);
        var first = await HeldFor(vukah, daze, 10);
        await Abilities.ApplyBuff(vukah, daze.Guid, source: bot);
        var second = await HeldFor(vukah, daze, 10);
        Info($"daze on a Vukah: {first:F1} s, then {second:F1} s");
        Check(first is > 5 and < 7.5 && second is > 2 and < 4.5, $"a stun with diminishing returns: its 6 s, then half within its window ({first:F1} s, {second:F1} s)");

        var elite = EntityId.None;
        string? eliteName = null;
        foreach (var name in new[] { "Enemy_Skeleton_Elite_Melee01_Dungeon", "Enemy_Scavenger_Melee_Elite", "Enemy_Skeleton_Melee_Elite" })
        {
            if (Creatures.Template(name) is null) continue;
            try { elite = await Make(name, Near(anchor, -6, -3)); eliteName = name; break; }
            catch (Exception e) { Info($"{name}: {e.Message}"); }
        }
        if (!Check(!elite.IsNone, $"an elite to stun ({eliteName})")) return;
        await Abilities.ApplyBuff(elite, bash.Guid, source: bot);
        await Steps(20);
        Check(Blocks.StatusOn(elite, bash) == null && !Abilities.BuffsOf(elite).Any(b => b.Is(bash.Guid)),
            $"an elite shrugs off a stun that elites do: no hold, and the status is off ({Blocks.StatusOn(elite, bash)})");
        var grunt = await Make("Enemy_Vukah_Melee", Near(anchor, -6, 6));
        await Abilities.ApplyBuff(grunt, bash.Guid, source: bot);
        await Steps(30);
        Check(Blocks.StatusOn(grunt, bash) != null, $"the same stun holds a Vukah: {Blocks.StatusOn(grunt, bash)}");
    }
}
