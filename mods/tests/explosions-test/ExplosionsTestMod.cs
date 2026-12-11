// SPDX-License-Identifier: MIT
// Lab only (0.2.0-dev.32.37). Once a lab bot is in the world (mods/tests/explosions-test/run.sh sends one), this mod
// works on open ground 30 to 60 m from it and prints "explosions-test: PASS|FAIL|INFO ..." and "explosions-test: done":
//  - Terrain.Damage digs (the ground's matter in the sphere drops, the game's answer seen); its Flatten,
//    FlattenHorizontal, OvergrowthAdd and DecayAdd kinds run and are answered, and the result says whether the game
//    changed the ground;
//  - Explosions.Explode at a point plays the vanilla carrier, damages two Vukahs (the dummies), digs its crater, and the
//    Vukah at the centre and the one near the edge take the same damage (no falloff);
//  - an exact blast hits a Vukah outside the nearest carrier's radius, which that carrier misses;
//  - kiln.gameplay's zones: an unowned vanilla TNT blast (its own crater) and an unowned crater impact inside a
//    Gameplay.Protect zone that denies terraforming are refused (the bug fixed in 32.37), the same blast outside digs, a
//    crater whose sphere only reaches into the zone is refused (the sphere check), Terrain.Damage is refused before it
//    spawns (KilnZone) and digs with RespectKilnZones false, a player-owned crater impact is refused for that player
//    (BuildEvent DeniedByZone) and allowed by a zone that allows admins, where an unowned one is still refused; a crater
//    made for the bot that dug is no BuildEvent (only a player's own tools are, as before 32.37).
using System.Diagnostics;
using Kiln;

namespace ExplosionsTest;

public sealed class ExplosionsTestMod : Mod
{
    private int _pass, _fail;
    private readonly List<(EntityId Target, EntityId Attacker, EntityId Source, int Amount)> _hurts = [];
    private readonly List<BuildEvent> _builds = [];
    private readonly List<(EntityId Self, EntityId Attacker, EntityId Target, byte Result, DamageSetup Damage)> _applies = [];
    private readonly Dictionary<EntityId, uint> _started = [];  // impact entity -> its program id
    private readonly List<EntityId> _spawned = [];
    private readonly List<IDisposable> _handles = [];

    public override void OnLoad()
    {
        Events.On<EntityHurtEvent>(e =>
        {
            lock (_hurts) _hurts.Add((e.Target, e.Attacker, e.Source, e.Amount));
        }, EventPriority.Monitor);
        Events.On<ImpactStartedEvent>(e =>
        {
            lock (_started) _started[e.Impact.Self] = e.Impact.ProgramId;
        });
        Events.On<ImpactDamageEvent>(e =>
        {
            lock (_applies) _applies.Add((e.Impact.Self, e.Attacker, e.Target, e.Result, e.Damage));
        });
        Events.On<BuildEvent>(e =>
        {
            if (e.Kind == BuildKind.Terraform) lock (_builds) _builds.Add(e);
        }, EventPriority.Monitor, receiveCanceled: true);
        _ = Run();
    }

    private void Info(string s) => Log.Info("explosions-test: INFO " + s);
    private void Check(bool ok, string what)
    {
        if (ok) _pass++; else _fail++;
        Log.Info($"explosions-test: {(ok ? "PASS" : "FAIL")} {what}");
    }

    private async Task Steps(int n)
    {
        for (var i = 0; i < n; i++) await Context.Scheduler.NextTick();
    }

    private async Task Run()
    {
        try
        {
            var sw = Stopwatch.StartNew();
            while (!Spawn.WorldRunning && sw.Elapsed.TotalSeconds < 300) await Steps(1);
            while ((Abilities.Status?.ProgramsTotal ?? 0) < 500 && sw.Elapsed.TotalSeconds < 360) await Steps(10);
            Info($"world running after {sw.Elapsed.TotalSeconds:F0} s; abilities {Abilities.Status}");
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
            Info($"anchor: player {bot} at {anchor}; gameplay.terraform_owner {Row("gameplay.terraform_owner")}");
            await Steps(60);
            var sites = await FindSites(anchor, 7);
            Info($"sites: {string.Join(", ", sites)}");
            if (sites.Count < 5) { Check(false, $"open ground for the tests: {sites.Count} of 5 sites found"); return; }
            await TestTerrainDamage(sites[0]);
            await TestFlatten(sites[0]);
            await TestExplode(sites[1], bot);
            await TestExact(sites[2]);
            await TestZones(sites[3], sites[4], bot);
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
            Log.Info("explosions-test: done");
        }
    }

    private static string Row(string name) => Capabilities.Is(name) ? "on" : $"off ({Capabilities.Why(name)})";

    // ---------------------------------------------------------------------------------------------- ground ------------

    // Open ground near the anchor: the top solid terrain cell of a column with air above it, not one of the materials
    // nothing breaks (ids 5, 16 and 34 in the game's table: docs/re REPORT 1.3).
    private async Task<List<WorldPosition>> FindSites(WorldPosition anchor, int want)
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
            if (c.Fill < 200 || c.Material is 0 or >= 128 or 5 or 16 or 34) continue;
            var open = true;
            for (var k = 1; k <= 6 && i + k < cells.Length; k++) open &= cells[i + k].Fill == 0;
            if (!open) return null;  // under something: not open ground
            var corner = Build.CornerOf(new CellPos(top.X, bottom.Y + i, top.Z));
            Info($"surface at ({x:F1}, {corner.Y + 0.5:F1}, {z:F1}): material {c.Material}");
            return new WorldPosition(x, corner.Y + 0.5, z);
        }
        return null;
    }

    // The matter (sum of fill) of the cells whose centres lie within r of c.
    private static long Matter(WorldPosition c, double r)
    {
        var box = Build.BoxAround(c, r, r, r);
        if (!Build.TryRead(box, out var cells)) return -1;
        long sum = 0;
        var i = 0;
        for (var z = 0; z < box.SizeZ; z++)
        for (var y = 0; y < box.SizeY; y++)
        for (var x = 0; x < box.SizeX; x++, i++)
        {
            var at = Build.CenterOf(new CellPos(box.X + x, box.Y + y, box.Z + z));
            if (at.DistanceTo(c) <= r) sum += cells[i].Fill;
        }
        return sum;
    }

    private async Task<WorldPosition> Ground(double x, double z, double nearY) =>
        await Surface(x, z, nearY) ?? new WorldPosition(x, nearY, z);

    // ---------------------------------------------------------------------------------------------- tests -------------

    private async Task TestTerrainDamage(WorldPosition s)
    {
        var before = Matter(s, 2.5);
        var r = await Terrain.Damage(s, 2.5f, TerrainStrength.Tnt);
        await Steps(10);
        var after = Matter(s, 2.5);
        Info($"Terrain.Damage at {s}: {r}; matter {before} -> {after}");
        Check(r.Ran && r.Confirmed && r.Refusal == TerrainRefusal.None, $"Terrain.Damage ran and the game answered ok ({r.Reason})");
        Check(before > 0 && after >= 0 && before - after > 255 * 20, $"Terrain.Damage dug: the sphere's matter dropped {before} -> {after}");
    }

    // Kinds other than Remove (0.2.0-dev.32.37 review), on untouched open ground next to the crater, the centre 1 m under
    // the surface. Lab 12-11: Flatten and FlattenHorizontal through Base_Terraform_Explosion ran, were answered ok and
    // changed nothing (the answer's value 0), at the surface's height over a crater too; the paint kinds are reported as
    // the game answered. Checked: each runs and is answered, and the result says honestly whether the game changed the
    // ground (its value byte) where the cells show it.
    private async Task TestFlatten(WorldPosition s)
    {
        var dx = 7.0;
        foreach (var edit in new[] { TerrainEdit.Flatten, TerrainEdit.FlattenHorizontal, TerrainEdit.OvergrowthAdd, TerrainEdit.DecayAdd })
        {
            var g = await Ground(s.X + dx, s.Z, s.Y);
            dx += 6;
            var at = g with { Y = g.Y - 1.0 };
            var before = Cells(at, 2.5);
            var r = await Terrain.Damage(at, 2.5f, TerrainStrength.Tnt, new TerrainDamageOptions { Edit = edit });
            await Steps(15);
            var after = Cells(at, 2.5);
            var changed = before.Length == after.Length ? before.Zip(after).Count(c => c.First != c.Second) : -1;
            Info($"Terrain.Damage {edit} at {at}: {r}; {changed} of {before.Length} cells changed");
            Check(r.Ran && r.Confirmed && r.Refusal == TerrainRefusal.None, $"Terrain.Damage {edit} ran and the game answered ok ({r.Reason})");
            if (edit is TerrainEdit.Flatten or TerrainEdit.FlattenHorizontal)
                Check(changed > 0 == r.Reason.Contains(" done at "),
                    $"Terrain.Damage {edit}'s result matches the ground: {changed} cells changed, '{r.Reason}'");
        }
    }

    // The (fill, material) of the cells in the box around c, in order; empty when they cannot be read.
    private static (byte Fill, int Material)[] Cells(WorldPosition c, double r)
    {
        var box = Build.BoxAround(c, r, r, r);
        return Build.TryRead(box, out var cells) ? cells.Select(x => ((byte)x.Fill, (int)x.Material)).ToArray() : [];
    }

    private async Task<EntityId> Vukah(WorldPosition at)
    {
        var e = await Spawn.Entity("Enemy_Vukah_Melee", at, 0, new SpawnOptions { Tag = "explosions-test", Flags = SpawnFlags.Transient });
        _spawned.Add(e);
        return e;
    }

    private (int Count, int Amount) HurtBy(EntityId target, Func<(EntityId Target, EntityId Attacker, EntityId Source, int Amount), bool> from)
    {
        lock (_hurts)
        {
            var hits = _hurts.Where(h => h.Target == target && from(h)).ToArray();
            return (hits.Length, hits.Sum(h => h.Amount));
        }
    }

    // Everything the game said about hits on these targets, and the applyDamage calls of these impacts (lab diagnostics).
    private void Diagnose(string what, EntityId[] targets, EntityId[] impacts)
    {
        lock (_hurts)
            foreach (var h in _hurts.Where(h => targets.Contains(h.Target)))
                Info($"{what}: EntityHurtEvent target {h.Target} attacker {h.Attacker} source {h.Source} amount {h.Amount}");
        lock (_applies)
            foreach (var a in _applies.Where(a => impacts.Contains(a.Self) || targets.Contains(a.Target)))
                Info($"{what}: applyDamage by impact {a.Self}: attacker {a.Attacker} target {a.Target} landed {a.Result} damage {a.Damage}");
        foreach (var t in targets) Info($"{what}: {t} health {Combat.GetHealth(t)}");
    }

    private async Task TestExplode(WorldPosition s, EntityId bot)
    {
        var center = s with { Y = s.Y + 0.3 };
        var near = await Vukah(new WorldPosition(s.X + 0.3, s.Y + 0.3, s.Z));
        var edge = await Vukah(new WorldPosition(s.X + 2.0, s.Y + 0.3, s.Z));
        await Steps(3);
        var dn = World.Position(near) is { } pn ? pn.DistanceTo(center) : -1;
        var de = World.Position(edge) is { } pe ? pe.DistanceTo(center) : -1;
        var before = Matter(s, 2.5);
        var spec = new ExplosionSpec { Radius = 3f, Damage = new DamageSetup { Explosion = 20 }, Terrain = new TerrainBlast(2.5f, TerrainStrength.Tnt) };
        var task = Explosions.Explode(center, spec);
        // the carrier is spawned at once: the game's own template, which every client plays
        var carrierName = "";
        await Steps(1);
        var r = await task;
        if (Spawn.Inspect(r.Entity) is { } info) carrierName = info.TemplateName;
        await Steps(15);
        var after = Matter(s, 2.5);
        Info($"Explode at {center}: {r}; carrier entity template '{carrierName}'; Vukahs at {dn:F2} m and {de:F2} m; matter {before} -> {after}");
        Check(r.Exploded && r.Path == ExplosionPath.Carrier && r.Carrier == "Explosion_Player_Tool_TNT_T3" && r.HitRadius == 3f && r.DisplayName.Length > 0,
            $"Explode used the TNT T3 carrier for 3 m: {r.Carrier}, hit radius {r.HitRadius}, '{r.DisplayName}'");
        uint program;
        lock (_started) _started.TryGetValue(r.Entity, out program);
        // 80a2448f-945c-45f6-8fce-9b09ed61620c: the game's explosion program (id 0x7a120ee8)
        var vanilla = Abilities.Programs.IdOf(new Guid("80a2448f-945c-45f6-8fce-9b09ed61620c"));
        Check(program == vanilla && carrierName is "" or "Explosion_Player_Tool_TNT_T3",
            $"the blast's entity ran the game's explosion program (0x{program:x8}, want 0x{vanilla:x8}; template '{carrierName}' while it lived)");
        Diagnose("carrier", [near, edge], [r.Entity]);
        var hn = HurtBy(near, h => h.Attacker == r.Entity || h.Source == r.Entity);
        var he = HurtBy(edge, h => h.Attacker == r.Entity || h.Source == r.Entity);
        Check(hn.Count > 0 && he.Count > 0, $"both Vukahs took the blast: {hn.Count} hit(s) for {hn.Amount}, {he.Count} for {he.Amount}");
        Check(hn.Count > 0 && he.Count > 0 && Math.Abs(hn.Amount - he.Amount) <= 1,
            $"no falloff: the Vukah {dn:F2} m from the centre took {hn.Amount}, the one {de:F2} m away {he.Amount}");
        Check(r.Terrain is { Ran: true, Confirmed: true }, $"the crater ran: {r.Terrain}");
        Check(before > 0 && before - after > 255 * 20, $"the crater dug: matter {before} -> {after}");
        // the same blast owned by the bot (kill credit, its faction's friends spared): the Vukahs are its enemies
        var owned = await Explosions.Explode(center, spec with { Owner = bot, Terrain = null });
        await Steps(15);
        Diagnose("owned carrier", [near, edge], [owned.Entity]);
        var on = HurtBy(near, h => h.Attacker == bot || h.Source == owned.Entity || h.Attacker == owned.Entity);
        var oe = HurtBy(edge, h => h.Attacker == bot || h.Source == owned.Entity || h.Attacker == owned.Entity);
        Check(on.Count > 0 && oe.Count > 0, $"an owned blast hit both Vukahs: {on.Count} hit(s) for {on.Amount}, {oe.Count} for {oe.Amount}");
        if (on.Count > 0 && oe.Count > 0)
            Check(Math.Abs(on.Amount - oe.Amount) <= 1, $"no falloff (owned): the Vukah {dn:F2} m from the centre took {on.Amount}, the one {de:F2} m away {oe.Amount}");
    }

    private async Task TestExact(WorldPosition s)
    {
        var center = s with { Y = s.Y + 0.3 };
        var far = await Vukah(new WorldPosition(s.X + 4.0, s.Y + 0.3, s.Z));
        await Steps(3);
        var d = World.Position(far) is { } p ? p.DistanceTo(center) : -1;
        var small = await Explosions.Explode(center, new ExplosionSpec { Radius = 2.5f, Damage = new DamageSetup { Explosion = 20 } });
        await Steps(15);
        var missed = HurtBy(far, h => h.Attacker == small.Entity || h.Source == small.Entity);
        Check(small.Exploded && missed.Count == 0, $"a 2.5 m TNT carrier misses the Vukah {d:F2} m away ({missed.Count} hits)");
        var exact = await Explosions.Explode(center, new ExplosionSpec
        {
            Radius = 5.5f, ExactRadius = true, Look = ExplosionLook.Fireball, Damage = new DamageSetup { Explosion = 20 },
        });
        await Steps(15);
        Diagnose("exact", [far], [exact.Entity, small.Entity]);
        var hit = HurtBy(far, h => h.Attacker == exact.Entity || h.Source == exact.Entity);
        Info($"exact blast: {exact}; hits on the far Vukah: {hit.Count} for {hit.Amount}");
        Check(exact.Exploded && exact.Path == ExplosionPath.Exact && exact.HitRadius == 5.5f && !exact.LookEntity.IsNone,
            $"an exact blast started with its look ({exact.Carrier})");
        Check(hit.Count > 0, $"the exact 5.5 m blast hit the Vukah {d:F2} m away");
    }

    private async Task TestZones(WorldPosition s, WorldPosition outside, EntityId bot)
    {
        var zone = Gameplay.Protect(new ProtectionZone
        {
            Name = "explosions-test", Deny = GameplayActions.Terraform, Center = s, Radius = 6, AllowAdmins = false,
        });
        _handles.Add(zone);
        var sw = Stopwatch.StartNew();
        while (!Capabilities.Is("gameplay.terraform_hooks") && sw.Elapsed.TotalSeconds < 30) await Steps(5);
        Info($"zone {zone.Id} at {s} r 6 (denies terraforming, no admins); gameplay.terraform_hooks {Row("gameplay.terraform_hooks")}");
        await Steps(5);

        // 1. the game's own TNT explosion, unowned, with its own crater child (1.2 m up): inside the zone, refused
        var tntIn = s with { Y = s.Y + 0.3 };
        var craterIn = s with { Y = s.Y + 1.5 };
        var before = Matter(craterIn, 2.5);
        var boom = await Abilities.RunImpact("Explosion_Player_Tool_TNT_T1", tntIn, new ImpactOptions { Configs = new() { ["Damage1"] = default(DamageSetup) } });
        await Steps(30);
        var after = Matter(craterIn, 2.5);
        Check(before > 0 && after == before, $"an unowned TNT blast ({boom}) inside a Gameplay.Protect zone did not dig: matter {before} -> {after}");
        // ... the same outside: it digs (the refusal above is the zone's)
        var tntOut = outside with { Y = outside.Y + 0.3 };
        var craterOut = outside with { Y = outside.Y + 1.5 };
        var b2 = Matter(craterOut, 2.5);
        await Abilities.RunImpact("Explosion_Player_Tool_TNT_T1", tntOut, new ImpactOptions { Configs = new() { ["Damage1"] = default(DamageSetup) } });
        await Steps(30);
        var a2 = Matter(craterOut, 2.5);
        Check(b2 > 0 && b2 - a2 > 255 * 10, $"the same unowned TNT blast outside any zone dug: matter {b2} -> {a2}");

        // 2. the sphere: a crater impact 7.5 m from the centre (outside the 6 m zone) whose 2.5 m sphere reaches in
        //    (the ground's height moves the centres: the expectation follows the real distance to the zone's centre)
        var edge = await Ground(s.X + 7.5, s.Z, s.Y);
        var de = edge.DistanceTo(s);
        var be = Matter(edge, 2.5);
        await Abilities.RunImpact("Terraform_Explosion_TNT_T1", edge, new ImpactOptions());
        await Steps(20);
        var ae = Matter(edge, 2.5);
        if (de > 6 && de - 2.5 < 6)
            Check(be > 0 && ae == be, $"an unowned crater {de:F2} m from the centre (outside the 6 m zone) whose 2.5 m sphere reaches in was refused: matter {be} -> {ae}");
        else Info($"the edge crater landed {de:F2} m from the centre, not across the zone's edge: matter {be} -> {ae}");
        var clear = await Ground(s.X, s.Z + 9.5, s.Y);
        var dc = clear.DistanceTo(s);
        var bc = Matter(clear, 2.5);
        await Abilities.RunImpact("Terraform_Explosion_TNT_T1", clear, new ImpactOptions());
        await Steps(20);
        var ac = Matter(clear, 2.5);
        if (dc - 2.5 > 6.05)
            Check(bc > 0 && bc - ac > 255 * 10, $"one {dc:F2} m out (its sphere stays outside) dug: matter {bc} -> {ac}");
        else Info($"the clear crater landed {dc:F2} m from the centre: matter {bc} -> {ac}");

        // 3. Terrain.Damage: refused before anything spawns, and digs with RespectKilnZones false
        var p3 = await Ground(s.X - 3, s.Z, s.Y);
        var b3 = Matter(p3, 1.5);
        var refused = await Terrain.Damage(p3, 1.5f, TerrainStrength.Tnt);
        await Steps(10);
        Check(refused.Refusal == TerrainRefusal.KilnZone && refused.ZoneId == zone.Id && refused.Impact.IsNone && Matter(p3, 1.5) == b3,
            $"Terrain.Damage inside the zone: {refused.Refusal} by zone {refused.ZoneId} ({refused.Reason})");
        var through = await Terrain.Damage(p3, 1.5f, TerrainStrength.Tnt, new TerrainDamageOptions { RespectKilnZones = false });
        await Steps(10);
        var a3 = Matter(p3, 1.5);
        Check(through.Ran && through.Confirmed && b3 - a3 > 255 * 5,
            $"Terrain.Damage with RespectKilnZones false dug through the zone: {through.Reason}; matter {b3} -> {a3}");

        // 4. a player's crater impact (ImpactHierarchy root = the bot, root argument unconnected): refused for that player,
        //    reported as the player's BuildEvent; a zone that allows admins lets the (admin) bot's dig through
        int builds;
        lock (_builds) builds = _builds.Count;
        var p4 = await Ground(s.X, s.Z - 3, s.Y);
        var b4 = Matter(p4, 2.0);
        await Abilities.RunImpact("Terraform_Explosion_TNT_T1", p4, new ImpactOptions { Root = bot, Configs = new() { ["RangeTerraforming"] = 2f } });
        await Steps(20);
        var a4 = Matter(p4, 2.0);
        BuildEvent[] denied;
        lock (_builds) denied = _builds.Skip(builds).Where(e => e.Player == bot && e.Outcome == BuildOutcome.DeniedByZone).ToArray();
        Check(b4 > 0 && a4 == b4, $"the bot's own crater impact inside the zone that does not allow it was refused: matter {b4} -> {a4}");
        Check(denied.Length > 0 && denied[0].DeniedByZone == zone.Id, $"... reported as the bot's BuildEvent DeniedByZone ({denied.Length} event(s), zone {denied.FirstOrDefault()?.DeniedByZone})");
        zone.Dispose();
        _handles.Remove(zone);
        var admins = Gameplay.Protect(new ProtectionZone
        {
            Name = "explosions-test admins", Deny = GameplayActions.Terraform, Center = s, Radius = 6, AllowAdmins = true,
        });
        _handles.Add(admins);
        await Steps(5);
        var p5 = await Ground(s.X, s.Z + 3, s.Y);
        var b5 = Matter(p5, 1.5);
        var unowned = await Terrain.Damage(p5, 1.5f, TerrainStrength.Tnt);
        var owned = await Terrain.Damage(p5, 1.5f, TerrainStrength.Tnt, new TerrainDamageOptions { Owner = bot });
        await Steps(10);
        var a5 = Matter(p5, 1.5);
        Info($"admins zone {admins.Id}: unowned {unowned.Refusal} ({unowned.Reason}); owned by the bot {owned.Refusal}, ran {owned.Ran} ({owned.Reason})");
        Check(unowned.Refusal == TerrainRefusal.KilnZone, "an unowned Terrain.Damage is refused by a zone that allows admins (no zone allows an unowned blast)");
        Check(owned.Ran && owned.Confirmed && b5 - a5 > 255 * 5, $"the admin bot's Terrain.Damage in that zone dug: matter {b5} -> {a5}");
        BuildEvent[] done;
        lock (_builds) done = _builds.Where(e => e.Player == bot && e.Outcome == BuildOutcome.Done).ToArray();
        // no zone, no change: a crater made for a player (no root argument) that dug is no BuildEvent, as before 32.37;
        // only the player's own tools are (the bot used none)
        Check(done.Length == 0, $"the bot's craters that dug are no BuildEvent Terraform Done ({done.Length} event(s))");
    }
}
