// SPDX-License-Identifier: MIT
// Lab only (0.2.0-dev.32.37). Once a lab bot is in the world (mods/tests/spell-events-test/run.sh sends one), this mod
// works on open ground 30 to 60 m from it and prints "spell-events-test: PASS|FAIL|INFO ..." and "spell-events-test: done":
//  - SpellEvents' links resolve and go in on this build (start/ready at the ranged weapon state machine, SpawnImpact
//    releases, Combat.OnRelease, the impact attachments);
//  - a fireball's explosion made for the bot (its spell item in the impact's ImpactItemConfig, the bot its root) raises a
//    Hit per Vukah with the right caster, spell, target and place, Apply() reports it landed, and the Vukah is hurt;
//  - the same blast with the Vukah's hits cancelled leaves it unhurt;
//  - a blizzard zone raises many impacts on one Vukah (one cast, many hits);
//  - a fireball projectile falling onto open ground raises Landed near the ground;
//  - a skeleton mage casting at the bot raises creature (IsNpc) Magic impacts; cancelled, the bot keeps its health; its
//    releases are logged with their items (whether a creature's cast carries a spell item; INFO: a lab bot draws no aggro);
//  - a creature's Magic hit made directly (the skeleton mage's ice bolt explosion with a Vukah as root) is a creature impact,
//    and cancelled it does nothing; a channel spell's SpawnImpact release played on the bot reaches the native link;
//  - a release's direction and speed (the same spawn path a staff spell's projectile takes): the Black Knight's fog slash
//    played on the bot (its projectile launches at its event's own velocity, no item needed), once as the game aims it and
//    once turned straight up at twice the speed (it climbs, faster than the first flies); a refused release with refund
//    waives its shooter's payments (the refund link is in; the attack pays nothing here, so no payment is skipped).
// A lab bot has no input for a staff's charge (the game's ranged controls read a real client's input), so start, ready and
// a player's own release are proven by the host and sigdb tests; here only their links' installation is.
using System.Diagnostics;
using System.Numerics;
using Kiln;

namespace SpellEventsTest;

public sealed class SpellEventsTestMod : Mod
{
    private int _pass, _fail;
    private readonly List<(EntityId Target, EntityId Attacker, EntityId Source, int Amount)> _hurts = [];
    private readonly List<Seen> _impacts = [];
    private readonly List<string> _releases = [];
    private readonly List<IDisposable> _handles = [];
    private readonly List<EntityId> _spawned = [];
    // what OnImpact does now: 0 observe, 1 apply, 2 cancel hits on _cancelTarget, 3 cancel creatures' impacts
    private volatile int _mode;
    private EntityId _cancelTarget;

    private sealed record Seen(SpellImpactKind Kind, EntityId Caster, EntityId Target, uint Spell, bool Npc, WorldPosition At,
        bool Canceled, SpellImpactOutcome? Outcome, string Name, uint AttackMask);

    public override void OnLoad()
    {
        Events.On<EntityHurtEvent>(e =>
        {
            lock (_hurts) _hurts.Add((e.Target, e.Attacker, e.Source, e.Amount));
        }, EventPriority.Monitor);
        _ = Run();
    }

    private void Info(string s) => Log.Info("spell-events-test: INFO " + s);
    private void Check(bool ok, string what)
    {
        if (ok) _pass++; else _fail++;
        Log.Info($"spell-events-test: {(ok ? "PASS" : "FAIL")} {what}");
    }

    private async Task Steps(int n)
    {
        for (var i = 0; i < n; i++) await Context.Scheduler.NextTick();
    }

    private void OnImpact(ref SpellImpactEvent e)
    {
        SpellImpactOutcome? outcome = null;
        if (_mode == 2 && e.Target == _cancelTarget) e.Cancel();
        else if (_mode == 3 && e.IsNpc) e.Cancel();
        else if (_mode == 1 && e.Kind != SpellImpactKind.Landed) outcome = e.Apply();
        var seen = new Seen(e.Kind, e.Caster, e.Target, e.Spell.Value, e.IsNpc, e.Position, e.IsCanceled, outcome, e.SpellName, e.AttackCategoryMask);
        lock (_impacts) _impacts.Add(seen);
    }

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
                if (Players.All.FirstOrDefault() is { } p && World.Position(p.Entity) is { } at)
                {
                    bot = p.Entity;
                    anchor = at;
                    break;
                }
                await Steps(15);
            }
            if (bot.IsNone) { Check(false, "a lab bot joined (no player came within 15 minutes)"); return; }
            await Steps(120);  // the items load a few seconds into the world: the spell catalog with them
            Info($"anchor: bot {bot} at {anchor}");
            await TestLinks();
            var fireball = Items.Lookup("Ammo_T1_Spell_Fire_Ball_lvl10")?.Id ?? ItemId.None;
            var blizzard = Items.Lookup("Ammo_T2_Spell_Ice_Blizzard_lvl15")?.Id ?? ItemId.None;
            var staff = Items.Lookup("Weapon_T1_2H_Staff_01")?.Id ?? ItemId.None;
            Info($"items: fireball {fireball} (spell: {SpellEvents.IsSpell(fireball)}), blizzard {blizzard}, staff {staff} (spell: {SpellEvents.IsSpell(staff)})");
            Check(SpellEvents.IsSpell(fireball) && SpellEvents.IsSpell(blizzard) && !SpellEvents.IsSpell(staff),
                "the spell catalog: the game's Spell-slot items are spells, a staff is not");
            var sites = await Sites(anchor, 4);
            if (sites.Count < 4) { Check(false, $"open ground: {sites.Count} of 4 sites"); return; }
            await TestHit(sites[0], bot, fireball, staff);
            await TestCancel(sites[1], bot, fireball, staff);
            await TestMany(sites[2], bot, blizzard, staff);
            // next to the bot: the server keeps the terrain's collision only around players (labs 3 and 4: a bolt 35 m away
            // fell through the ground with no collision)
            var near = World.Position(bot) is { } bp ? await Surface(bp.X + 4, bp.Z, bp.Y) ?? sites[3] : sites[3];
            await TestLanded(near, bot, fireball, staff);
            await TestImpactRelease(bot);
            await TestNpcDirect(sites[0], bot);
            await TestSteer(bot);
            await TestNpc(anchor, bot);
            var s = SpellEvents.Status;
            Info($"status: {s}");
        }
        catch (Exception e)
        {
            Check(false, $"threw: {e}");
        }
        finally
        {
            foreach (var h in _handles) try { h.Dispose(); } catch { }
            foreach (var e in _spawned) try { if (Spawn.Exists(e)) Spawn.Destroy(e); } catch { }
            Info($"summary: {_pass} PASS, {_fail} FAIL");
            Log.Info("spell-events-test: done");
        }
    }

    private async Task TestLinks()
    {
        var starts = 0;
        _handles.Add(SpellEvents.OnCastStart((ref SpellCastStartEvent e) => Interlocked.Increment(ref starts)));
        _handles.Add(SpellEvents.OnCastReady((ref SpellCastReadyEvent e) => { }));
        _handles.Add(SpellEvents.OnCast((ref SpellCastEvent e) =>
        {
            var line = $"{e.Caster} npc {e.IsNpc} {e.SpellName} {e.Kind} x{e.Count} seq 0x{e.SequenceId:x8} #{e.EventIndex} mode '{e.SpawnMode}'";
            lock (_releases) _releases.Add(line);
        }));
        _handles.Add(SpellEvents.OnImpact(OnImpact));
        // what creatures release, spell or not: whether their casts carry a spell item (Combat.OnRelease sees every shot)
        _handles.Add(Combat.OnRelease((ref ReleaseEvent e) =>
        {
            if (e.Shooter.IsPlayer) return;
            var line = $"creature {e.Shooter} release weapon {e.Weapon} ammo {e.Ammo} own {e.IsOwnProjectile} seq 0x{e.SequenceId:x8}";
            lock (_releases) if (_releases.Count < 200) _releases.Add(line);
        }));
        await Steps(5);
        var s = SpellEvents.Status;
        Info($"status after subscribing: {s}");
        Check(s.CastPhases && s.ImpactReleases && s.ProjectileReleases && s.Impacts && s.Refunds && s.Detail.Length == 0,
            $"every link resolved and went in on this build, refunds too (detail '{s.Detail}')");
    }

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

    // keen::ecs::LastTransform {transform: WorldTransform {position 32.32, orientation, scale}, velocity} at a point, by reflection
    private static SpawnComponent LastTransform(WorldPosition at, byte[] velocity)
    {
        var lt = GameTypes.Find("keen::ecs::LastTransform")!;
        var wt = GameTypes.Find("keen::WorldTransform")!;
        var b = new byte[lt.Size];
        var t = lt.Field("transform")!.Value.Offset;
        var pos = t + wt.Field("position")!.Value.Offset;
        BitConverter.TryWriteBytes(b.AsSpan(pos), (long)(at.X * 4294967296.0));
        BitConverter.TryWriteBytes(b.AsSpan(pos + 8), (long)(at.Y * 4294967296.0));
        BitConverter.TryWriteBytes(b.AsSpan(pos + 16), (long)(at.Z * 4294967296.0));
        var rot = t + wt.Field("orientation")!.Value.Offset;
        BitConverter.TryWriteBytes(b.AsSpan(rot + 12), 1f);
        var scale = t + wt.Field("scale")!.Value.Offset;
        for (var i = 0; i < 3; i++) BitConverter.TryWriteBytes(b.AsSpan(scale + 4 * i), 1f);
        velocity.CopyTo(b.AsSpan(lt.Field("velocity")!.Value.Offset));
        return SpawnComponent.Of("LastTransform", b);
    }

    private Seen[] Impacts(Func<Seen, bool> pick)
    {
        lock (_impacts) return _impacts.Where(pick).ToArray();
    }

    private int HurtCount(EntityId target)
    {
        lock (_hurts) return _hurts.Count(h => h.Target == target);
    }

    private async Task TestHit(WorldPosition s, EntityId bot, ItemId fireball, ItemId staff)
    {
        _mode = 1;
        var v = await Vukah(s with { Y = s.Y + 0.3 });
        await Steps(10);
        var boom = await Abilities.RunImpact("Explosion_Player_Spell_Fireball_1", s with { Y = s.Y + 0.5 },
            new ImpactOptions { Root = bot, Components = [ItemConfig(staff, fireball)] });
        await Steps(60);
        var hits = Impacts(x => x.Target == v && x.Kind == SpellImpactKind.Hit);
        foreach (var h in hits.Take(3)) Info($"hit: {h}");
        Check(hits.Length > 0, $"the fireball's explosion raised a Hit on the Vukah ({hits.Length})");
        if (hits.Length > 0)
        {
            var h = hits[0];
            Check(h.Caster == bot && h.Spell == fireball.Value && !h.Npc, $"the hit's caster is the bot and its spell the fireball ({h.Caster}, {h.Name})");
            Check(h.At.DistanceTo(s) < 4, $"the hit is at the Vukah ({h.At}, {h.At.DistanceTo(s):F2} m from the blast)");
            Check(h.Outcome is { Ran: true, Landed: true }, $"Apply() ran the hit and it landed ({h.Outcome})");
        }
        Check(HurtCount(v) > 0, $"the Vukah was hurt ({HurtCount(v)} hurt events, health {Combat.GetHealth(v)})");
        _mode = 0;
        _ = boom;
    }

    private async Task TestCancel(WorldPosition s, EntityId bot, ItemId fireball, ItemId staff)
    {
        var v = await Vukah(s with { Y = s.Y + 0.3 });
        await Steps(10);
        var before = Combat.GetHealth(v);
        _cancelTarget = v;
        _mode = 2;
        await Abilities.RunImpact("Explosion_Player_Spell_Fireball_1", s with { Y = s.Y + 0.5 },
            new ImpactOptions { Root = bot, Components = [ItemConfig(staff, fireball)] });
        await Steps(60);
        _mode = 0;
        var seen = Impacts(x => x.Target == v);
        Check(seen.Length > 0 && seen.All(x => x.Canceled), $"the Vukah's hits were seen and cancelled ({seen.Length})");
        Check(HurtCount(v) == 0 && Combat.GetHealth(v) == before, $"a cancelled hit does nothing: {HurtCount(v)} hurt events, health {before} -> {Combat.GetHealth(v)}");
    }

    private async Task TestMany(WorldPosition s, EntityId bot, ItemId blizzard, ItemId staff)
    {
        var v = await Vukah(s with { Y = s.Y + 0.3 });
        await Steps(10);
        var n0 = Impacts(x => x.Target == v).Length;
        await Abilities.RunImpact("Zone_Spell_Blizzard_1", s with { Y = s.Y + 0.5 },
            new ImpactOptions { Root = bot, Components = [ItemConfig(staff, blizzard)] });
        await Steps(8 * 60);
        var seen = Impacts(x => x.Target == v).Skip(n0).ToArray();
        Info($"blizzard on the Vukah: {seen.Length} impacts: {string.Join(", ", seen.GroupBy(x => x.Kind).Select(g => $"{g.Key} {g.Count()}"))}");
        Check(seen.Length >= 2, $"one zone cast makes many impacts on one target ({seen.Length} in 8 s)");
    }

    private async Task TestLanded(WorldPosition s, EntityId bot, ItemId fireball, ItemId staff)
    {
        var n0 = Impacts(x => x.Kind == SpellImpactKind.Landed).Length;
        var calls = new List<string>();
        EntityId proj = EntityId.None;
        Abilities.Natives.Observe("forEachCollisionInStream");
        _handles.Add(Events.On<ImpactNativeEvent>(e =>
        {
            if (e.NativeName != "forEachCollisionInStream" || e.Impact.Self != proj) return;
            lock (calls) if (calls.Count < 6) calls.Add($"result {e.Result} other {(e.IsConnected(0) ? e.ArgEntity(0).ToString() : "-")} combatTarget {(e.IsConnected(7) ? e.ArgU32(7).ToString() : "-")}");
        }));
        var velocity = new byte[12];
        BitConverter.TryWriteBytes(velocity.AsSpan(4), -15f);
        // the game's own release gives a projectile CastColliderShape and LastTransform (its collider is swept from the last
        // transform to the current one: that is how a bolt meets the terrain); a projectile Kiln spawns needs them added
        var start = s with { Y = s.Y + 5 };
        proj = await Abilities.RunImpact("Projectile_Player_Staff_Fireball_1", start,
            new ImpactOptions { Root = bot, Components = [ItemConfig(staff, fireball), SpawnComponent.Of("Velocity", velocity),
                SpawnComponent.Of("CastColliderShape", new byte[GameTypes.Find("keen::ecs::CastColliderShape")!.Size]), LastTransform(start, velocity)] });
        Seen[] landed = [];
        for (var i = 0; i < 12 && landed.Length == 0; i++)
        {
            Info($"projectile {proj} at {World.Position(proj)?.ToString() ?? "gone"} (ground {s.Y:F1})");
            await Steps(15);
            landed = Impacts(x => x.Kind == SpellImpactKind.Landed).Skip(n0).ToArray();
        }
        lock (calls) foreach (var c in calls) Info($"projectile collision: {c}");
        foreach (var l in landed.Take(3)) Info($"landed: {l}");
        Check(landed.Length > 0, $"a fireball falling onto open ground raised Landed ({landed.Length}; projectile {proj})");
        if (landed.Length > 0)
        {
            // where the game's collision says (lab 5: 43 m under the cells' surface: that spot's terrain collision is lower)
            Check(landed[0].Target.IsNone && landed[0].Caster == bot && landed[0].Spell == fireball.Value,
                $"Landed has no target, the bot as caster and the fireball as spell ({landed[0].At}; the cells' surface {s.Y:F1})");
            Info($"Landed {landed[0].At.Y - s.Y:F1} m from the cells' surface, under the bolt's path ({landed[0].At.DistanceTo(s with { Y = landed[0].At.Y }):F2} m off it)");
        }
    }

    // A channel spell's SpawnImpact release, played on the bot with Kiln's held sequence: the native SpawnImpact link sees
    // it (the count goes up); the sequence carries no spell item (PlaySequence leaves the used items empty), so no handler
    // is told.
    private async Task TestImpactRelease(EntityId bot)
    {
        var before = SpellEvents.Status.ImpactReleaseCount;
        var played = Abilities.PlaySequence(bot, new Guid("12f3cda4-c44d-4a09-bc76-749e40f1c60f"));  // Attack_Player_Staff_FixedAnim_ChainLightning
        await Steps(150);
        var after = SpellEvents.Status.ImpactReleaseCount;
        Info($"chain lightning cast on the bot: played {played}; SpawnImpact releases seen {before} -> {after}");
        Check(played && after > before, $"the SpawnImpact link saw the cast's release ({before} -> {after})");
    }

    // A release steered and sped up, and a refused one refunded, on the spawn path a staff spell's projectile takes
    // (items/ActorSpawnUpdate's SpawnEntityEvent loop; a lab bot cannot charge a staff). The Black Knight's fog slash
    // (Enemy_Fogger_Black_Knight_Attack_Fog_Slash: a SpawnEntityEvent at 1.23 s spawning
    // Projectile_Enemy_Fogger_Elite_Black_Knight_Fog_Slash at the spawner with the event's own velocity, 10 m/s forward; no item,
    // no consume) is played on the bot: first as the game aims it, then turned straight up at twice the speed, then refused
    // with refund. Labs 9 to 11: a mage playing its own attack (its AI dropped it), a creature's ice bolt (no launch velocity of
    // its own) and the wand's heavy attack (its element events need a wand) measure nothing.
    private async Task TestSteer(EntityId bot)
    {
        var seq = new Guid("c9809e55-67c5-4e2e-8912-fcbb072082b6");
        var seqId = ReleaseEvent.SequenceIdOf(seq);
        var mage = bot;  // the shooter
        var at = World.Position(bot) ?? default;
        var mode = 0;  // 0: the game's; 1: up, x2; 2: refused with refund
        var seen = new List<string>();
        var any = 0;
        _handles.Add(Combat.OnRelease((ref ReleaseEvent e) =>
        {
            if (e.Shooter == mage) Interlocked.Increment(ref any);
            if (e.Shooter != mage || e.SequenceId != seqId) return;
            var m = Volatile.Read(ref mode);
            if (m == 1)
            {
                e.Direction = Vector3.UnitY;
                e.SpeedScale = 2f;
            }
            else if (m == 2)
            {
                e.Count = 0;
                e.Refund = true;
            }
            var line = $"mode {m}: " + e.ToString();
            lock (seen) seen.Add(line);
        }));
        async Task<(EntityId Shot, Vector3 Move)?> Shoot(int m)
        {
            Volatile.Write(ref mode, m);
            var before = World.Query("Projectile").ToHashSet();
            var played = Abilities.PlaySequence(mage, seq);
            Info($"steer mode {m}: played {played} on {mage}");
            if (!played) return null;
            for (var i = 0; i < 360; i++)
            {
                await Steps(1);
                var origin = World.Position(mage) ?? at;
                var shot = World.Query("Projectile").Where(x => !before.Contains(x) && World.Position(x) is { } p && p.DistanceTo(origin) < 8)
                    .FirstOrDefault();
                if (shot.IsNone || World.Position(shot) is not { } p0) continue;
                await Steps(6);
                if (World.Position(shot) is not { } p1) return (shot, Vector3.Zero);
                return (shot, new Vector3((float)(p1.X - p0.X), (float)(p1.Y - p0.Y), (float)(p1.Z - p0.Z)));
            }
            return null;
        }
        var game = await Shoot(0);
        await Steps(120);
        var steered = await Shoot(1);
        await Steps(120);
        var refunded0 = SpellEvents.Status.Refunded;
        var refused = await Shoot(2);
        await Steps(30);
        var refunded1 = SpellEvents.Status.Refunded;
        lock (seen) foreach (var x in seen.Take(6)) Info($"release: {x}");
        Info($"releases by the shooter: {Volatile.Read(ref any)}, of the attack: {seen.Count}");
        Info($"the fog slash as the game aims it: {game?.Move.ToString() ?? "none"}; steered up x2: {steered?.Move.ToString() ?? "none"} (6 steps each)");
        if (game is null || steered is null)
        {
            Check(false, "the fog slash's projectile was found near the bot (direction and speed not measured)");
            return;
        }
        var g = game.Value.Move;
        var s = steered.Value.Move;
        var horizontal = MathF.Sqrt(s.X * s.X + s.Z * s.Z);
        Check(s.Y > 0 && s.Y > 3 * horizontal, $"a steered release flies along its direction (straight up: rise {s.Y:F2} m, sideways {horizontal:F2} m in 6 steps)");
        Check(s.Length() > 1.5f * g.Length(), $"twice the launch speed flies further ({s.Length():F2} m against the game's {g.Length():F2} m in 6 steps)");
        Check(refused is null, $"a refused release spawns nothing ({refused?.Shot.ToString() ?? "none"})");
        Check(refunded1 > refunded0 && SpellEvents.Status.Refunds,
            $"a refused release with refund waived its shooter's payments of the step (refunds {refunded0} -> {refunded1}; payments skipped {SpellEvents.Status.PaymentsSkipped}: the attack pays none here)");
    }

    // A creature's magic hit, made directly: the skeleton mage's ice bolt explosion (Magic, AoE) at the bot with a Vukah as
    // its root. Seen as a creature impact (no spell item, "Magic"); then the same blast with the creature's impacts cancelled.
    private async Task TestNpcDirect(WorldPosition s, EntityId bot)
    {
        var at = World.Position(bot) ?? s;
        var vukah = await Vukah(at with { X = at.X + 30, Y = at.Y + 1 });
        await Steps(10);
        _mode = 0;
        await Abilities.RunImpact("Explosion_Enemy_Skeleton_IceBolt", at with { Y = at.Y + 0.8 }, new ImpactOptions { Root = vukah });
        await Steps(45);
        var seen = Impacts(x => x.Npc && x.Caster == vukah && x.Target == bot);
        foreach (var x in seen.Take(2)) Info($"creature magic: {x}");
        Check(seen.Length > 0 && seen.All(x => x.Spell == 0 && x.Name == "Magic" && (x.AttackMask & 4) != 0),
            $"a creature's Magic hit on the bot is a spell impact (IsNpc, no spell item, 'Magic'; {seen.Length})");
        var hurt0 = HurtCount(bot);
        await Steps(8 * 60);  // the debuff of the first blast runs out
        _mode = 3;
        var n0 = seen.Length;
        await Abilities.RunImpact("Explosion_Enemy_Skeleton_IceBolt", at with { Y = at.Y + 0.8 }, new ImpactOptions { Root = vukah });
        await Steps(45);
        _mode = 0;
        var again = Impacts(x => x.Npc && x.Caster == vukah && x.Target == bot).Skip(n0).ToArray();
        Check(again.Length > 0 && again.All(x => x.Canceled) && HurtCount(bot) == hurt0,
            $"cancelled, the creature's hit does nothing ({again.Length} seen, hurt events {hurt0} -> {HurtCount(bot)})");
    }

    private async Task TestNpc(WorldPosition anchor, EntityId bot)
    {
        _mode = 3;
        var at = anchor with { X = anchor.X + 9, Y = anchor.Y + 1 };
        var mage = await Spawn.Entity("Enemy_Skeleton_Mage01", at, 0, new SpawnOptions { Tag = "spell-events-test", Flags = SpawnFlags.Transient });
        _spawned.Add(mage);
        var hp = Combat.GetHealth(bot);
        var sw = Stopwatch.StartNew();
        Seen[] npc = [];
        while (sw.Elapsed.TotalSeconds < 45)
        {
            await Steps(30);
            npc = Impacts(x => x.Npc && x.Caster == mage);
            if (npc.Length >= 2) break;
        }
        _mode = 0;
        foreach (var x in npc.Take(3)) Info($"creature impact: {x}");
        lock (_releases) foreach (var r in _releases.Where(r => r.Contains(mage.ToString())).Take(6)) Info($"release: {r}");
        Info($"a skeleton mage near the bot (its own AI): {npc.Length} creature impacts in {sw.Elapsed.TotalSeconds:F0} s");
        if (npc.Length > 0)
        {
            Check(npc.All(x => x.Canceled), "the creature's impacts were cancelled");
            var hurt = 0;
            lock (_hurts) hurt = _hurts.Count(h => h.Target == bot && (h.Attacker == mage || h.Source == mage));
            Check(hurt == 0, $"the bot took no hurt from the cancelled magic ({hurt}; health {hp} -> {Combat.GetHealth(bot)})");
        }
    }

    private async Task<EntityId> Vukah(WorldPosition at)
    {
        var e = await Spawn.Entity("Enemy_Vukah_Melee", at, 0, new SpawnOptions { Tag = "spell-events-test", Flags = SpawnFlags.Transient });
        _spawned.Add(e);
        return e;
    }

    // Open ground near the anchor: the top solid cell of a column with air above it.
    private async Task<List<WorldPosition>> Sites(WorldPosition anchor, int want)
    {
        var found = new List<WorldPosition>();
        for (var i = 0; i < 16 && found.Count < want; i++)
        {
            var ang = i * Math.PI / 8;
            var dist = 35 + 10 * (i % 3);
            var x = anchor.X + dist * Math.Cos(ang);
            var z = anchor.Z + dist * Math.Sin(ang);
            if (found.Any(f => Math.Abs(f.X - x) < 20 && Math.Abs(f.Z - z) < 20)) continue;
            if (await Surface(x, z, anchor.Y) is { } s) found.Add(s);
        }
        return found;
    }

    private async Task<WorldPosition?> Surface(double x, double z, double nearY)
    {
        var top = Build.CellOf(new WorldPosition(x, nearY + 60, z));
        var bottom = Build.CellOf(new WorldPosition(x, nearY - 40, z));
        var box = new CellBox(top.X, bottom.Y, top.Z, 1, top.Y - bottom.Y + 1, 1);
        if (!await Build.Load(box, TimeSpan.FromSeconds(20))) return null;
        var cells = Build.Read(box);
        for (var i = cells.Length - 1; i >= 4; i--)
        {
            var c = cells[i];
            if (c.Fill < 200 || c.Material is 0 or >= 128) continue;
            var open = true;
            for (var k = 1; k <= 6 && i + k < cells.Length; k++) open &= cells[i + k].Fill == 0;
            if (!open) return null;
            var corner = Build.CornerOf(new CellPos(top.X, bottom.Y + i, top.Z));
            return new WorldPosition(x, corner.Y + 0.5, z);
        }
        return null;
    }
}
